#include <FreeRTOS.h>
#include <projdefs.h>
#include <task.h>
#include <timers.h>

#include "ds1302.h"
#include "interrupts.h"
#include "utilities.h"

#include <hardware/dma.h>
#include <hardware/irq.h>
#include <hardware/rtc.h>
#include <hardware/uart.h>
#include <pico/binary_info.h>
#include <pico/stdlib.h>

#include <inttypes.h>
#include <math.h>
#include <stdio.h>

constexpr int8_t DS1302_PIO_PIN_CE = 10;
constexpr int8_t DS1302_PIO_PIN_IO = (DS1302_PIO_PIN_CE + 1);
constexpr int8_t DS1302_PIO_PIN_SCLK = (DS1302_PIO_PIN_CE + 2);
constexpr int8_t LED_PIN = 25;
constexpr int8_t UART_PIN_RX = 1;
constexpr int8_t UART_PIN_TX = 0;

constexpr uint8_t CMD_BUF_LEN = 64u;
static volatile uint8_t cmd_buf[CMD_BUF_LEN];						//!< Null-terminated command string.
static volatile bool cmd_busy = false;

constexpr uint8_t UART_BUF_LEN = 128u;
static uart_inst_t *const UART_INST = uart0;
constexpr uint32_t UART_RX_GAP = 100'000u;							//!< Gap between UART RX data, in usecs.
static int uart_alarm = -1, uart_dma_ch = -1;
//! DMA transfer count value when last checked to detect UART RX data silence.
static volatile uint32_t uart_dma_tx = UART_BUF_LEN;
static volatile uint8_t uart_buf[2u][UART_BUF_LEN];
static volatile uint8_t uart_buf_idx[2u] = {0u, UINT8_MAX};			//!< 0:DMA/IRQ, 1:user-space
static volatile uint8_t uart_data_len = 0u;
static volatile bool uart_empty = true, uart_overrun = false;		//!< UART FIFO states.

constexpr configSTACK_DEPTH_TYPE STACK_DEPTH = 1024u;				//!< In stack element, not bytes.
static TaskHandle_t taskHandleInput;
static StackType_t taskStackCmd[STACK_DEPTH], taskStackInput[STACK_DEPTH];
static StaticTask_t taskTcbCmd, taskTcbInput;
static StaticTimer_t timerTcbStatus;

//! Timer callback for current time and LED blinking.
static void timer_status([[maybe_unused]] TimerHandle_t timer) {
	static uint8_t idxLed = 0u, idxTime = 0u;

	if (__builtin_expect(idxLed >= 17u, false)) {
		gpio_put(LED_PIN, true);
		idxLed = 0u;
	}
	else if (__builtin_expect(idxLed >= 2u, true)) {
		gpio_put(LED_PIN, false);
	}
	++idxLed;

	if (__builtin_expect(++idxTime >= 25u, false)) {
		datetime_t t;

		if (__builtin_expect(rtc_get_datetime(&t), true)) {
			print_rtc_datetime(&t);
		}
		else {
			logger(LOG_LEVEL_ERROR, "Error getting initial Pico RTC value.\n");
		}
		idxTime = 0u;
	}
}

//! Executes DS1302 command after being notified of valid command by \ref taskInput().
//! @param[in] param Not used.
static portTASK_FUNCTION_PROTO(taskCmd, param);
portTASK_FUNCTION(taskCmd, param) {
	(void) param;

	uint64_t token = 0ull;

	while (true) {
		bool result = false;

		ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

		logger(LOG_LEVEL_INFO, "Executing DS1302 command.\n");

		for (uint8_t idx = 0u; idx < CMD_BUF_LEN; ++idx) {
			ds1302_cmd_flags_t flag;

			if (idx == 0u) {
				if (cmd_buf[0u] == '\0') {
					logger(LOG_LEVEL_ERROR, "Got empty DS1302 command.\n");
					break;
				}
				flag = DS1302_CMD_FLAG_START;
			}
			else if (cmd_buf[idx + 1u] == '\0') {
				flag = DS1302_CMD_FLAG_END;
			}
			else {
				flag = DS1302_CMD_FLAG_NEXT;
			}

			result = ds1302_command(cmd_buf[idx], flag, &token);
			if (!result || (flag == DS1302_CMD_FLAG_END)) {			//bad result or end reached
				break;
			}
		}

		if (!result || !ds1302_command_exec(token)) {
			char cmd_hex[CMD_BUF_LEN * 3u + 1u];					//eats stack
			uint8_t idx;											//tracks cmd length

			for (idx = 0u; idx < CMD_BUF_LEN; ++idx) {
				const uint8_t cmd = cmd_buf[idx];

				if (cmd == '\0') {
					break;
				}
				snprintf(cmd_hex + idx * 3u, sizeof(cmd_hex) - idx * 3u, "%02X ", cmd);
			}
			//ignore space at the end if there's data, else put at front
			cmd_hex[idx * 3u - (!!idx)] = '\0';

			logger(LOG_LEVEL_ERROR, "Exec error DS1302 command: %s\n", cmd_hex);
		}

		cmd_buf[0u] = '\0';
		cmd_busy = false;											//ready for next command
		xTaskNotifyGive(taskHandleInput);
	}
}

