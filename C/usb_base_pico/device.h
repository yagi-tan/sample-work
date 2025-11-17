#ifndef USB_BASE_PICO_DEVICE_H
#define USB_BASE_PICO_DEVICE_H

#include <tusb.h>

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

static_assert(USB_DPRAM_MAX >= 0x180, "Invalid 'USB_DPRAM_MAX' value.");
#ifndef USB_ENDPOINT_COUNT
#error 'USB_ENDPOINT_COUNT' not set.
#endif
//limited due to GET_DESCRIPTOR data to fit single packet
static_assert((USB_ENDPOINT_COUNT >= 2) && (USB_ENDPOINT_COUNT <= 8), "Invalid 'USB_ENDPOINT_COUNT' value.");

//! Callback when OUT-specific memory xfer operation is completed (there's incoming data). This function is
//! called even for ACK (zero-length packet).
typedef void (*usb_recv_cb)(uint8_t num, const uint8_t *buf, uint16_t len);

//! Callback when IN-specific memory xfer operation is completed (last outgoing data safely xfer'd). This
//! function is called even for ACK (zero-length packet).
typedef void (*usb_send_cb)(uint8_t num);

//! Callback for filling data for IN-specific memory xfer operation.
typedef bool (*usb_send_data_cb)(uint8_t num, uint8_t *buf, uint16_t *len);

//! Callback for processing vendor (user-defined) portion of SETUP packet.
typedef bool (*usb_setup_vendor_cb)(const tusb_control_request_t *req);

const tusb_desc_endpoint_t* usb_get_ep(uint8_t num, tusb_dir_t dir);
bool usb_init(const tusb_desc_endpoint_t *user_eps, uint8_t count, usb_recv_cb cb_recv, usb_send_cb cb_send,
	usb_send_data_cb cb_send_data, usb_setup_vendor_cb cb_vendor);
void usb_irq_handler();
bool usb_recv(uint8_t num, bool is_init);
bool usb_send(uint8_t num, bool is_init);

#ifdef __cplusplus
}
#endif

#endif
