#include <FreeRTOS.h>
#include <task.h>

#include "ds1302.h"
#include "ds1302.pio.h"
#include "utilities.h"

#include <libbase64.h>

#include <hardware/dma.h>
#include <hardware/rtc.h>
#include <pico/time.h>

#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

//! Possible user actions for DS1302. Based on strftime() parameters. See each field for expected parameter
//! format as regex and range.
typedef enum ds1302_acts : char {
	//! RTC seconds. Clock halt value is not writable by user. "[0-5]?[0-9]". 0 &le; x &le; 59.
	DS1302_ACT_SECONDS = 'S',
	//! RTC minutes. "[0-5]?[0-9]". 0 &le; x &le; 59.
	DS1302_ACT_MINUTES = 'M',
	//! RTC hours in 24-hour mode. "[0-2]?[0-9]". 0 &le; x &le; 23.
	DS1302_ACT_HOURS_24 = 'H',
	//! RTC hours in 12-hour mode. "(((a|A)|(p|P))(m|M))\s*[0-1]?[0-9]". 1 &le; x &le; 12.
	DS1302_ACT_HOURS_12 = 'I',
	//! RTC days in month (date). "[0-3]?[0-9]". 1 &le; x &le; 31.
	DS1302_ACT_DAYS_MONTH = 'd',
	//! RTC months. "[0-1]?[0-9]". 1 &le; x &le; 12.
	DS1302_ACT_MONTHS = 'm',
	//! RTC days of week. "[1-7]". 1 &le; x &le; 7. 1 = Sunday to match Pico RTC.
	DS1302_ACT_DAYS_WEEK = 'u',
	//! RTC years. "[0-9]{1,2}". 0 &le; x &le; 99.
	DS1302_ACT_YEARS = 'y',
	//! RAM raw data as Base64. Operates on entire region, i.e. never partially. "[a-zA-Z0-9+/=]{1,42}".
	DS1302_ACT_RAM = 'R',
	//! Invalid action.
	DS1302_ACT_INVALID = '\0'
} ds1302_acts_t;

//! Possible data transfer operations for DS1302.
typedef enum ds1302_ops : char {
	DS1302_OP_READ = 'r',
	DS1302_OP_WRITE = 'w',
	DS1302_OP_INVALID = '\0'
} ds1302_ops_t;