//! Handles UART input after being notified by \ref uart_alarm_irq_isr(), or \ref taskCmd() after command
//! finished executing. General format is "$&lt;act&gt;&lt;op&gt;&lt;param&gt;\n", where '$'/'\n' mark command
//! start/end, respectively.
//! @param[in] param \ref taskCmd() task handle.
static portTASK_FUNCTION_PROTO(taskInput, param);
portTASK_FUNCTION(taskInput, param) {
	uint8_t cmd_idx = 0u;
	bool cmd_bad = false, cmd_started = false;

	while (true) {
		ulTaskNotifyTake(pdTRUE, portMAX_DELAY);					//wait for new input

		if (uart_buf_idx[1u] != UINT8_MAX) {						//got unchecked data
			volatile const uint8_t *uart_data = uart_buf[uart_buf_idx[1u]];

			logger(LOG_LEVEL_INFO, "Got input from UART.\n");

			if (__builtin_expect(uart_data_len > UART_BUF_LEN, false)) {
				logger(LOG_LEVEL_ERROR, "uart_data_len:%u too large, clamped.\n", uart_data_len);
				uart_data_len = UART_BUF_LEN;
			}

			for (uint8_t idx = 0u; idx < uart_data_len; ++idx) {
				uint8_t cmd = uart_data[idx];

				if (cmd == '$') {
					if (cmd_started) {
						logger(LOG_LEVEL_WARN, "Command start marker found again. Restart command.\n");
					}

					cmd_idx = 0u;
					cmd_started = true;
				}
				else if (__builtin_expect(cmd_started, true)) {
					cmd = (cmd != '\n') ? cmd : '\0';
					if (__builtin_expect(cmd_idx < CMD_BUF_LEN, true)) {
						cmd_buf[cmd_idx++] = cmd;
					}
					else {
						logger(LOG_LEVEL_ERROR, "Command buffer overflow. Restart command.\n");
						cmd_started = false;
					}

					if (cmd_started && (cmd == '\0')) {
						cmd_busy = true;
						xTaskNotifyGive((TaskHandle_t) param);

						//wait for command to complete. timer may also wake up task, so check 'cmd_busy' too
						while (cmd_busy) {
							ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
						}

						cmd_started = false;						//find new command
					}
				}
			}

			//overrun state only goes for 1st buffer then gets reset, so keep state until UART FIFO is empty
			//(end of input)
			cmd_bad |= uart_overrun;
			if (__builtin_expect(uart_empty && cmd_bad, false)) {
				if (cmd_started) {									//command still ongoing
					logger(LOG_LEVEL_ERROR, "UART FIFO overrun. Assume command at end corrupted.\n");
					cmd_started = false;
				}

				cmd_bad = false;
			}

			uart_buf_idx[1u] = UINT8_MAX;							//mark as not used after checking
		}
	}
}

