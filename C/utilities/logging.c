#include "utilities.h"

#include <stdarg.h>
#include <stdio.h>

#ifdef UART_USE_SERIAL
#include <pico/time.h>

//! Sends raw 7-bit data to stdout, adjusted for serial (instead of TTL) UART transmission.
void send_serial(char c, uint32_t ms) {
	putchar((c << 1) | 0x01);
	if (__builtin_expect(ms, 0u)) {
		sleep_ms(ms);
	}
}

//! Helper function to loop through 7-bit string to send via \ref send_serial().
void send_serial_str(const char *str, size_t len, uint32_t ms) {
	if (__builtin_expect(len > 0, 1)) {
		for (size_t i = 0u; i < len; ++i) {
			send_serial(buf[i], 0u);
		}
	}
}
#endif

//! Prints 7-bit string, replacing \b printf(), adjusted for serial (instead of TTL) UART transmission.
void logger(enum LogLevel level, const char *fmt, ...) {
	const size_t header_sz = 4u;									//line header (level='[X] ') size
	static char buf[1024u];
	
	va_list args;
	va_start(args, fmt);
	
	buf[0u] = '[';
	switch (level) {
	case LOG_LEVEL_TRACE:
		buf[1u] = 'T';
		break;
	case LOG_LEVEL_DEBUG:
		buf[1u] = 'D';
		break;
	case LOG_LEVEL_INFO:
		buf[1u] = 'I';
		break;
	case LOG_LEVEL_WARN:
		buf[1u] = 'W';
		break;
	case LOG_LEVEL_ERROR:
		buf[1u] = 'E';
		break;
	case LOG_LEVEL_CRITICAL:
		buf[1u] = 'C';
		break;
	}
	buf[2u] = ']';
	buf[3u] = ' ';
	
	const size_t len = vsnprintf(buf + header_sz, sizeof(buf) - header_sz, fmt, args) + header_sz;
	#ifdef UART_USE_SERIAL
	send_serial_str(buf, len, 0u);
	#else
	fwrite(buf, 1u, len, stdout);
	#endif
}
