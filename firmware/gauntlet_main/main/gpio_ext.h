// Expansion-header GPIO for the AI Gauntlet.
//
// Waveshare ESP32-S3-Touch-AMOLED-1.75, 8-pin 2.54 mm header (H2):
//   pin 1  VBUS (5 V)        pin 5  GPIO43  UART0 TX  (debug console)
//   pin 2  GND               pin 6  GPIO17  status LED (optional, via 330 ohm)
//   pin 3  3V3               pin 7  GPIO18  spare (AUX input/output)
//   pin 4  GPIO44 UART0 RX   pin 8  GPIO16  push-to-talk button (to GND)
// All GPIOs are 3.3 V only - never connect 5 V to them.
#pragma once
#include <stdbool.h>
#include "esp_err.h"

#define GPIO_PTT_BUTTON   16   // momentary button to GND, internal pull-up
#define GPIO_STATUS_LED   17   // LED + 330 ohm to GND (active high)
#define GPIO_AUX          18   // spare: input with pull-up by default

esp_err_t gpio_ext_start(void);

// LED patterns
typedef enum { LED_OFF, LED_ON, LED_BLINK_SLOW, LED_BLINK_FAST } led_mode_t;
void gpio_ext_led(led_mode_t mode);

// Spare pin helpers
void gpio_ext_aux_output(bool level);   // switches GPIO18 to output and drives it
bool gpio_ext_aux_read(void);           // switches GPIO18 to input (pull-up) and reads it
