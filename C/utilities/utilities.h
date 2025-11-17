#ifndef UTILITIES_H
#define UTILITIES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct __attribute__((__packed__)) {						//!< PWM-generated tone.
	uint32_t dur;													//!< Tone play duration, in usecs.
	uint32_t freq;													//!< Tone frequency, in mHz.
} pwm_tone_t;

void convert_to_hex(const uint8_t *data, uint32_t len, char *buf);

#ifdef __cplusplus
template<typename T> bool convert_to(const char *str, T &num);
#endif

#ifdef __cplusplus
extern "C" {
#endif

void gen_random_data(uint8_t *buf, size_t len);

#ifdef __cplusplus
}
#endif

//logging-related facility
//**************************************************************************************
//! Straight copy from SPDLOG_LEVEL_* values.
enum LogLevel {
	LOG_LEVEL_TRACE = 0,
	LOG_LEVEL_DEBUG = 1,
	LOG_LEVEL_INFO = 2,
	LOG_LEVEL_WARN = 3,
	LOG_LEVEL_ERROR = 4,
	LOG_LEVEL_CRITICAL = 5
};

#ifdef UART_USE_SERIAL
void send_serial(char c, uint32_t ms);
void send_serial_str(const char *str, size_t len, uint32_t ms);
#endif

#ifdef __cplusplus
#include <cstdio>

#ifdef PICO_BUILD
#include <fmt/format.h>

#include <string>

//! Helper function to output log string to console (fwrite/serial).
//! @param[in] header Line header (level='[X] '). Size is fixed to 4.
//! @param[in] str Log string.
template<typename... T> void logger_console(const char *header, fmt::format_string<T...> fmt, T&&... args) {
	const std::string &str = fmt::vformat(fmt, fmt::make_format_args(args...));
	const size_t header_sz = 4u;
	
	#ifdef UART_USE_SERIAL
	send_serial_str(header, header_sz, 0u);
	send_serial_str(str.c_str(), str.size(), 0u);
	#else
	fwrite(header, 1u, header_sz, stdout);
	fwrite(str.c_str(), 1u, str.size(), stdout);
	#endif
}
#else
#include <spdlog/spdlog.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/stdout_sinks.h>

#include <memory>
#include <vector>

void logger_exit();
bool logger_init();
#endif

template<LogLevel level, typename... T> requires(level == LogLevel::LOG_LEVEL_TRACE)
void logger(fmt::format_string<T...> fmt, T&&... args) {
	#ifdef PICO_BUILD
	logger_console("[T] ", fmt, std::forward<T>(args)...);
	#else
	spdlog::trace(fmt, std::forward<T>(args)...);
	#endif
}
template<LogLevel level, typename... T> requires(level == LogLevel::LOG_LEVEL_DEBUG)
void logger(fmt::format_string<T...> fmt, T&&... args) {
	#ifdef PICO_BUILD
	logger_console("[D] ", fmt, std::forward<T>(args)...);
	#else
	spdlog::debug(fmt, std::forward<T>(args)...);
	#endif
}
template<LogLevel level, typename... T> requires(level == LogLevel::LOG_LEVEL_INFO)
void logger(fmt::format_string<T...> fmt, T&&... args) {
	#ifdef PICO_BUILD
	logger_console("[X] ", fmt, std::forward<T>(args)...);
	#else
	spdlog::info(fmt, std::forward<T>(args)...);
	#endif
}
template<LogLevel level, typename... T> requires(level == LogLevel::LOG_LEVEL_WARN)
void logger(fmt::format_string<T...> fmt, T&&... args) {
	#ifdef PICO_BUILD
	logger_console("[W] ", fmt, std::forward<T>(args)...);
	#else
	spdlog::warn(fmt, std::forward<T>(args)...);
	#endif
}
template<LogLevel level, typename... T> requires(level == LogLevel::LOG_LEVEL_ERROR)
void logger(fmt::format_string<T...> fmt, T&&... args) {
	#ifdef PICO_BUILD
	logger_console("[E] ", fmt, std::forward<T>(args)...);
	#else
	spdlog::error(fmt, std::forward<T>(args)...);
	#endif
}
template<LogLevel level, typename... T> requires(level == LogLevel::LOG_LEVEL_CRITICAL)
void logger(fmt::format_string<T...> fmt, T&&... args) {
	#ifdef PICO_BUILD
	logger_console("[C] ", fmt, std::forward<T>(args)...);
	#else
	spdlog::critical(fmt, std::forward<T>(args)...);
	#endif
}
#else
void logger(enum LogLevel level, const char *fmt, ...) __attribute__((__format__(__printf__, 2, 3)));
#endif
//**************************************************************************************

//SIMD-related facility
//**************************************************************************************
#define SIMD_BLOCK_SIZE 8u											//!< Byte size consumed per process block.

#ifdef __cplusplus
extern "C" {
#endif

uint32_t simd_add_bytes(const uint8_t *data, size_t data_sz);
size_t simd_calc_mem_size(size_t align, size_t actual_sz);
uint32_t simd_copy_and_add_bytes(const uint8_t *data, size_t data_sz);
void simd_pad_zero_mem(uint8_t *data, size_t actual_sz, size_t data_sz);

#ifdef PICO_BUILD
size_t simd_alloc_mem(size_t actual_sz, uint8_t **data, uint8_t **data_raw);
#endif

#ifdef __cplusplus
}
#endif
//**************************************************************************************

#endif
