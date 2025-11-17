#include "utilities.h"

#ifdef PICO_BUILD
#include <pico/rand.h>
#else
#include <random>
#endif

#include <cstdlib>
#include <limits>
#include <type_traits>

//! String conversion to unsigned value, up to unsigned long. Accepts octal/hex as per prefix.
template <typename T> requires(std::is_unsigned_v<T>)
bool convert_to(const char *str, T &num) {
	char *end;
	const unsigned long val = std::strtoul(str, &end, 0);
	
	if ((val == ULONG_MAX) || (!val && (end == str))) [[unlikely]] {
		return false;
	}
	if (std::numeric_limits<T>::max() < val) [[unlikely]] {
		return false;
	}
	num = static_cast<T>(val);
	
	return true;
}
template bool convert_to(const char *str, uint8_t &num);			//explicit instantiation
template bool convert_to(const char *str, uint16_t &num);
template bool convert_to(const char *str, uint32_t &num);

//! Generates random data.
//! @param[out] buf Buffer to be filled.
//! @param[in] len \buf length, in bytes.
void gen_random_data(uint8_t *buf, size_t len) {
	union {
		uint64_t raw;
		uint8_t arr[sizeof(uint64_t)];
	} data;
	
	#ifndef PICO_BUILD
	static std::mt19937_64 rng;
	static bool init = false;
	
	if (!init) [[unlikely]] {
		rng.seed(std::random_device{}());
		init = true;
	}
	#endif
	
	for (size_t idx = 0u; idx < len; ++idx) {
		const size_t data_idx = idx % sizeof(data);
		
		if (!data_idx) {											//get new data
			#ifdef PICO_BUILD
			data.raw = get_rand_64();
			#else
			data.raw = rng();
			#endif
		}
		buf[idx] = data.arr[data_idx];
	}
}
