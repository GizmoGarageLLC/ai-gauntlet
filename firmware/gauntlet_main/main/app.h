// Shared types for the AI Gauntlet firmware.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

// Optional: USB host input (plug a USB keyboard/mouse receiver into the gauntlet's
// USB-C port through an OTG adapter). Off by default - the gauntlet's own touchscreen,
// voice and button drive the PC through the PC dongle instead.
#ifndef GAUNTLET_ENABLE_USB_HOST
#define GAUNTLET_ENABLE_USB_HOST 0
#endif

typedef enum {
    EV_TALK_DOWN,       // touch "TALK" pressed  -> start recording
    EV_TALK_UP,         // touch "TALK" released -> transcribe + ask Claude
    EV_CAM_TOGGLE,      // attach a camera photo to the next question
    EV_NEW_CHAT,        // clear conversation history
    EV_KEY_CHAR,        // printable char typed on the Logitech keyboard (arg = char)
    EV_KEY_BACKSPACE,
    EV_KEY_ENTER,       // send typed text to Claude
    EV_KEY_FN,          // function key (arg = 1..12)
    EV_SCROLL,          // mouse wheel / movement in local mode (arg = delta)
    EV_PC_MODE,         // toggle PC mode (touchscreen = trackpad, voice = dictation)
    EV_TYPE_REPLY,      // type Claude's last reply into the PC
    EV_AIR_TOGGLE,      // PC mode: air mouse on/off (arg 1 = recalibrate)
} app_event_type_t;

typedef struct {
    app_event_type_t type;
    int arg;
} app_event_t;

typedef enum {
    ST_IDLE,
    ST_LISTENING,
    ST_TRANSCRIBING,
    ST_THINKING,
    ST_SPEAKING,
    ST_ERROR,
} app_state_t;

extern QueueHandle_t g_app_events;

// true while PC mode is on: touchscreen = trackpad, voice = dictation, input goes to the PC
extern volatile bool g_bridge_mode;

static inline void app_post(app_event_type_t t, int arg)
{
    app_event_t e = {.type = t, .arg = arg};
    if (g_app_events) {
        xQueueSend(g_app_events, &e, 0);
    }
}

// Simple growable byte buffer that lives in PSRAM
typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
} psbuf_t;

bool psbuf_reserve(psbuf_t *b, size_t extra);
bool psbuf_append(psbuf_t *b, const void *src, size_t n);
void psbuf_free(psbuf_t *b);
