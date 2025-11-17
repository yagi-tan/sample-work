#include "device.h"
#include "main.h"
#include "own_usb.h"
#include "utilities.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

//! Vendor-specific USB device request.
typedef enum {
	//! No operation currently scheduled for device. Not supposed to be sent by host.
	VENDOR_IDLE,
	//! Receive tone data from host via bulk endpoint. Metadata is sent via default control endpoint in JSON
	//! format.
	VENDOR_RECV_TONES,
	//! Command via default control endpoint to start playing tones, if tone is set and not currently playing.
	VENDOR_PLAY_START,
	//! Command via default control endpoint to stop playing tones, if currently playing.
	VENDOR_PLAY_STOP
} vendor_request_t;

static const tusb_desc_endpoint_t user_eps[] = {
	{
		.bLength = sizeof(tusb_desc_endpoint_t),
		.bDescriptorType = TUSB_DESC_ENDPOINT,
		.bEndpointAddress = (TUSB_DIR_OUT << 7u) | 1u,
		.bmAttributes = {TUSB_XFER_BULK, 0u, 0u},
		.wMaxPacketSize = TUSB_EPSIZE_BULK_FS,
		.bInterval = 0u
	}
};

static vendor_request_t cur_req = VENDOR_IDLE;
static uint32_t data_csum = 0u;
static uint16_t data_adj_sz = 0u, data_offset = 0u, data_sz = 0u;
static uint8_t *data = NULL, *data_raw = 0u;

//! Helper function to init new xfer session.
static bool init_session(vendor_request_t req, uint16_t sz, bool alloc_data) {
	if (alloc_data) {
		if (__builtin_expect(sz > 0, true)) {
			data_adj_sz = simd_alloc_mem(sz, &data, &data_raw);
			if (__builtin_expect(!data_adj_sz, false)) {
				logger(LOG_LEVEL_ERROR, "Error allocating %u byte(s) for request '%u'.\n", sz, req);
				return false;
			}
			simd_pad_zero_mem(data, sz, data_adj_sz);
		}
		else {
			logger(LOG_LEVEL_ERROR, "Requesting data alloc with size 0.\n");
			return false;
		}
	}
	
	cur_req = req;
	data_offset = 0u;
	data_sz = sz;
	
	return true;
}

//! Helper function to reset xfer session.
static void reset_session() {
	cur_req = VENDOR_IDLE;
	free(data_raw);
	data = data_raw = NULL;
}

static void own_usb_recv(uint8_t num, const uint8_t *buf, uint16_t len) {
	bool done = false;
	
	logger(LOG_LEVEL_DEBUG, "Done USB recv %u byte(s) ep%u sz:%u offset:%u\n", len, num, data_sz,
		data_offset);
	
	if (len) {
		if (__builtin_expect(!!data, true)) {
			uint16_t len_use;
			
			if (__builtin_expect((data_offset + len) <= data_sz, true)) {
				len_use = len;
			}
			else {
				logger(LOG_LEVEL_WARN, "USB recv goes over specified size.\n");
				len_use = data_sz - data_offset;
			}
			
			memcpy(data + data_offset, buf, len_use);
			data_offset += len_use;
		}
		else {
			logger(LOG_LEVEL_ERROR, "USB recv with invalid data buffer.\n");
		}
	}
	
	switch (cur_req) {
	case VENDOR_RECV_TONES:
		if (data_offset < data_sz) {								//recv remaining data
			const tusb_desc_endpoint_t *ep = usb_get_ep(num, TUSB_DIR_OUT);
			
			if (__builtin_expect(!!ep, true)) {
				//check if last packet is short in case xfer has ended unexpectedly
				if (len < ep->wMaxPacketSize) {
					logger(LOG_LEVEL_WARN, "USB recv incomplete expect:%u got:%u.\n", data_sz, data_offset);
					done = true;
				}
				else {
					usb_recv(num, false);
				}
			}
			else {
				logger(LOG_LEVEL_ERROR, "USB recv with invalid EP0.\n");
			}
		}
		else if (num) {												//bulk xfer done
			const uint32_t data_csum_got = simd_add_bytes(data, data_adj_sz);
			
			if (data_csum == data_csum_got) {
				own_evt_t evt = {
					.type = EVT_GOT_TONE,
					.data.tone = {
						.tones = data,
						.tones_raw = data_raw
					}
				};
				
				if (__builtin_expect(report_evt(&evt), true)) {
					data = NULL;									//ownership change after report
					data_raw = NULL;
				}
				else {
					logger(LOG_LEVEL_ERROR, "Error reporting tone event.\n");
				}
			}
			else {
				logger(LOG_LEVEL_ERROR, "USB request '%u' done with checksum mismatch: %" PRIu32 " -> %" \
					PRIu32 ".\n", cur_req, data_csum, data_csum_got);
			}
			
			done = true;
		}
		else {														//send ACK to host
			usb_send(0u, true);
		}
		break;
	case VENDOR_IDLE:
	case VENDOR_PLAY_START:
	case VENDOR_PLAY_STOP:
		logger(LOG_LEVEL_ERROR, "USB recv completion while not in VENDOR_RECV_TONES.\n");
		break;
	}
	
	if (done) {
		reset_session();
	}
}

