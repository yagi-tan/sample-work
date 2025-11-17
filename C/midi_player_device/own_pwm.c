#include "default_tones.h"
#include "own_pwm.h"
#include "own_pwm.pio.h"
#include "own_usb.h"
#include "utilities.h"

#include <hardware/dma.h>

#include <jansson.h>

#include <limits.h>
#include <math.h>
#include <stdalign.h>
#include <stdlib.h>
#include <string.h>

//! Maximum channel count supported by device based on how many buzzer will be made available.
#define MAX_CHAN_QT			4u

#define PWM_SM_CLK_HZ		25e6									//!< PWM SM clock in Hz.
#define PWM_MAIN_LOOP_CYCLE	9u										//!< SM cycle used for PWM main loop.

//! Configuration for single PWM generator.
struct pwm_config {
	uint16_t tone_count;											//!< \ref tones item count.
	uint8_t dma;													//!< DMA channel for TX FIFO.
	uint8_t pin;													//!< GPIO output pin index.
	uint8_t pio;													//!< PIO instance running this generator.
	//! PIO state machine running this generator.
	uint8_t sm;
	//! Tones to be generated. This array must be aligned for \ref DMA_SIZE_32 (4-byte) transfer.
	alignas(4) pwm_tone_t tones[];
};

//! Check whether program has been loaded for this PIO. Valid offset is >= 0.
static struct pwm_config *known_pwm[MAX_CHAN_QT] = {};				//!< Known PWM generator config list.
static uint8_t pin_base = UCHAR_MAX;
static int8_t pio_prog_offset[NUM_PIOS] = {};
static const char *title = NULL;									//!< Tone title. May be NULL.

//! Pending tone title, as per metadata.
static const char *pending_title = NULL;
//! Pending tone data length per generator, as per metadata.
static uint16_t pending_tone_len[MAX_CHAN_QT] = { 0u };

//! Validates/Normalises user-defined tones to match PIO clock speed and implementation cycles.
//! @param[in] tones User-defined tone list.
//! @param[out] tones_norm Normalised tone list.
//! @param[in] tone_count \b tones item count.
static bool normalise_tone(const pwm_tone_t* restrict tones, pwm_tone_t* restrict tones_norm,
uint16_t tone_count) {
	//main loop = hot loop for check/decrement duration/frequency counters
	const double main_loop_dur = PWM_MAIN_LOOP_CYCLE / PWM_SM_CLK_HZ;
	//max duration = largest counter value * main loop duration
	const double max_dur = ((1ull << (8u * sizeof(((pwm_tone_t) {}).dur))) - 1u) * main_loop_dur,
		min_dur = main_loop_dur;
	//a cycle needs 2 level changes, thus frequency is halved (duration is doubled)
	//max frequency = inverse of lowest duration possible * 2
	//min frequency = inverse of largest counter value * main loop duration * 2
	const double max_freq = 0.5 / main_loop_dur,
		min_freq = 0.5 / (((1ull << (8u * sizeof(((pwm_tone_t) {}).freq))) - 1u) * main_loop_dur);
	bool result = true;

	for (uint16_t idx = 0u; idx < tone_count; ++idx) {
		const double dur = tones[idx].dur / 1e6, freq = tones[idx].freq / 1e3;

		if (__builtin_expect((dur < min_dur), false)) {
			logger(LOG_LEVEL_ERROR, "Tone%u duration:%e too short.\n", idx, dur);
			result = false;
			break;
		}
		if (__builtin_expect((dur > max_dur), false)) {
			logger(LOG_LEVEL_ERROR, "Tone%u duration:%e too long.\n", idx, dur);
			result = false;
			break;
		}
		if (__builtin_expect((freq != 0.0) && (freq < min_freq), false)) {	//freq is set to 0.0 for silence
			logger(LOG_LEVEL_ERROR, "Tone%u frequency:%e too low.\n", idx, freq);
			result = false;
			break;
		}
		if (__builtin_expect((freq > max_freq), false)) {
			logger(LOG_LEVEL_ERROR, "Tone%u frequency:%e too high.\n", idx, freq);
			result = false;
			break;
		}

		tones_norm[idx].dur = round(dur / main_loop_dur);
		tones_norm[idx].freq = (freq == 0.0) ? UINT32_MAX : round(0.5 / freq / main_loop_dur);
	}

	return result;
}