//! Maximum DS1302 data transfer size for burst mode, in bytes.
constexpr uint8_t BURST_DATA_SZ = 31u;
//! DMA buffer size, in bytes. Even though maximum possible data transfer for DS1302 is \ref BURST_DATA_SZ,
//! last extra byte is still used in Base64 decoding for validation (error if used).
constexpr uint8_t DMA_BUF_SZ = BURST_DATA_SZ + 1u;
//! DS1302 data transfer rate is set to be 200kbps = 400kHz (2 clock level shift per bit).
constexpr float SYS_CLOCK_DIV = SYS_CLK_HZ / (float)(200'0000u * 2u);
//! We'll be using IRQ0 from PIO for command execution complete signal.
constexpr uint8_t SYS_IRQ = 0u;
//! As DS1302 year register is without century, consider current century to be this value.
constexpr int16_t SYS_YEAR_CENTURY = 2000u;

static struct {
	union {
		struct {
			char val[3u];
			uint8_t len;											//'val' length and conversion result
		} digits;													//used by 'SMHdmuy' actions
		struct {
			char val[2u][3u];										//[meridiem, digits]
			//'val' length and conversion result. in meridiem case, AM=0, PM=1.
			uint8_t len[2u];
			bool meri_set;											//true if meridiem has been set
		} hour12;													//used by 'I' action
		struct {
			struct base64_state state;
			uint8_t len;											//total decoded output length so far
		} ram;														//used by 'R' action
	} input;
	ds1302_acts_t act;
	ds1302_ops_t op;
	bool invalid;													//true if some parameter(s) is invalid
} cmd_params;
//! Command session token expiry, in usecs.
constexpr uint64_t CMD_TOKEN_EXPIRE = 5'000'000ull;
static uint64_t cmd_token = 0u;										//current command token (timestamp)
static atomic_flag cmd_ongoing = ATOMIC_FLAG_INIT;					//true if there's ongoing command
static bool cmd_first_write = true;									//need to clear write-protect bit first
static TaskHandle_t cmd_task = nullptr;								//to be set in operation start/cleanup

static uint8_t dma_buf[DMA_BUF_SZ];
static int dma_channel = -1;

static const PIO sys_pio = pio0;									//we're using PIO0
static int8_t sys_pin_ce = -1, sys_pin_io = -1, sys_pin_sclk = -1;	//{CE = base, I/O, SCLK}
static int sys_sm = -1;

//! Helper function to cleanup an operation within a session.
//! @param[in] prog PIO program currently loaded.
//! @param[in] offset PIO instruction memory offset of program currently loaded.
static inline void cleanup_operation(const pio_program_t *prog, uint offset) {
	pio_sm_set_enabled(sys_pio, sys_sm, false);
	pio_remove_program(sys_pio, prog, offset);
	cmd_task = nullptr;
	gpio_put(sys_pin_ce, false);
}

//! Adds single character as parameter input to \ref cmd_params while keeping length in check.
//! @param[in] input Input character.
//! @param[in,out] val Input value array.
//! @param[in] val_len \b val maximum length, in bytes.
//! @param[in,out] len Current \b val length, in bytes.
static void cmd_params_add_input(char input, char* restrict val, size_t val_len, uint8_t* restrict len) {
	if (isspace((int) input)) {										//ignore whitespace
		return;
	}

	if (*len < (val_len - 1u)) {									//ensure '\0' at the end
		val[(*len)++] = input;
	}
	else {
		logger(LOG_LEVEL_ERROR, "DS1302 input digit parameter is too long.\n");
		cmd_params.invalid = true;
	}
}

//! Converts input digits array into integer and checks for expected integer range.
//! @param[in,out] val Input value array. '\0' will be set at the end.
//! @param[in] val_len \b val maximum length, in bytes.
//! @param[in] len Current \b val length excluding '\0', in bytes.
//! @param[in] val_min Expected integer minimum value.
//! @param[in] val_max Expected integer maximum value.
//! @param[out] integer Resulting digit conversion, if no error has occurred.
//! @return True if no error has occurred.
static bool cmd_params_validate_digits(char* restrict val, size_t val_len, uint8_t len, uint8_t val_min,
uint8_t val_max, uint8_t* restrict integer) {
	if (!len) {
		logger(LOG_LEVEL_ERROR, "DS1302 input digit parameter not set.\n");
		return false;
	}

	char *end;
	bool result = false;

	assert(len < val_len);											//'len' is supposed to be guarded in code
	val[len] = '\0';

	errno = 0;
	*integer = strtoul(val, &end, 10);

	if (end != (val + len)) {
		logger(LOG_LEVEL_ERROR, "Found invalid character in DS1302 input digit parameter.\n");
	}
	else if ((errno == ERANGE) || (*integer < val_min) || (*integer > val_max)) {
		logger(LOG_LEVEL_ERROR, "DS1302 input digit parameter is out-of-range.\n");
	}
	else {
		result = true;
	}

	return result;
}

//! Resets \ref cmd_params after parsing invalid command or command execution.
static inline void cmd_params_reset() {
	memset(&cmd_params, 0, sizeof(cmd_params));
}

//! Helper function to setup common state machine configs (clock, pins) for all PIO programs.
//! @param[out] c State machine config.
static void setup_common_sm_config(pio_sm_config *c) {
	sm_config_set_clkdiv(c, SYS_CLOCK_DIV);
	sm_config_set_in_shift(c, true, true, 8u);						//right-shift = data LSB -> ISR MSB
	sm_config_set_out_shift(c, true, true, 8u);						//right-shift = OSR LSB chunk
	sm_config_set_in_pins(c, sys_pin_io);
	sm_config_set_out_pins(c, sys_pin_io, 1u);
	sm_config_set_set_pins(c, sys_pin_io, 1u);
	sm_config_set_sideset_pins(c, sys_pin_sclk);
}

//! Helper function to start an operation within a command execution.
static inline void start_operation() {
	cmd_task = xTaskGetCurrentTaskHandle();
	gpio_put(sys_pin_ce, true);
	pio_interrupt_clear(sys_pio, SYS_IRQ);
	pio_sm_set_enabled(sys_pio, sys_sm, true);
}

//! Waits for pending operation to finish. It's possible for operation to not finish in time.
//! @return True if operation finished in time, regardless of result.
static bool wait_operation_done() {
	if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(50u))) {				//wait for 50msec before giving up
		return true;
	}

	logger(LOG_LEVEL_ERROR, "DS1302 operation didn't complete in time.\n");

	return false;
}