//! Callback for UART RX data gap test to conclude input has completed. This is similar to UART UARTRTINTR
//! interrupt that's unusable when paired with DMA as FIFO is always emptied before timeout. It's possible for
//! DMA to still transferring data when silence is detected, so need to check for DMA busy before swapping
//! buffer. Delegates to \ref taskInput() for actual input processing.
static void uart_alarm_irq_isr() {
	dma_channel_hw_t *hw_dma_ch = dma_channel_hw_addr(uart_dma_ch);
	bool got_input = false;

	if (__builtin_expect(hw_dma_ch->transfer_count == UART_BUF_LEN, true)) {}	//no data at all
	else if (__builtin_expect(hw_dma_ch->transfer_count != uart_dma_tx, false)) {
		uart_dma_tx = hw_dma_ch->transfer_count;					//got new data, record checkpoint
	}
	else {															//data has stopped, process new data
		uint8_t next_idx = uart_buf_idx[0u] ? 0u : 1u;				//use different buffer
		//user still use buffer; keep using current buffer
		next_idx = (uart_buf_idx[1u] == UINT8_MAX) ? next_idx : uart_buf_idx[0u];

		if (next_idx != uart_buf_idx[0u]) {							//change DMA buffer
			volatile uart_hw_t *hw_uart = uart_get_hw(UART_INST);	//UART statuses
			//it's expected for buffer to contain whole current input and leave FIFO empty to be filled with
			//next input while DMA is being restarted below. FIFO not empty = there's still data for current
			//input.
			uart_empty = hw_uart->fr & UART_UARTFR_RXFE_BITS;
			//UART_UARTIMSC_OEIM interrupt weirdly doesn't work (it only gets triggered once at first overrun
			//occurrence then silent as if disabled), so opt to use UARTRSR register. FIFO overrun = current
			//input is not terminated properly.
			uart_overrun = hw_uart->rsr & UART_UARTRSR_OE_BITS;
			hw_clear_bits(&hw_uart->rsr, UART_UARTRSR_OE_BITS);		//always clear overrun bit

			dma_channel_abort(uart_dma_ch);
			dma_channel_wait_for_finish_blocking(uart_dma_ch);
			uart_data_len = hw_dma_ch->write_addr - (io_rw_32) uart_buf[uart_buf_idx[0u]];
			dma_channel_set_write_addr(uart_dma_ch, uart_buf[next_idx], true);

			uart_buf_idx[1u] = uart_buf_idx[0u];
			uart_buf_idx[0u] = next_idx;
			uart_dma_tx = UART_BUF_LEN;

			got_input = true;
		}
	}

	timer_hw_t *hw_timer = timer_get_instance(PICO_DEFAULT_TIMER);
	hw_clear_bits(&hw_timer->intr, 1 << uart_alarm);				//clear alarm interrupt
	hw_timer->alarm[uart_alarm] = hw_timer->timerawl + UART_RX_GAP;	//rearm alarm

	if (__builtin_expect(got_input, false)) {
		BaseType_t has_woken = pdFALSE;
		vTaskNotifyGiveFromISR(taskHandleInput, &has_woken);
		portYIELD_FROM_ISR(has_woken);
	}
}