//! Adds single PWM generator to known generator list. It'll assign free PIO/SM pair to the generator.
//! @param[in] tones User-defined tone list.
//! @param[in] tone_count \b tones item count.
//! @param[in] pin GPIO pin index for PWM output.
//! @return True if there's free PIO/SM pair and DMA channel, and PIO program can be loaded, and tone in valid
//!			range. False otherwise.
static bool own_pwm_add(const pwm_tone_t* restrict tones, uint16_t tone_count, uint8_t pin) {
	PIO pio;
	int sm;
	int result;

	//offset for member alignment has already taken into account as container size
	struct pwm_config *cfg = malloc(sizeof(struct pwm_config) + sizeof(pwm_tone_t) * tone_count);

	if (__builtin_expect(!cfg, false)) {
		logger(LOG_LEVEL_ERROR, "Error allocating config for PWM generator at pin%u.\n", pin);
		return NULL;
	}
	if (__builtin_expect(!normalise_tone(tones, cfg->tones, tone_count), false)) {
		logger(LOG_LEVEL_ERROR, "Got invalid tone for PWM generator at pin%u.\n", pin);
		goto has_cfg;
	}
	cfg->pin = pin;
	cfg->tone_count = tone_count;

	result = -1;
	for (uint8_t idx = 0u; idx < NUM_PIOS; ++idx) {
		pio = pio_get_instance(idx);
		sm = pio_claim_unused_sm(pio, false);

		if (sm >= 0) {
			logger(LOG_LEVEL_INFO, "PWM generator at pin%u to use PIO%u SM%d.\n", pin, idx, sm);
			cfg->pio = idx;
			cfg->sm = sm;
			result = 0;
			break;
		}
	}
	if (__builtin_expect(result != 0, false)) {
		logger(LOG_LEVEL_ERROR, "No free PIO/SM pair for PWM generator at pin%u.\n", cfg->pin);
		goto has_cfg;
	}

	if (pio_prog_offset[cfg->pio] < 0) {							//program not loaded yet
		result = pio_add_program(pio, &own_pwm_program);

		//we can try another PIO for free program space, but too lazy to do that
		if (__builtin_expect(result >= 0, true)) {
			pio_prog_offset[cfg->pio] = result;
		}
		else {
			logger(LOG_LEVEL_ERROR, "Error loading PWM program into PIO%u: %d\n", cfg->pio, result);
			goto has_pio_pair;
		}
	}

	//setup PIO state machine
	//**********************************************************************************
	pio_sm_config sm_cfg = own_pwm_program_get_default_config(pio_prog_offset[cfg->pio]);
	sm_config_set_clkdiv(&sm_cfg, SYS_CLK_HZ / PWM_SM_CLK_HZ);
	sm_config_set_jmp_pin(&sm_cfg, cfg->pin);
	sm_config_set_set_pins(&sm_cfg, cfg->pin, 1u);
	sm_config_set_sideset_pin_base(&sm_cfg, cfg->pin);
	sm_config_set_out_shift(&sm_cfg, false, true, 32u);
	sm_config_set_fifo_join(&sm_cfg, PIO_FIFO_JOIN_TX);

	result = pio_sm_init(pio, sm, pio_prog_offset[cfg->pio], &sm_cfg);
	if (__builtin_expect((result != PICO_OK), false)) {
		logger(LOG_LEVEL_ERROR, "Error initialising PIO SM config: %d\n", result);
		goto has_pio_pair;
	}
	//**********************************************************************************

	//setup TX FIFO DMA
	//**********************************************************************************
	result = dma_claim_unused_channel(false);
	if (__builtin_expect((result < 0), false)) {
		logger(LOG_LEVEL_ERROR, "No free DMA channel for PWM generator at pin%u.\n", cfg->pin);
		goto has_pio_pair;
	}
	cfg->dma = result;

	dma_channel_config dma_cfg = dma_channel_get_default_config(cfg->dma);
	channel_config_set_dreq(&dma_cfg, pio_get_dreq(pio, sm, true));
	channel_config_set_irq_quiet(&dma_cfg, false);
	channel_config_set_transfer_data_size(&dma_cfg, DMA_SIZE_32);
	channel_config_set_read_increment(&dma_cfg, true);
	channel_config_set_write_increment(&dma_cfg, false);
	dma_channel_configure(cfg->dma, &dma_cfg, pio->txf + sm, cfg->tones, cfg->tone_count * 2u, false);
	//**********************************************************************************

	for (uint8_t idx = 0u; idx < (sizeof(known_pwm) / sizeof(*known_pwm)); ++idx) {
		if (!known_pwm[idx]) {										//fill first empty space
			known_pwm[idx] = cfg;
			break;
		}
	}
	
	pio_sm_set_consecutive_pindirs(pio, sm, cfg->pin, 1u, true);
	pio_gpio_init(pio, cfg->pin);

	return true;

has_pio_pair:
	pio_sm_unclaim(pio, sm);
has_cfg:
	free(cfg);

	return false;
}

