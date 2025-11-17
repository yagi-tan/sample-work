#ifndef MAIN_H
#define MAIN_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
	EVT_GOT_METADATA,												//!< MIDI metadata has been received.
	EVT_GOT_TONE,													//!< MIDI tones has been received.
	EVT_PLAY_START,													//!< Start playing MIDI.
	EVT_PLAY_STOP													//!< Stop playing MIDI.
} own_evt_type_t;

typedef struct {
	own_evt_type_t type;
	union {
		struct {
			//! JSON string. Change ownership after reporting.
			const char *json;
			uint16_t json_len;										//!< \ref json length, in bytes.
		} metadata;
		struct {
			//! Tone data. Change ownership after reporting.
			const uint8_t *tones;
			//! \ref tones raw pointer used for deletion. Needed due to \ref simd_alloc_mem().
			const uint8_t *tones_raw;
		} tone;
	} data;
} own_evt_t;

bool report_evt(const own_evt_t *evt);

#endif
