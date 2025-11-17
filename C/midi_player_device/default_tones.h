#ifndef DEFAULT_TONES_H
#define DEFAULT_TONES_H

#include <stdint.h>

//! Default tone title.
static const char default_title[] = "<NO_NAME>";

//! Default tone data length per channel.
static const uint16_t default_tone_len[1] = { 112 };

//! Default tone data.
static const uint8_t default_tones[112] = {
	102, 59, 7, 0, 243, 251, 7, 0, 185, 101, 0, 0, 0, 0, 0, 0, 102, 59, 7, 0, 192, 182, 6, 0,
	185, 101, 0, 0, 0, 0, 0, 0, 102, 59, 7, 0, 88, 168, 10, 0, 185, 101, 0, 0, 0, 0, 0, 0,
	102, 59, 7, 0, 155, 7, 5, 0, 185, 101, 0, 0, 0, 0, 0, 0, 102, 59, 7, 0, 59, 251, 5, 0,
	185, 101, 0, 0, 0, 0, 0, 0, 222, 122, 14, 0, 192, 182, 6, 0, 97, 199, 0, 0, 0, 0, 0, 0,
	102, 59, 7, 0, 44, 84, 5, 0, 17, 4, 0, 0, 0, 0, 0, 0
};

#endif