//! Removes all known PWM generators.
static void own_pwm_remove_all() {
	own_pwm_evt_stop();
	for (uint8_t idx = 0u; idx < (sizeof(known_pwm) / sizeof(*known_pwm)); ++idx) {
		struct pwm_config *cfg = known_pwm[idx];
		
		if (cfg) {
			pio_sm_unclaim(pio_get_instance(cfg->pio), cfg->sm);
			gpio_set_function(cfg->pin, GPIO_FUNC_NULL);
			
			dma_channel_cleanup(cfg->dma);
			dma_channel_unclaim(cfg->dma);
			
			free(cfg);
			known_pwm[idx] = NULL;
		}
	}
}

//! \b DMA_IRQ_0 handler signalling transfer completion to reset read address.
//! @param[in,out] ints Interrupt state for \b DMA_IRQ_0. Corresponding bit is to be cleared if handled.
void own_pwm_dma_irq0_handler(io_rw_32* restrict ints) {
	for (uint8_t idx = 0u; idx < (sizeof(known_pwm) / sizeof(*known_pwm)); ++idx) {
		const struct pwm_config* restrict cfg = known_pwm[idx];
		
		if (cfg) {
			const uint32_t mask = 1u << cfg->dma;
			
			if (*ints & mask) {
				*ints = mask;
				dma_channel_set_read_addr(cfg->dma, cfg->tones, true);
			}
		}
	}
}

//! PIO subsystem cleanup.
void own_pwm_global_cleanup() {
	own_pwm_remove_all();
	for (uint8_t idx = 0u; idx < NUM_PIOS; ++idx) {					//unload program from PIO
		if (pio_prog_offset[idx] >= 0) {
			pio_remove_program(pio_get_instance(idx), &own_pwm_program, pio_prog_offset[idx]);
			pio_prog_offset[idx] = -1;
		}
	}
	
	free((void*) title);
	title = NULL;
	free((void*) pending_title);
	pending_title = NULL;
}

//! PIO subsystem setup.
//! @param[in] base Starting index for pin(s) used in PWM.
void own_pwm_global_setup(uint8_t base) {
	memset(known_pwm, 0, sizeof(known_pwm));
	pin_base = base;
	for (uint8_t idx = 0u; idx < NUM_PIOS; ++idx) {					//set invalid PIO program offset
		pio_prog_offset[idx] = -1;
	}
}

