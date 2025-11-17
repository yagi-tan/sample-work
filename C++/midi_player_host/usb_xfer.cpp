#include "usb_xfer.h"
#include "utilities.h"

#include <libusb.h>

#include <nlohmann/json.hpp>
using nlohmann::json;

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <future>
#include <memory>

const uint8_t USB_BULK_ENDPOINT = 1u;					//!< USB endpoint used for bulk xfer.
const int USB_DEFAULT_INTF = 0;							//!< USB device only has 1 interface.
const uint32_t USB_TIMEOUT = 5000u;						//!< USB xfer timeout, in msecs.

static void usb_msg(libusb_context*, enum libusb_log_level level, const char *str) {
	switch (level) {
		case LIBUSB_LOG_LEVEL_ERROR:
			logger<LOG_LEVEL_ERROR>("usb: {:s}", str);
			break;
		case LIBUSB_LOG_LEVEL_WARNING:
			logger<LOG_LEVEL_WARN>("usb: {:s}", str);
			break;
		case LIBUSB_LOG_LEVEL_INFO:
			logger<LOG_LEVEL_INFO>("usb: {:s}", str);
			break;
		default:
			break;
	}
}

//! Transfer channel tones to device via USB.
//! @param[in] vendor Target USB device vendor ID.
//! @param[in] product Target USB device product ID.
//! @param[in] title MIDI file title metadata, if any.
//! @param[in] chan_tones MIDI track-channel tones.
//! @return True if no error has occurred.
bool xfer_data(uint16_t vendor, uint16_t product, const std::string &title,
const std::vector<std::vector<pwm_tone_t>> &chan_tones, const std::vector<size_t> &chan_szs,
size_t chan_total_sz) {
	std::unique_ptr<uint8_t, decltype(free)*> chan_data{nullptr, free};
	std::string meta_data;
	uint32_t chan_csum;
	
	libusb_device_handle *dev_handle = nullptr;
	int ret;
	bool result = true;
	
	//prepares channel tones for bulk xfer
	//**********************************************************************************
	//alloc buffer for entire channel
	const size_t chan_data_sz = simd_calc_mem_size(SIMD_BLOCK_SIZE, chan_total_sz);
	chan_data.reset((uint8_t*) aligned_alloc(SIMD_BLOCK_SIZE, chan_data_sz));
	if (!chan_data) [[unlikely]] {
		logger<LOG_LEVEL_ERROR>("Error channel data alloc for USB xfer.\n");
		return false;
	}
	
	size_t offset = 0u;
	for (const auto &tones : chan_tones) {							//copy tone data in sequence
		if (offset >= chan_total_sz) {								//in case truncation happens
			break;
		}
		
		const size_t sz = tones.size() * sizeof(pwm_tone_t);
		memcpy(chan_data.get() + offset, tones.data(), sz);
		offset += sz;
	}
	simd_pad_zero_mem(chan_data.get(), chan_total_sz, chan_data_sz);
	chan_csum = simd_add_bytes(chan_data.get(), chan_data_sz);
	if (chan_csum == UINT32_MAX) {
		logger<LOG_LEVEL_ERROR>("Error calculating channel data checksum.\n");
		return false;
	}
	//**********************************************************************************
	
	//prepares JSON metadata for control xfer
	//**********************************************************************************
	json meta = json::object();
	meta["title"] = title;
	meta["checksum"] = chan_csum;
	meta["channels"] = chan_szs;
	
	meta_data = meta.dump(-1, ' ', false, json::error_handler_t::ignore);
	logger<LOG_LEVEL_DEBUG>("Metadata:\n{:s}\n", meta_data);
	//**********************************************************************************
	
	//USB setup/xfer
	//**********************************************************************************
	const libusb_init_option opts[] {
		{
			.option = LIBUSB_OPTION_LOG_LEVEL,
			.value = {
				#ifdef NDEBUG
				.ival = LIBUSB_LOG_LEVEL_WARNING
				#else
				.ival = LIBUSB_LOG_LEVEL_DEBUG
				#endif
			}
		},
		{
			.option = LIBUSB_OPTION_LOG_CB,
			.value = {
				.log_cbval = usb_msg
			}
		}
	};
	
	ret = libusb_init_context(nullptr, opts, sizeof(opts) / sizeof(*opts));
	if (ret) [[unlikely]] {
		logger<LOG_LEVEL_CRITICAL>("Error setting up libusb: {:s}\n", libusb_strerror(ret));
		return false;
	}
	
	dev_handle = libusb_open_device_with_vid_pid(nullptr, vendor, product);
	if (!dev_handle) {
		logger<LOG_LEVEL_ERROR>("Target USB device '{:d}:{:d}' not found.\n", vendor, product);
		result = false;
		goto has_usb;
	}
	
	ret = libusb_claim_interface(dev_handle, USB_DEFAULT_INTF);
	if (ret) [[unlikely]] {
		logger<LOG_LEVEL_ERROR>("Error claiming USB device interface: {:s}\n", libusb_strerror(ret));
		result = false;
		goto has_usb;
	}
	
	logger<LOG_LEVEL_INFO>("Sending metadata...");
	ret = libusb_control_transfer(dev_handle, (uint8_t) LIBUSB_REQUEST_TYPE_VENDOR | LIBUSB_RECIPIENT_DEVICE,
		1u, 0u, 0u, (uint8_t*) meta_data.data(), meta_data.size(), USB_TIMEOUT);
	if (ret == (int) meta_data.size()) {
		int sent_sz;
		
		logger<LOG_LEVEL_INFO>("done.\nSending tone data...");
		ret = libusb_bulk_transfer(dev_handle, USB_BULK_ENDPOINT, chan_data.get(), chan_total_sz, &sent_sz,
			USB_TIMEOUT);
		if (ret) {
			logger<LOG_LEVEL_ERROR>("error: {:s}.\n", libusb_strerror(ret));
			result = false;
		}
		else if (sent_sz == (int) chan_total_sz) {
			logger<LOG_LEVEL_INFO>("done.\n");
		}
		else {
			logger<LOG_LEVEL_ERROR>("data size mismatch: {:d}->{:d}\n", chan_total_sz, sent_sz);
			result = false;
		}
	}
	else if (ret < 0) {
		logger<LOG_LEVEL_ERROR>("error: {:s}.\n", libusb_strerror(ret));
		result = false;
	}
	else {
		logger<LOG_LEVEL_ERROR>("data size mismatch: {:d}->{:d}\n", meta_data.size(), ret);
		result = false;
	}
	//**********************************************************************************
	
	ret = libusb_release_interface(dev_handle, USB_DEFAULT_INTF);
	if (ret) [[unlikely]] {
		logger<LOG_LEVEL_ERROR>("Error releasing USB device interface: {:s}\n", libusb_strerror(ret));
	}
has_usb:
	libusb_close(dev_handle);
	libusb_exit(nullptr);
	
	return (int) !result;
}
