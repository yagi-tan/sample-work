#ifndef USB_BASE_PICO_DEVICE_LOW_H
#define USB_BASE_PICO_DEVICE_LOW_H

#include <tusb.h>

#include <stdbool.h>
#include <stdint.h>

bool usb_low_init(const tusb_desc_endpoint_t* user_eps, uint8_t count);
bool usb_low_set_dev_addr(int8_t addr);
void usb_low_set_state_configured(bool state);
bool usb_low_recv(uint8_t num, bool is_sys, bool is_init);
bool usb_low_send(uint8_t num, bool is_sys, bool is_init);

void usb_low_irq_handler();

#endif
