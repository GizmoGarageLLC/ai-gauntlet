#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

// BLE HID peripheral ("AI Gauntlet"): keyboard + mouse, NimBLE + esp_hidd.
esp_err_t ble_hid_start(void);
bool ble_hid_connected(void);

// 8-byte boot keyboard report: [modifiers, reserved, k1..k6]
void ble_hid_send_keyboard(const uint8_t report[8]);
void ble_hid_send_mouse(uint8_t buttons, int8_t dx, int8_t dy, int8_t wheel);

// Type an ASCII string on the paired computer (used for "type Claude's reply into my PC").
void ble_hid_type_text(const char *text);
