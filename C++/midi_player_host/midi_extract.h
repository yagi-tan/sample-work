#ifndef MIDI_EXTRACT_H
#define MIDI_EXTRACT_H

#include "utilities.h"

#include <string>
#include <vector>

bool proc_midi(const char *path, std::string &title, std::vector<std::vector<pwm_tone_t>> &chan_tones);

#endif
