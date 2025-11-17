#include "interrupts.h"
#include "main.h"
#include "own_pwm.h"
#include "own_usb.h"
#include "utilities.h"

#include <pico/binary_info.h>
#include <pico/util/queue.h>
#include <pico/stdlib.h>

#include <stdbool.h>

#define PWM_PIN_BASE	10u
#define UART_PIN_RX		1u
#define UART_PIN_TX		0u

static queue_t q;													//!< Event loop queue.

int main() {
	bool result = true;
	
	//host setup
	//**********************************************************************************
	bi_decl(bi_program_description("USB MIDI player based on buzzer tone generator."));
	bi_decl(bi_2pins_with_func(UART_PIN_RX, UART_PIN_TX, GPIO_FUNC_UART));
	bi_decl(bi_1pin_with_func(PWM_PIN_BASE + 0u, GPIO_FUNC_PIO0));
	bi_decl(bi_1pin_with_func(PWM_PIN_BASE + 1u, GPIO_FUNC_PIO0));
	bi_decl(bi_1pin_with_func(PWM_PIN_BASE + 2u, GPIO_FUNC_PIO0));
	bi_decl(bi_1pin_with_func(PWM_PIN_BASE + 3u, GPIO_FUNC_PIO0));
	
	stdio_uart_init_full(uart0, PICO_DEFAULT_UART_BAUD_RATE, UART_PIN_TX, UART_PIN_RX);
	//**********************************************************************************
	
	result &= setup_interrupts();
	result &= own_usb_init();
	
	if (__builtin_expect(result, true)) {
		own_pwm_global_setup(PWM_PIN_BASE);
		own_pwm_play_default();
		
		queue_init(&q, sizeof(own_evt_t), 4u);
		
		own_evt_t evt;
		uint8_t status_chk = 0u;
		
		while (true) {
			if (queue_try_remove(&q, &evt)) {
				switch (evt.type) {
				case EVT_GOT_METADATA:
					own_pwm_evt_metadata(evt.data.metadata.json, evt.data.metadata.json_len);
					break;
				case EVT_GOT_TONE:
					own_pwm_evt_tone(evt.data.tone.tones, evt.data.tone.tones_raw);
					break;
				case EVT_PLAY_START:
					own_pwm_evt_start();
					break;
				case EVT_PLAY_STOP:
					own_pwm_evt_stop();
					break;
				}
			}
			else {
				sleep_ms(250u);
				
				if (++status_chk >= 4u) {							//report every 1 sec
					own_pwm_report_status();
					status_chk = 0u;
				}
			}
		}
	}
	
	queue_free(&q);
	own_pwm_global_cleanup();
	
	logger(LOG_LEVEL_WARN, "Program exiting...\n");
	
	return 0;
}

//! Report event to be handled later.
//! @param[in] evt Event details.
//! @return True if event is registered successfully (queue is not full).
bool report_evt(const own_evt_t *evt) {
	return queue_try_add(&q, evt);
}
