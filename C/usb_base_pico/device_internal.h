#ifndef USB_BASE_PICO_DEVICE_INTERNAL_H
#define USB_BASE_PICO_DEVICE_INTERNAL_H

#include <tusb.h>

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

//library-internal-only callable functions
void usb_call_cb_recv(uint8_t num, const uint8_t *buf, uint16_t len, bool is_sys);
void usb_call_cb_send(uint8_t num, bool is_sys);
bool usb_call_cb_send_data(uint8_t num, uint8_t *buf, uint16_t *len, bool is_sys);
bool usb_ctrl_handler(const tusb_control_request_t *req);

#ifdef __cplusplus
}
#endif

#endif