int main() {
	//host setup
	//**********************************************************************************
	bi_decl(bi_program_description("FreeRTOS program to communicate with DS1302 RTC module."));
	bi_decl(bi_1pin_with_name(LED_PIN, "On-board LED"));
	bi_decl(bi_2pins_with_names(UART_PIN_RX, "UART RX", UART_PIN_TX, "UART TX"));
	bi_decl(bi_3pins_with_names(DS1302_PIO_PIN_CE, "DS1302 chip enable", DS1302_PIO_PIN_IO, "DS1302 I/O",
		DS1302_PIO_PIN_SCLK, "DS1302 serial clock"));

	gpio_init(LED_PIN);
	gpio_set_dir(LED_PIN, GPIO_OUT);
	//**********************************************************************************

	if (__builtin_expect(!setup_interrupts(), false)) {
		goto error;
	}

	//UART+DMA+alarm setup for UART RX
	//**********************************************************************************
	uart_dma_ch = dma_claim_unused_channel(true);

	{
		timer_hw_t *hw_timer = timer_get_instance(PICO_DEFAULT_TIMER);
		uart_hw_t *hw_uart = uart_get_hw(UART_INST);

		dma_channel_config_t dma_cfg = dma_channel_get_default_config(uart_dma_ch);
		channel_config_set_read_increment(&dma_cfg, false);
		channel_config_set_write_increment(&dma_cfg, true);
		channel_config_set_dreq(&dma_cfg, UART_DREQ_NUM(UART_INST, false));
		channel_config_set_transfer_data_size(&dma_cfg, DMA_SIZE_8);
		channel_config_set_irq_quiet(&dma_cfg, true);

		dma_channel_set_read_addr(uart_dma_ch, &hw_uart->dr, false);
		dma_channel_set_write_addr(uart_dma_ch, uart_buf[uart_buf_idx[0u]], false);
		dma_channel_set_transfer_count(uart_dma_ch, dma_encode_transfer_count(UART_BUF_LEN), false);
		dma_channel_set_config(uart_dma_ch, &dma_cfg, true);

		stdio_uart_init_full(UART_INST, 115200, UART_PIN_TX, UART_PIN_RX);
		stdio_set_chars_available_callback(nullptr, nullptr);
		uart_set_fifo_enabled(UART_INST, true);
		uart_set_format(UART_INST, 8u, 1u, UART_PARITY_NONE);
		uart_set_hw_flow(UART_INST, false, false);

		uart_alarm = timer_hardware_alarm_claim_unused(hw_timer, true);
		irq_set_exclusive_handler(TIMER_ALARM_IRQ_NUM(hw_timer, uart_alarm), uart_alarm_irq_isr);
		irq_set_enabled(TIMER_ALARM_IRQ_NUM(hw_timer, uart_alarm), true);
		hw_timer->alarm[uart_alarm] = hw_timer->timerawl + UART_RX_GAP;
		hw_set_bits(&hw_timer->inte, 1 << uart_alarm);
	}
	//**********************************************************************************

	//DS1302 setup. need to be put after stdio UART initialisation.
	if (__builtin_expect(!ds1302_init(DS1302_PIO_PIN_CE), false)) {
		goto error;
	}

	{
		TaskHandle_t task = xTaskCreateStatic(taskCmd, "cmd", STACK_DEPTH, nullptr, 3, taskStackCmd,
			&taskTcbCmd);
		if (__builtin_expect(!task, false)) {
			logger(LOG_LEVEL_ERROR, "Error creating DS1302 command task.\n");
			goto error;
		}

		taskHandleInput = xTaskCreateStatic(taskInput, "uart", STACK_DEPTH, task, 2, taskStackInput,
			&taskTcbInput);
		if (__builtin_expect(!task, false)) {
			logger(LOG_LEVEL_ERROR, "Error creating UART input task.\n");
			goto error;
		}
	}

	{
		TimerHandle_t timer = xTimerCreateStatic("status", pdMS_TO_TICKS(200), pdTRUE, nullptr, timer_status,
			&timerTcbStatus);
		if (__builtin_expect(!timer, false)) {
			logger(LOG_LEVEL_ERROR, "Error creating status timer.\n");
			goto error;
		}
		if (__builtin_expect(xTimerStart(timer, 0) != pdPASS, false)) {
			logger(LOG_LEVEL_ERROR, "Error starting status timer.\n");
			goto error;
		}
	}

	{
		datetime_t t = {
			.year = 0,
			.month = 1,
			.day = 1,
			.dotw = 0,
			.hour = 0,
			.min = 0,
			.sec = 0
		};

		rtc_init();
		if (!rtc_set_datetime(&t)) {
			logger(LOG_LEVEL_ERROR, "Error setting initial Pico RTC value.\n");
			goto error;
		}
		busy_wait_ms(1000u);										//to allow RTC to prepare itself

		if (!rtc_running()) {
			logger(LOG_LEVEL_ERROR, "Pico RTC not running.\n");
			goto error;
		}
	}

	logger(LOG_LEVEL_INFO, "Starting scheduler.\n");
	vTaskStartScheduler();

	while (true) {
		tight_loop_contents();
	}

	return 0;

error:
	logger(LOG_LEVEL_WARN, "Program exiting...\n");

	return -1;
}

void vApplicationStackOverflowHook([[maybe_unused]] TaskHandle_t xTask, [[maybe_unused]] char *pcTaskName) {
	logger(LOG_LEVEL_CRITICAL, "Stack overflow\n");

	while (true) {
		__asm volatile ("nop");
	}
}

void vApplicationMallocFailedHook() {
	logger(LOG_LEVEL_CRITICAL, "Malloc failed\n");

	while (true) {
		__asm volatile ("nop");
	}
}
