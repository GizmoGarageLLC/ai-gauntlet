#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum { EYE_IDLE, EYE_LISTEN, EYE_THINK, EYE_SPEAK, EYE_ERROR } eye_mode_t;

typedef struct {
    float lx, ly;            // where he looks, -1..1
    float top, bot;          // how far each lid is open, 0 shut .. 1 fully open
    float slant;             // tilts the top lid, for angry
    float t, level, glow;    // seconds, loudness 0..1, brightness
    float zoom;              // eye size, 1 = normal
    uint32_t rgb;
    eye_mode_t mode;
} eye_t;

void eye_make_metal(uint16_t *metal);                              // once, 480x480 RGB565
// Draws straight into the panel's byte-swapped buffer. Only the socket changes, unless all is set.
void eye_draw(uint16_t *wire, const uint16_t *metal, const eye_t *e, bool all);
