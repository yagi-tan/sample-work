#ifndef USB_XFER_H
#define USB_XFER_H

#include "utilities.h"

#include <string>
#include <vector>

bool xfer_data(uint16_t vendor, uint16_t product, const std::string &title,
	const std::vector<std::vector<pwm_tone_t>> &chan_tones, const std::vector<size_t> &chan_szs,
	size_t chan_total_sz);

#endif
