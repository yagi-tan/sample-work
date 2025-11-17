#ifndef OWN_USB_H
#define OWN_USB_H

#include <stdbool.h>
#include <stdint.h>

bool own_usb_init();
void own_usb_usbctrl_irq_handler();

bool get_tone_data(uint16_t sz, uint32_t csum);

#endif