//! Reads data from DS1302, blocking execution while operation is not finished. Resulting data will be in
//! \ref dma_buf, with data length returned by this function.
//! @param[in] cmd Command byte (simply use address in datasheet) for the operation.
//! @param[in] data_sz Expected received data amount, in bytes. Must be either 1 or \ref BURST_DATA_SZ.
//! @return Received byte count, or -1 if error occurred during operation.
static int ds1302_read_blocking(uint8_t cmd, uint8_t data_sz) {
	if ((data_sz != 1u) && (data_sz != BURST_DATA_SZ)) {
		logger(LOG_LEVEL_ERROR, "Unexpected DS1302 read size %u.\n", data_sz);
		return -1;
	}

	if (!pio_can_add_program(sys_pio, &ds1302_read_program)) {
		logger(LOG_LEVEL_ERROR, "Error adding PIO program for DS1302 read.\n");
		return -1;
	}

	const uint offset = pio_add_program(sys_pio, &ds1302_read_program);
	pio_sm_config c = ds1302_read_program_get_default_config(offset);
	setup_common_sm_config(&c);
	sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_NONE);
	pio_sm_init(sys_pio, sys_sm, offset, &c);

	sys_pio->txf[sys_sm] = cmd;										//command byte
	sys_pio->txf[sys_sm] = (data_sz * 8u) - 1u;						//data size in bits for loop count

	{																//DMA setup for received data
		dma_channel_config dma_cfg = dma_channel_get_default_config(dma_channel);
		channel_config_set_dreq(&dma_cfg, pio_get_dreq(sys_pio, sys_sm, false));
		channel_config_set_transfer_data_size(&dma_cfg, DMA_SIZE_8);
		channel_config_set_read_increment(&dma_cfg, false);
		channel_config_set_write_increment(&dma_cfg, true);
		//as data is shifted right, data is at bit 24-31 (far-left) from PIO (big-endian), but user-space uses
		//little-endian so data becomes byte 3 at far-right of uint32_t
		dma_channel_configure(dma_channel, &dma_cfg, dma_buf, (io_ro_8*)(sys_pio->rxf + sys_sm) + 3u,
			dma_encode_transfer_count(data_sz), true);
	}

	int result = -1;

	start_operation();
	if (wait_operation_done()) {
		//use auto-incremented DMA write address as marker
		const ptrdiff_t rx_sz = ((uint8_t*) dma_channel_hw_addr(dma_channel)->write_addr) - dma_buf;

		if (rx_sz == data_sz) {
			result = data_sz;
		}
		else {
			logger(LOG_LEVEL_ERROR, "DS1302 read operation data size mismatch (expect:%u got:%d).\n",
				data_sz, rx_sz);
		}
	}
	cleanup_operation(&ds1302_read_program, offset);

	dma_channel_cleanup(dma_channel);

	return result;
}

//! Writes data to DS1302, blocking execution while operation is not finished. \ref dma_buf need to be filled
//! with data beforehand.
//! @param[in] cmd Command byte (simply use address in datasheet) for the operation.
//! @param[in] data_sz Data amount to be written, in bytes. Must be either 1 or \ref BURST_DATA_SZ.
//! @return True if \b data_sz is valid, PIO program can be executed, and for burst-mode, transferred data
//!			count matches \b data_sz.
static bool ds1302_write_blocking(uint8_t cmd, uint8_t data_sz) {
	if ((data_sz != 1u) && (data_sz != BURST_DATA_SZ)) {
		logger(LOG_LEVEL_ERROR, "Unexpected DS1302 write size %u.\n", data_sz);
		return false;
	}

	if (!pio_can_add_program(sys_pio, &ds1302_write_program)) {
		logger(LOG_LEVEL_ERROR, "Error adding PIO program for DS1302 write.\n");
		return false;
	}

	const uint offset = pio_add_program(sys_pio, &ds1302_write_program);
	pio_sm_config c = ds1302_write_program_get_default_config(offset);
	setup_common_sm_config(&c);
	sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
	pio_sm_init(sys_pio, sys_sm, offset, &c);

	sys_pio->txf[sys_sm] = ((1u + data_sz) * 8u) - 1u;				//command+data size in bits for loop count
	sys_pio->txf[sys_sm] = cmd;										//command byte

	{
		dma_channel_config dma_cfg = dma_channel_get_default_config(dma_channel);
		channel_config_set_dreq(&dma_cfg, pio_get_dreq(sys_pio, sys_sm, true));
		channel_config_set_transfer_data_size(&dma_cfg, DMA_SIZE_8);
		channel_config_set_read_increment(&dma_cfg, true);
		channel_config_set_write_increment(&dma_cfg, false);
		dma_channel_configure(dma_channel, &dma_cfg, sys_pio->txf + sys_sm, dma_buf,
			dma_encode_transfer_count(data_sz), true);
	}

	bool result = false;

	start_operation();
	if (wait_operation_done()) {
		//use auto-incremented DMA read address as marker
		const ptrdiff_t tx_sz = ((uint8_t*) dma_channel_hw_addr(dma_channel)->read_addr) - dma_buf;

		if (tx_sz == data_sz) {
			result = true;
		}
		else {
			logger(LOG_LEVEL_ERROR, "DS1302 write operation data size mismatch (expect:%u got:%d).\n",
				data_sz, tx_sz);
		}
	}
	cleanup_operation(&ds1302_write_program, offset);

	dma_channel_cleanup(dma_channel);

	return result;
}

