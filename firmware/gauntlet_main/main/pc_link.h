// "PC link": everything the gauntlet sends to another computer as keyboard/mouse.
// Fans out to the ESP32-S3 USB PC dongle (ESP-NOW, encrypted) and to a Bluetooth-paired
// computer (BLE HID) - whichever is connected.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

esp_err_t pc_link_start(void);          // call after Wi-Fi has started
bool pc_link_dongle_linked(void);
bool pc_link_connected(void);           // dongle or BLE

void pc_link_keyboard(const uint8_t report[8]);
void pc_link_mouse(uint8_t buttons, int8_t dx, int8_t dy, int8_t wheel);
void pc_link_click(uint8_t button);     // press + release (1 = left, 2 = right, 4 = middle)
void pc_link_type(const char *text);    // type text on the computer