//! Processes metadata received event
//! @param[in] metadata JSON object containing MIDI metadata (title, checksum, channel size).
//! @param[in] meatadata_len \b metadata string length, in bytes.
void own_pwm_evt_metadata(const char *metadata, uint16_t metadata_len) {
	json_error_t j_err;
	json_t *j = json_loadb(metadata, metadata_len, 0u, &j_err);
	
	if (__builtin_expect(!j, false)) {
		logger(LOG_LEVEL_ERROR, "Error parsing MIDI metadata: %s\n", j_err.text);
		return;
	}
	
	size_t title_len;
	json_int_t csum;
	json_t *chans;
	const char *title;
	
	if (json_unpack_ex(j, &j_err, JSON_STRICT, "{s:s%,s:I,s:o}", "title", &title, &title_len, "checksum",
	&csum, "channels", &chans)) {
		logger(LOG_LEVEL_ERROR, "Error unpacking MIDI metadata: %s\n", j_err.text);
	}
	else if (json_is_array(chans) && json_array_size(chans) && (json_array_size(chans) <= MAX_CHAN_QT)) {
		json_t *val;
		size_t tone_sz = 0u, idx;
		bool valid = true;
		
		memset(pending_tone_len, 0, sizeof(pending_tone_len));
		json_array_foreach(chans, idx, val) {
			if (__builtin_expect(json_is_integer(val), true)) {
				const json_int_t val_i = json_integer_value(val);
				
				if (val_i % sizeof(pwm_tone_t)) {					//need to be multiples of tone size
					logger(LOG_LEVEL_ERROR, "Channel '%zu' size not multiples of tone size.\n", idx);
					valid = false;
					break;
				}
				
				pending_tone_len[idx] = val_i;
				tone_sz += val_i;
			}
			else {
				logger(LOG_LEVEL_ERROR, "Invalid integer as channel '%zu' size in MIDI metadata.\n", idx);
				valid = false;
				break;
			}
		}
		if (!valid || !tone_sz) {
			logger(LOG_LEVEL_ERROR, "Invalid/Empty channel in MIDI metadata.\n");
			valid = false;
		}
		
		if (valid) {
			free((void*) pending_title);							//free pending data, if any
			
			pending_title = strndup(title, title_len);
			if (__builtin_expect(!pending_title, false)) {
				logger(LOG_LEVEL_ERROR, "Error copying incoming title from MIDI metadata.\n");
				valid = false;
			}
		}
		
		if (valid && !get_tone_data(tone_sz, csum)) {
			valid = false;
		}
		
		if (!valid && pending_title) {
			free((void*) pending_title);
			pending_title = NULL;
		}
	}
	else {
		logger(LOG_LEVEL_ERROR, "'channels' field in MIDI metadata is not array, empty or too large.\n");
	}
	
	json_decref(j);
}

//! Starts all known PWM generators.
void own_pwm_evt_start() {
	uint32_t mask_pios[NUM_PIOS] = { 0u };
	bool result = false;

	logger(LOG_LEVEL_INFO, "Playing MIDI titled '%s'.\n", title ? title : "");
	
	for (uint8_t idx = 0u; idx < (sizeof(known_pwm) / sizeof(*known_pwm)); ++idx) {
		struct pwm_config *cfg = known_pwm[idx];

		if (cfg) {
			dma_channel_set_irq0_enabled(cfg->dma, true);
			dma_channel_set_read_addr(cfg->dma, cfg->tones, true);	//resets DMA tracker
			mask_pios[cfg->pio] |= (1u << cfg->sm);
			result = true;
		}
	}
	if (__builtin_expect(result, true)) {
		//! @todo There's no way to sync SM across multiple PIOs for RP2040; will need external IRQ sync.
		int8_t used_pio = -1;
		
		for (uint8_t idx = 0u; idx < NUM_PIOS; ++idx) {
			if (mask_pios[idx]) {
				PIO pio = pio_get_instance(idx);
				pio_restart_sm_mask(pio, mask_pios[idx]);
				pio_enable_sm_mask_in_sync(pio, mask_pios[idx]);
				
				if (used_pio >= 0) {
					if (used_pio != idx) {
						logger(LOG_LEVEL_WARN, "PWM generator on multiple PIOs; may be out-of-sync.\n");
					}
				}
				else {
					used_pio = idx;
				}
			}
		}
	}
	else {
		logger(LOG_LEVEL_ERROR, "No known PWM generator for starting.\n");
	}
}