static void own_usb_send(uint8_t num) {
	own_evt_t evt;
	bool done = false;
	
	logger(LOG_LEVEL_DEBUG, "Done USB send for ep%u.\n", num);
	
	switch (cur_req) {
	case VENDOR_RECV_TONES:
		evt.type = EVT_GOT_METADATA;
		evt.data.metadata.json = (char*) data;
		evt.data.metadata.json_len = data_sz;
		if (__builtin_expect(report_evt(&evt), true)) {
			data = NULL;											//ownership change after report
		}
		else {
			logger(LOG_LEVEL_ERROR, "Error reporting metadata event.\n");
			done = true;
		}
		break;
	case VENDOR_PLAY_START:
		evt.type = EVT_PLAY_START;
		report_evt(&evt);
		done = true;												//done status stage
		break;
	case VENDOR_PLAY_STOP:
		evt.type = EVT_PLAY_STOP;
		report_evt(&evt);
		done = true;												//done status stage
		break;
	case VENDOR_IDLE:
		logger(LOG_LEVEL_ERROR, "USB send completion while idle.\n");
		break;
	}
	
	if (done) {
		reset_session();
	}
}

static bool own_usb_send_data(__unused uint8_t num, __unused uint8_t *buf, uint16_t *len) {
	if (cur_req == VENDOR_IDLE) {
		logger(LOG_LEVEL_ERROR, "USB send data callback while idle.\n");
		return false;
	}
	
	*len = 0u;														//only ACK is possible for sending
	
	return true;
}

bool own_usb_setup_vendor(const tusb_control_request_t *req) {
	bool result = true;
	
	if (cur_req != VENDOR_IDLE) {
		logger(LOG_LEVEL_WARN, "Got SETUP packet while handling request '%u'.\n", cur_req);
		reset_session();
	}
	
	if (req->bmRequestType_bit.direction == TUSB_DIR_OUT) {
		if (req->bRequest == VENDOR_RECV_TONES) {
			if (req->wLength > 0u) {
				result &= init_session(VENDOR_RECV_TONES, req->wLength, true);
				result &= usb_recv(0u, true);						//recv metadata via control endpoint
			}
			else {
				logger(LOG_LEVEL_ERROR, "CTRL VENDOR_RECV_TONES doesn't have incoming data.\n");
				result = false;
			}
		}
		else if ((req->bRequest == VENDOR_PLAY_START) || (req->bRequest == VENDOR_PLAY_STOP)) {
			result &= init_session(req->bRequest, 0u, false);
			result &= usb_send(0u, true);							//send ACK via control endpoint
		}
		else {
			logger(LOG_LEVEL_WARN, "CTRL VND OUT ignored bRequest:%0X wValue:%X wIndex:%X wLength:%u\n",
				req->bRequest, req->wValue, req->wIndex, req->wLength);
			result = false;
		}
	}
	else {
		logger(LOG_LEVEL_WARN, "CTRL VND IN ignored bRequest:%0X wValue:%X wIndex:%X wLength:%u\n",
			req->bRequest, req->wValue, req->wIndex, req->wLength);
		result = false;
	}
	
	if (!result) {
		reset_session();
	}
	
	return result;
}

//! USB subsystem initializer.
//! @return True if no error has occurred.
bool own_usb_init() {
	return usb_init(user_eps, sizeof(user_eps) / sizeof(*user_eps), own_usb_recv, own_usb_send,
		own_usb_send_data, own_usb_setup_vendor);
}

//! \b USBCTRL_IRQ handler for any USB-related events.
void own_usb_usbctrl_irq_handler() {
	usb_irq_handler();
}

//! Starts bulk xfer for tone data. Called after processing metadata.
//! @param[in] sz Expected data size, in bytes.
//! @param[in] csum Expected data checksum.
//! @return True if still within expected xfer request.
bool get_tone_data(uint16_t sz, uint32_t csum) {
	bool result = true;
	
	if (cur_req == VENDOR_RECV_TONES) {
		if (__builtin_expect(init_session(VENDOR_RECV_TONES, sz, true), true)) {
			data_csum = csum;
			usb_recv(1u, true);										//start recv via bulk endpoint
		}
		else {
			reset_session();
			result = false;
		}
	}
	else {
		logger(LOG_LEVEL_ERROR, "Starting xfer for tone data while in another request '%u'.\n", cur_req);
		result = false;
	}
	
	return result;
}
