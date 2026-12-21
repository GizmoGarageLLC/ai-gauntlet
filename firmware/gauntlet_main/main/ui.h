#pragma once
#include <stdbool.h>
#include "app.h"

void ui_init(void);
void ui_set_state(app_state_t st, const char *status);
void ui_set_text(const char *text);          // main transcript / reply area
void ui_set_input(const char *typed);        // keyboard line being typed (NULL hides it)
void ui_set_indicators(bool wifi, bool ble_connected, bool dongle, bool keyboard);
void ui_set_pc_mode(bool on);              // trackpad + type-reply + AIR buttons
void ui_set_air(bool on);                  // highlight the AIR (air mouse) button
void ui_scroll(int delta);
