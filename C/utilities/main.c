#include "utilities.h"

//! Converts binary data into string in hex format.
//! @param[in] data Data to be converted.
//! @param[in] len Data length, in bytes.
//! @param[out] buf Output buffer to store the string. Must be x &ge; \b length * 2 + 1 (NULL terminated).
void convert_to_hex(const uint8_t *data, uint32_t len, char *buf) {
	for (uint32_t i = 0u; i < len; ++i) {
		const uint8_t val = data[i];
		
		for (uint8_t j = 0u; j < 2u; ++j) {
			const uint8_t part = (val & (0xF0u >> (j * 4u))) >> (4u * (j ^ 1u));
			buf[i * 2u + j] = (part > 9u) ? 'A' + (int8_t)(part - 10u) : '0' + (int8_t) part;
		}
	}
	buf[len * 2u] = '\0';
}
