#include "utilities.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#ifndef PICO_BUILD
#include <stdalign.h>
#include <x86intrin.h>
#endif

//! Add each byte into single value.
//! @param[in] data Byte values. Must be aligned to at least \ref BLOCK_SIZE -byte boundary.
//! @param[in] data_sz \b data value count. Must be multiples of \ref BLOCK_SIZE and x &lt; 2^24.
//! @return Total value, or UINT32_MAX if parameter is invalid.
uint32_t simd_add_bytes(const uint8_t *data, size_t data_sz) {
	if (__builtin_expect(!data, false)) {
		logger(LOG_LEVEL_ERROR, "Invalid data pointer.\n");
		return UINT32_MAX;
	}
	if (__builtin_expect(((uintptr_t) data) % SIMD_BLOCK_SIZE, false)) {
		logger(LOG_LEVEL_ERROR, "Data pointer %p -> %"PRIuPTR" not aligned to %u.\n", data, (uintptr_t) data,
			SIMD_BLOCK_SIZE);
		return UINT32_MAX;
	}
	if (__builtin_expect(data_sz % SIMD_BLOCK_SIZE, false)) {
		logger(LOG_LEVEL_ERROR, "Data size not multiples of %u.\n", SIMD_BLOCK_SIZE);
		return UINT32_MAX;
	}
	if (__builtin_expect(data_sz >= (1u << 24u), false)) {
		logger(LOG_LEVEL_ERROR, "Data size too large.\n");
		return UINT32_MAX;
	}
	
	#ifdef PICO_BUILD
	uint32_t sums[4u] = {0u, 0u, 0u, 0u};
	
	for (size_t i = 0u; i < data_sz; i += SIMD_BLOCK_SIZE) {
		sums[0u] += (data[i + 0u] + data[i + 1u]);
		sums[1u] += (data[i + 2u] + data[i + 3u]);
		sums[2u] += (data[i + 4u] + data[i + 5u]);
		sums[3u] += (data[i + 6u] + data[i + 7u]);
	}
	return (sums[0u] + sums[1u] + sums[2u] + sums[3u]);
	#else
	alignas(8) const __m64 zeros = _mm_setzero_si64();
	alignas(8) __m64 result = _mm_setzero_si64();
	
	for (size_t i = 0u; i < data_sz; i += SIMD_BLOCK_SIZE) {
		result = _mm_add_si64(result, _mm_sad_pu8(*(const __m64*)(data + i), zeros));
	}
	return _mm_cvtm64_si64(result);
	#endif
}

//! Calculates minimum memory size that fits SIMD function requirement (e.g. multiples of
//! \ref SIMD_BLOCK_SIZE).
//! @param[in] align Memory alignment, in bytes.
//! @param[in] actual_sz Actual memory size used by user, in bytes.
//! @return Adjusted memory size, in bytes.
size_t simd_calc_mem_size(size_t align, size_t actual_sz) {
	const div_t val = div(actual_sz, align);
	return (val.quot * align) + (val.rem ? align : 0u);
}

//! Helper function to add bytes with random buffer by copying data into properly aligned/sized memory.
//! @param[in] data User data.
//! @param[in] data_sz \b data size, in bytes.
//! @return \ref simd_add_bytes() return value, or UINT32_MAX if memory allocation failed.
uint32_t simd_copy_and_add_bytes(const uint8_t *data, size_t data_sz) {
	const size_t buf_sz = simd_calc_mem_size(SIMD_BLOCK_SIZE, data_sz);
	uint8_t *buf = aligned_alloc(SIMD_BLOCK_SIZE, buf_sz);
	uint32_t result;
	
	if (__builtin_expect(!!buf, true)) {
		memcpy(buf, data, data_sz);
		simd_pad_zero_mem(buf, data_sz, buf_sz);
		result = simd_add_bytes(buf, buf_sz);
		free(buf);
	}
	else {
		logger(LOG_LEVEL_ERROR, "Failed allocating SIMD temp memory.\n");
		result = UINT32_MAX;
	}
	
	return result;
}

//! Helper function to pad zeroes to memory, usually when allocated size is larger than actual usage.
//! @param[out] data User data.
//! @param[in] actual_sz Actual memory size used by user, in bytes.
//! @param[in] data_sz \b data size, in bytes.
void simd_pad_zero_mem(uint8_t *data, size_t actual_sz, size_t data_sz) {
	if (actual_sz < data_sz) {
		memset(data + actual_sz, 0, data_sz - actual_sz);
	}
}

#ifdef PICO_BUILD
//! Due to inability to allocate aligned memory in Pico (missing 'posix_memalign()'), this function allocates
//! a bit larger buffer and shift the pointer to match the requirement.
//! @param[in] actual_sz Actual memory size used by user, in bytes.
//! @param[out] data Aligned \b data_raw, to be used for normal operation. Cannot be NULL.
//! @param[out] data_raw Allocated memory pointer, to be used by free(). Cannot be NULL.
//! @return 0 if allocation failed, or value returned by \ref simd_calc_mem_size() to be used by
//!			\ref simd_add_bytes().
size_t simd_alloc_mem(size_t actual_sz, uint8_t **data, uint8_t **data_raw) {
	const size_t data_sz = simd_calc_mem_size(SIMD_BLOCK_SIZE, actual_sz);
	uint8_t *ptr = malloc(data_sz + SIMD_BLOCK_SIZE - 1u);
	
	if (__builtin_expect(!ptr, false)) {
		return 0u;
	}
	*data_raw = ptr;
	
	const uint8_t shift = SIMD_BLOCK_SIZE - (((uintptr_t) ptr) % SIMD_BLOCK_SIZE);
	*data = (uint8_t*)((shift == SIMD_BLOCK_SIZE) ? ptr : ptr + shift);
	
	return data_sz;
}
#endif