//! \b PIO0_IRQ_0 handler for state machine internal IRQ 0 (as DS1302 operation pending flag).
inline void ds1302_pio0_irq0_handler() {
	if (pio_interrupt_get(sys_pio, SYS_IRQ)) {
		pio_interrupt_clear(sys_pio, SYS_IRQ);

		BaseType_t has_woken = pdFALSE;
		vTaskNotifyGiveFromISR(cmd_task, &has_woken);
		portYIELD_FROM_ISR(has_woken);
	}
}

//! PIO subsystem initializer.
//! @param[in] pin_base Base GPIO index for DS1302 3-pins, in {CE, IO, SCLK} order.
//! @return True if no error has occurred.
bool ds1302_init(int8_t pin_base) {
	bool result = false;

	sys_pin_ce = pin_base + 0u;
	sys_pin_io = pin_base + 1u;
	sys_pin_sclk = pin_base + 2u;

	sys_sm = pio_claim_unused_sm(sys_pio, false);
	if (__builtin_expect((sys_sm == -1), false)) {
		logger(LOG_LEVEL_ERROR, "No free state machine in target PIO for DS1302.\n");
		goto error;
	}

	dma_channel = dma_claim_unused_channel(false);
	if (__builtin_expect((dma_channel == -1), false)) {
		logger(LOG_LEVEL_ERROR, "No free DMA channel for DS1302.\n");
		goto error;
	}
	dma_channel_set_irq0_enabled(dma_channel, false);

	//avoid glitching IO lane when output mux switched from GPIO function to PIO. DS1302 requires open-source
	//(any device can make bus high but all devices must be hi-z to make bus low/pulled down). IO pin are
	//pulled-down, and CE/SCLK pins are output only, so safe to directly set output.
	//******************************************************************************
	gpio_put(sys_pin_ce, false);
	gpio_set_dir(sys_pin_ce, GPIO_OUT);
	gpio_set_pulls(sys_pin_ce, false, false);
	gpio_set_function(sys_pin_ce, GPIO_FUNC_SIO);

	pio_sm_config c = pio_get_default_sm_config();
	sm_config_set_set_pins(&c, sys_pin_io, 2u);
	pio_sm_set_config(sys_pio, sys_sm, &c);

	gpio_set_pulls(sys_pin_io, false, true);
	gpio_set_pulls(sys_pin_sclk, false, false);
	pio_sm_exec(sys_pio, sys_sm, pio_encode_set(pio_pindirs, 0b10u));//hi-Z for IO, output for SCLK
	pio_sm_exec(sys_pio, sys_sm, pio_encode_set(pio_pins, 0b01u));	//output 1 for IO, 0 for SCLK
	pio_gpio_init(sys_pio, sys_pin_io);
	pio_gpio_init(sys_pio, sys_pin_sclk);
	//******************************************************************************

	//map state machine internal IRQ to PIO IRQ as operation ended flag
	pio_interrupt_clear(sys_pio, SYS_IRQ);
	pio_set_irq0_source_enabled(sys_pio, pis_interrupt0, true);

	cmd_params_reset();

	result = true;

error:
	return result;
}

