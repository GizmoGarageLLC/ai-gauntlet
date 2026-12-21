#pragma once
#include <stdbool.h>
#include "esp_err.h"

// USB host on the ESP32-S3 native port: Logitech Unifying/Bolt receiver (or any USB
// boot-protocol keyboard/mouse). Keys become app events; in PC-bridge mode the raw
// reports are forwarded to the paired computer over BLE HID.
esp_err_t usb_input_start(void);
bool usb_input_keyboard_present(void);
