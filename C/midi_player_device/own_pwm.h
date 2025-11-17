#ifndef OWN_PWM_H
#define OWN_PWM_H

#include "utilities.h"

#include <hardware/address_mapped.h>

#include <stdint.h>

struct pwm_config;													//forward declaration

void own_pwm_dma_irq0_handler(io_rw_32* restrict ints);

void own_pwm_global_cleanup();
void own_pwm_global_setup(uint8_t base);

void own_pwm_evt_metadata(const char *metadata, uint16_t metadata_len);
void own_pwm_evt_start();
void own_pwm_evt_stop();
void own_pwm_evt_tone(const uint8_t *tones, const uint8_t *tones_raw);

void own_pwm_play_default();
void own_pwm_report_status();

#endif