//! Processes command string sent by user via UART.
//! @param[in] input User input character.
//! @param[in] flag Command input flag.
//! @param[in,out] token Command session token. Set when there's no ongoing command and \b flag set to
//!						 \ref DS1302_CMD_FLAG_START. Subsequent command usage must have valid token. Token is
//!						 reset either when command has executed or \ref CMD_TOKEN_EXPIRE has passed since
//!						 token issuance.
//! @return True if \b input is in expected sequence/value and command is valid at completion for execution.
bool ds1302_command(char input, ds1302_cmd_flags_t flag, uint64_t *token) {
	if (__builtin_expect(flag == DS1302_CMD_FLAG_START, false)) {	//start new command
		timer_hw_t *hw_timer = timer_get_instance(PICO_DEFAULT_TIMER);
		const uint64_t token_tmp = timer_time_us_64(hw_timer);

		if (atomic_flag_test_and_set(&cmd_ongoing)) {				//has ongoing session
			if (*token == cmd_token) {
				logger(LOG_LEVEL_WARN, "Last session token holder restarting command session.\n");
			}
			else if ((token_tmp - cmd_token) >= CMD_TOKEN_EXPIRE) {
				logger(LOG_LEVEL_WARN, "Command session expired, ignore last session.\n");
			}
			else {
				logger(LOG_LEVEL_ERROR, "Has ongoing command session when trying to start new one.\n");
				return false;
			}
		}

		*token = cmd_token = token_tmp;
		cmd_params_reset();
	}
	else if (*token != cmd_token) {
		logger(LOG_LEVEL_ERROR, "Invalid command session token.\n");
		return false;
	}

	bool result = false;

	if (!cmd_params.invalid) {										//ignore invalid command
		switch (cmd_params.act) {
		case DS1302_ACT_SECONDS:
		case DS1302_ACT_MINUTES:
		case DS1302_ACT_HOURS_24:
		case DS1302_ACT_DAYS_MONTH:
		case DS1302_ACT_MONTHS:
		case DS1302_ACT_DAYS_WEEK:
		case DS1302_ACT_YEARS:
			switch (cmd_params.op) {
			case DS1302_OP_READ:
				result = true;
				break;
			case DS1302_OP_WRITE:
				cmd_params_add_input(input, cmd_params.input.digits.val, sizeof(cmd_params.input.digits.val),
					&cmd_params.input.digits.len);
				result = true;
				break;
			case DS1302_OP_INVALID:
				switch (input) {
				case DS1302_OP_READ:
				case DS1302_OP_WRITE:
					cmd_params.op = input;
					result = true;
					break;
				default:
					logger(LOG_LEVEL_ERROR, "Unknown DS1302 operation '%c'.\n", input);
					cmd_params.invalid = true;
				}
				break;
			}
			break;
		case DS1302_ACT_HOURS_12:
			switch (cmd_params.op) {
			case DS1302_OP_READ:
				result = true;
				break;
			case DS1302_OP_WRITE: {
				const uint8_t idx = cmd_params.input.hour12.meri_set;
				cmd_params_add_input(input, cmd_params.input.hour12.val[idx],
					sizeof(cmd_params.input.hour12.val[idx]), &cmd_params.input.hour12.len[idx]);

				if (tolower((int) input) == 'm') {
					cmd_params.input.hour12.meri_set = true;
				}
				result = true;
			}
				break;
			case DS1302_OP_INVALID:
				switch (input) {
				case DS1302_OP_READ:
				case DS1302_OP_WRITE:
					cmd_params.op = input;
					result = true;
					break;
				default:
					logger(LOG_LEVEL_ERROR, "Unknown DS1302 operation '%c'.\n", input);
					cmd_params.invalid = true;
				}
				break;
			}
			break;
		case DS1302_ACT_RAM:
			switch (cmd_params.op) {
			case DS1302_OP_READ:
				result = true;
				break;
			case DS1302_OP_WRITE:
				if (__builtin_expect(isspace((int) input), false)) {//ignore whitespace in Base64 string
					result = true;
				}
				else {
					size_t out_len;
					const int8_t ret = base64_stream_decode(&cmd_params.input.ram.state, &input, 1u,
						(char*) dma_buf + cmd_params.input.ram.len, &out_len);

					if (__builtin_expect(ret, true)) {
						cmd_params.input.ram.len += out_len;
						if (__builtin_expect((cmd_params.input.ram.len <= BURST_DATA_SZ), true)) {
							result = true;
						}
						else {
							logger(LOG_LEVEL_ERROR, "DS1302 RAM write data is too long.\n");
							cmd_params.invalid = true;
						}
					}
					else {
						logger(LOG_LEVEL_ERROR, "DS1302 RAM write data decoding error at '%c'.\n", input);
						cmd_params.invalid = true;
					}
				}
				break;
			case DS1302_OP_INVALID:
				switch (input) {
				case DS1302_OP_WRITE:
					base64_stream_decode_init(&cmd_params.input.ram.state, 0);
					[[fallthrough]];
				case DS1302_OP_READ:
					cmd_params.op = input;
					result = true;
					break;
				default:
					logger(LOG_LEVEL_ERROR, "Unknown DS1302 operation '%c'.\n", input);
					cmd_params.invalid = true;
				}
				break;
			}
			break;
		case DS1302_ACT_INVALID:
			switch (input) {
			case DS1302_ACT_SECONDS:
			case DS1302_ACT_MINUTES:
			case DS1302_ACT_HOURS_24:
			case DS1302_ACT_HOURS_12:
			case DS1302_ACT_DAYS_MONTH:
			case DS1302_ACT_MONTHS:
			case DS1302_ACT_DAYS_WEEK:
			case DS1302_ACT_YEARS:
			case DS1302_ACT_RAM:
				cmd_params.act = input;
				result = true;
				break;
			default:
				logger(LOG_LEVEL_ERROR, "Unknown DS1302 action '%c'.\n", input);
				cmd_params.invalid = true;
			}
			break;
		}
	}

	if (__builtin_expect(flag == DS1302_CMD_FLAG_END, false)) {		//validate completed command
		if (!cmd_params.invalid) {
			switch (cmd_params.act) {
			case DS1302_ACT_SECONDS:
			case DS1302_ACT_MINUTES:
				switch (cmd_params.op) {
				case DS1302_OP_READ:
					result = true;
					break;
				case DS1302_OP_WRITE:
					result = cmd_params_validate_digits(cmd_params.input.digits.val,
						sizeof(cmd_params.input.digits.val), cmd_params.input.digits.len, 0u, 59u,
						&cmd_params.input.digits.len);
					break;
				case DS1302_OP_INVALID:
					logger(LOG_LEVEL_ERROR, "DS1302 operation invalid/not set.\n");
					break;
				}
				break;
			case DS1302_ACT_HOURS_24:
				switch (cmd_params.op) {
				case DS1302_OP_READ:
					result = true;
					break;
				case DS1302_OP_WRITE:
					result = cmd_params_validate_digits(cmd_params.input.digits.val,
						sizeof(cmd_params.input.digits.val), cmd_params.input.digits.len, 0u, 23u,
						&cmd_params.input.digits.len);
					break;
				case DS1302_OP_INVALID:
					logger(LOG_LEVEL_ERROR, "DS1302 operation invalid/not set.\n");
					break;
				}
				break;
			case DS1302_ACT_HOURS_12:
				switch (cmd_params.op) {
				case DS1302_OP_READ:
					result = true;
					break;
				case DS1302_OP_WRITE:
					switch (**cmd_params.input.hour12.val) {		//check first character only
					case 'a':
					case 'A':
						cmd_params.input.hour12.len[0u] = 0u;
						result = true;
						break;
					case 'p':
					case 'P':
						cmd_params.input.hour12.len[0u] = 1u;
						result = true;
						break;
					case '\0':
						logger(LOG_LEVEL_ERROR, "DS1302 input meridiem parameter not set.\n");
						break;
					default:
						logger(LOG_LEVEL_ERROR, "Invalid DS1302 input meridiem parameter.\n");
					}
					result &= cmd_params_validate_digits(cmd_params.input.hour12.val[1u],
						sizeof(cmd_params.input.hour12.val[1u]), cmd_params.input.hour12.len[1u], 1u, 12u,
						&cmd_params.input.hour12.len[1u]);
					break;
				case DS1302_OP_INVALID:
					logger(LOG_LEVEL_ERROR, "DS1302 operation invalid/not set.\n");
					break;
				}
				break;
			case DS1302_ACT_DAYS_MONTH:
				switch (cmd_params.op) {
				case DS1302_OP_READ:
					result = true;
					break;
				case DS1302_OP_WRITE:
					result = cmd_params_validate_digits(cmd_params.input.digits.val,
						sizeof(cmd_params.input.digits.val), cmd_params.input.digits.len, 1u, 31u,
						&cmd_params.input.digits.len);
					break;
				case DS1302_OP_INVALID:
					logger(LOG_LEVEL_ERROR, "DS1302 operation invalid/not set.\n");
					break;
				}
				break;
			case DS1302_ACT_MONTHS:
				switch (cmd_params.op) {
				case DS1302_OP_READ:
					result = true;
					break;
				case DS1302_OP_WRITE:
					result = cmd_params_validate_digits(cmd_params.input.digits.val,
						sizeof(cmd_params.input.digits.val), cmd_params.input.digits.len, 1u, 12u,
						&cmd_params.input.digits.len);
					break;
				case DS1302_OP_INVALID:
					logger(LOG_LEVEL_ERROR, "DS1302 operation invalid/not set.\n");
					break;
				}
				break;
			case DS1302_ACT_DAYS_WEEK:
				switch (cmd_params.op) {
				case DS1302_OP_READ:
					result = true;
					break;
				case DS1302_OP_WRITE:
					result = cmd_params_validate_digits(cmd_params.input.digits.val,
						sizeof(cmd_params.input.digits.val), cmd_params.input.digits.len, 1u, 7u,
						&cmd_params.input.digits.len);
					break;
				case DS1302_OP_INVALID:
					logger(LOG_LEVEL_ERROR, "DS1302 operation invalid/not set.\n");
					break;
				}
				break;
			case DS1302_ACT_YEARS:
				switch (cmd_params.op) {
				case DS1302_OP_READ:
					result = true;
					break;
				case DS1302_OP_WRITE:
					result = cmd_params_validate_digits(cmd_params.input.digits.val,
						sizeof(cmd_params.input.digits.val), cmd_params.input.digits.len, 0u, 99u,
						&cmd_params.input.digits.len);
					break;
				case DS1302_OP_INVALID:
					logger(LOG_LEVEL_ERROR, "DS1302 operation invalid/not set.\n");
					break;
				}
				break;
			case DS1302_ACT_RAM:
				switch (cmd_params.op) {
				case DS1302_OP_READ:
					result = true;
					break;
				case DS1302_OP_WRITE:
					if (__builtin_expect(cmd_params.input.ram.len, true)) {
						result = true;
					}
					else {
						logger(LOG_LEVEL_ERROR, "DS1302 input Base64 parameter invalid/not set.\n");
					}
					break;
				case DS1302_OP_INVALID:
					logger(LOG_LEVEL_ERROR, "DS1302 operation invalid/not set.\n");
					break;
				}
				break;
			default:
				logger(LOG_LEVEL_ERROR, "DS1302 action invalid/not set.\n");
				break;
			}
		}
	}

	if (__builtin_expect(!result, false)) {							//terminate session whenever error
		cmd_token = 0ull;
		atomic_flag_clear(&cmd_ongoing);
	}

	return result;
}

