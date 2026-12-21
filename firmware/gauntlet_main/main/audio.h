#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define AUDIO_RATE        16000
#define AUDIO_MAX_SECONDS 20

esp_err_t audio_init(void);

// Recording runs in its own task between audio_record_start() and audio_record_stop().
void audio_record_start(void);
// Stops recording; returns mono 16-bit PCM (PSRAM, owned by audio module) and sample count.
const int16_t *audio_record_stop(size_t *samples);

// Build a complete WAV file (header + PCM) into a new PSRAM buffer. Caller frees with heap_caps_free.
uint8_t *audio_make_wav(const int16_t *pcm, size_t samples, size_t *out_len);

// Play mono 16-bit 16 kHz PCM (any byte count; odd trailing byte is carried over).
void audio_play_begin(void);
void audio_play_pcm_bytes(const uint8_t *data, size_t len);
void audio_play_end(void);

void audio_beep(int freq_hz, int ms);