//! Stops all known PWM generators.
void own_pwm_evt_stop() {
	for (uint8_t idx = 0u; idx < (sizeof(known_pwm) / sizeof(*known_pwm)); ++idx) {
		struct pwm_config *cfg = known_pwm[idx];

		if (cfg) {
			pio_sm_set_enabled(pio_get_instance(cfg->pio), cfg->sm, false);
			dma_channel_set_irq0_enabled(cfg->dma, false);
			dma_channel_abort(cfg->dma);
			dma_channel_acknowledge_irq0(cfg->dma);
		}
	}
}

//! Processes tone received event. If no error occurs, plays new tone.
//! @param[in] tones Tone data.
//! @param[in] tones_raw \ref tones raw pointer for deletion.
void own_pwm_evt_tone(const uint8_t *tones, const uint8_t *tones_raw) {
	uint16_t offset = 0u;
	uint8_t pin = pin_base;
	bool result = true;
	
	own_pwm_remove_all();
	for (size_t idx = 0u; idx < (sizeof(pending_tone_len) / sizeof(*pending_tone_len)); ++idx) {
		const uint16_t tone_len = pending_tone_len[idx];
		
		if (tone_len) {
			if (own_pwm_add((const pwm_tone_t*)(tones + offset), tone_len / sizeof(pwm_tone_t), pin)) {
				++pin;
				offset += tone_len;
			}
			else {
				result = false;
				break;
			}
		}
		else {														//reached end
			break;
		}
	}
	free((void*) tones_raw);
	
	free((void*) title);
	if (result && offset) {											//no error and at least 1 generator added
		title = pending_title;
		own_pwm_evt_start();
	}
	else {
		title = NULL;
		free((void*) pending_title);
		own_pwm_remove_all();
	}
	pending_title = NULL;
}

//! Play default tone defined statically.
void own_pwm_play_default() {
	uint16_t offset = 0u;
	uint8_t pin = pin_base;
	bool result = true;
	
	own_pwm_remove_all();
	for (size_t idx = 0u; idx < (sizeof(default_tone_len) / sizeof(*default_tone_len)); ++idx) {
		const uint16_t tone_len = default_tone_len[idx];
		
		if (own_pwm_add((const pwm_tone_t*)(default_tones + offset), tone_len / sizeof(pwm_tone_t), pin)) {
			++pin;
			offset += tone_len;
		}
		else {
			result = false;
			break;
		}
	}
	
	free((void*) title);
	if (__builtin_expect(result, true)) {
		if (offset) {												//no error and at least 1 generator added
			title = strndup(default_title, sizeof(default_title));
			if (__builtin_expect(!!title, true)) {
				own_pwm_evt_start();
			}
			else {
				logger(LOG_LEVEL_ERROR, "Error copying title from default title.\n");
				result = false;
			}
		}
		else {
			result = false;
		}
	}
	
	if (__builtin_expect(!result, false)) {
		title = NULL;
		own_pwm_remove_all();
	}
}

//! Reports status of all known generators (TX FIFO level, DMA) to standard output.
void own_pwm_report_status() {
	for (uint8_t idx = 0u; idx < (sizeof(known_pwm) / sizeof(*known_pwm)); ++idx) {
		struct pwm_config *cfg = known_pwm[idx];
		
		if (cfg) {
			logger(LOG_LEVEL_DEBUG, "PWM generator at pin%u:\n", cfg->pin);
			logger(LOG_LEVEL_DEBUG, "\tTX FIFO level:%u\n",
				pio_sm_get_tx_fifo_level(pio_get_instance(cfg->pio), cfg->sm));
			logger(LOG_LEVEL_DEBUG, "\tDMA IRQ0:%u busy:%u rem_tx:%lu\n",
				dma_channel_get_irq0_status(cfg->dma), dma_channel_is_busy(cfg->dma),
				dma_channel_hw_addr(cfg->dma)->transfer_count);
		}
	}
}