//! Executes validated user command by preparing data and read/write from DS1302. For clock read operation,
//! Pico RTC will get updated. For RAM read operation, data is printed as Base64. Command session/token will
//! get reset regardless of execution result.
//! @param[in] token Command usage token.
//! @return True if no error has occurred during execution.
bool ds1302_command_exec(uint64_t token) {
	bool result = false;

	if (!atomic_flag_test_and_set(&cmd_ongoing)) {
		logger(LOG_LEVEL_ERROR, "Not within session when executing command.\n");
		goto done;
	}
	if(cmd_params.invalid) {
		logger(LOG_LEVEL_ERROR, "Invalid params when executing command.\n");
		goto done;
	}
	if (token != cmd_token) {
		logger(LOG_LEVEL_ERROR, "Invalid session token when executing command.\n");
		goto done;
	}

	if (cmd_params.op == DS1302_OP_READ) {
		uint8_t cmd, data_sz;

		switch (cmd_params.act) {
		case DS1302_ACT_SECONDS:
			cmd = 0x81u;
			data_sz = 1u;
			break;
		case DS1302_ACT_MINUTES:
			cmd = 0x83u;
			data_sz = 1u;
			break;
		case DS1302_ACT_HOURS_24:
			cmd = 0x85u;
			data_sz = 1u;
			break;
		case DS1302_ACT_HOURS_12:
			cmd = 0x85u;
			data_sz = 1u;
			break;
		case DS1302_ACT_DAYS_MONTH:
			cmd = 0x87u;
			data_sz = 1u;
			break;
		case DS1302_ACT_MONTHS:
			cmd = 0x89u;
			data_sz = 1u;
			break;
		case DS1302_ACT_DAYS_WEEK:
			cmd = 0x8Bu;
			data_sz = 1u;
			break;
		case DS1302_ACT_YEARS:
			cmd = 0x8Du;
			data_sz = 1u;
			break;
		case DS1302_ACT_RAM:
			cmd = 0xFFu;
			data_sz = BURST_DATA_SZ;
			break;
		default:
			assert(false);
		}

		if (ds1302_read_blocking(cmd, data_sz) >= 0) {
			datetime_t t;

			if (cmd_params.act != DS1302_ACT_RAM) {
				if (!rtc_get_datetime(&t)) {
					logger(LOG_LEVEL_ERROR, "Error getting Pico RTC value to update.\n");
					goto done;
				}

				logger(LOG_LEVEL_INFO, "Pico RTC value before update.\n");
				print_rtc_datetime(&t);
			}

			switch (cmd_params.act) {
			case DS1302_ACT_SECONDS:
				cmd = dma_buf[0u];
				t.sec = ((cmd & 0b0111'0000u) >> 4u) * 10u + (cmd & 0b0000'1111u);
				break;
			case DS1302_ACT_MINUTES:
				cmd = dma_buf[0u];
				t.min = ((cmd & 0b0111'0000u) >> 4u) * 10u + (cmd & 0b0000'1111u);
				break;
			case DS1302_ACT_HOURS_24:
			case DS1302_ACT_HOURS_12:								//Pico RTC only works in 24-hour mode
				cmd = dma_buf[0u];
				if (cmd & 0b1000'0000u) {							//12-hour mode
					data_sz = ((cmd & 0b0001'0000u) >> 4u) * 10u + (cmd & 0b0000'1111u);
					if (cmd & 0b0010'0000u) {						//PM
						t.hour = (data_sz == 12u) ? 12u : (data_sz + 12u);
					}
					else {											//AM
						t.hour = (data_sz == 12u) ? 0u : data_sz;
					}
				}
				else {												//24-hour mode
					t.hour = ((cmd & 0b0011'0000u) >> 4u) * 10u + (cmd & 0b0000'1111u);
				}
				break;
			case DS1302_ACT_DAYS_MONTH:
				cmd = dma_buf[0u];
				t.day = ((cmd & 0b0011'0000u) >> 4u) * 10u + (cmd & 0b0000'1111u);
				break;
			case DS1302_ACT_MONTHS:
				cmd = dma_buf[0u];
				t.month = ((cmd & 0b0001'0000u) >> 4u) * 10u + (cmd & 0b0000'1111u);
				break;
			case DS1302_ACT_DAYS_WEEK:
				t.dotw = ((dma_buf[0u] & 0b0000'0111u) - 1u);		//DS1302 range is 1-7, Pico 0-6
				break;
			case DS1302_ACT_YEARS:
				cmd = dma_buf[0u];
				t.year = SYS_YEAR_CENTURY + ((cmd & 0b1111'0000u) >> 4u) * 10u + (cmd & 0b0000'1111u);
				break;
			case DS1302_ACT_RAM:
				logger(LOG_LEVEL_INFO, "DS1302 RAM content in Base64:\n\t");

				base64_stream_encode_init(&cmd_params.input.ram.state, 0);
				for (uint8_t i = 0u; i <= BURST_DATA_SZ; ++i) {
					size_t out_len;
					char out[3u];									//max length per encode iteration

					if (__builtin_expect((i == BURST_DATA_SZ), false)) {
						base64_stream_encode_final(&cmd_params.input.ram.state, out, &out_len);
					}
					else {
						base64_stream_encode(&cmd_params.input.ram.state, (char*) dma_buf + i, 1u, out,
							&out_len);
					}
					fwrite(out, 1u, out_len, stdout);
				}
				fprintf(stdout, "\n");
				break;
			default:
				assert(false);
			}

			if (cmd_params.act != DS1302_ACT_RAM) {
				if (!rtc_set_datetime(&t)) {
					logger(LOG_LEVEL_ERROR, "Error updating Pico RTC value.\n");
					goto done;
				}

				logger(LOG_LEVEL_INFO, "Pico RTC value after update.\n");
				print_rtc_datetime(&t);
			}
			result = true;
		}
		else {
			logger(LOG_LEVEL_ERROR, "DS1302 read command execution error for '%c' action.\n", cmd_params.act);
		}
	}
	else if (cmd_params.op == DS1302_OP_WRITE) {
		if (cmd_first_write) {
			const uint8_t orig_data = *dma_buf;						//'dma_buf[0]' is overwritten below

			*dma_buf = 0u;
			if (!ds1302_write_blocking(0x8Eu, 1u)) {
				logger(LOG_LEVEL_ERROR, "Error clearing write-protect bit. Cannot do write operation.\n");
				goto done;
			}
			cmd_first_write = false;

			*dma_buf = orig_data;									//revert back to original data
		}

		uint8_t cmd, data_sz;

		switch (cmd_params.act) {
		case DS1302_ACT_SECONDS:
			cmd = 0x80u;
			*dma_buf = ((cmd_params.input.digits.len / 10u) << 4u) | (cmd_params.input.digits.len % 10u);
			data_sz = 1u;
			break;
		case DS1302_ACT_MINUTES:
			cmd = 0x82u;
			*dma_buf = ((cmd_params.input.digits.len / 10u) << 4u) | (cmd_params.input.digits.len % 10u);
			data_sz = 1u;
			break;
		case DS1302_ACT_HOURS_24:
			cmd = 0x84u;
			*dma_buf = ((cmd_params.input.digits.len / 10u) << 4u) | (cmd_params.input.digits.len % 10u);
			data_sz = 1u;
			break;
		case DS1302_ACT_HOURS_12:
			cmd = 0x84u;
			*dma_buf = (1u << 7u) | (cmd_params.input.hour12.len[0u] << 5u) |
				((cmd_params.input.hour12.len[1u] / 10u) << 4u) | (cmd_params.input.hour12.len[1u] % 10u);
			data_sz = 1u;
			break;
		case DS1302_ACT_DAYS_MONTH:
			cmd = 0x86u;
			*dma_buf = ((cmd_params.input.digits.len / 10u) << 4u) | (cmd_params.input.digits.len % 10u);
			data_sz = 1u;
			break;
		case DS1302_ACT_MONTHS:
			cmd = 0x88u;
			*dma_buf = ((cmd_params.input.digits.len / 10u) << 4u) | (cmd_params.input.digits.len % 10u);
			data_sz = 1u;
			break;
		case DS1302_ACT_DAYS_WEEK:
			cmd = 0x8Au;
			*dma_buf = cmd_params.input.digits.len;
			data_sz = 1u;
			break;
		case DS1302_ACT_YEARS:
			cmd = 0x8Cu;
			*dma_buf = ((cmd_params.input.digits.len / 10u) << 4u) | (cmd_params.input.digits.len % 10u);
			data_sz = 1u;
			break;
		case DS1302_ACT_RAM:
			assert(cmd_params.input.ram.len <= BURST_DATA_SZ);		//'len' is supposed to be guarded in code
			data_sz = cmd_params.input.ram.len;						//zero-out leftover byte(s)
			memset(dma_buf + data_sz, 0, BURST_DATA_SZ - data_sz);

			cmd = 0xFEu;
			data_sz = BURST_DATA_SZ;
			break;
		default:
			assert(false);
		}

		if (__builtin_expect(ds1302_write_blocking(cmd, data_sz), true)) {
			logger(LOG_LEVEL_INFO, "DS1302 write command execution done.\n");
			result = true;
		}
		else {
			logger(LOG_LEVEL_ERROR, "DS1302 write command execution error for '%c' action.\n",
				cmd_params.act);
		}
	}
	else {
		assert(false);
	}

done:
	cmd_token = 0ull;
	atomic_flag_clear(&cmd_ongoing);

	return result;
}
