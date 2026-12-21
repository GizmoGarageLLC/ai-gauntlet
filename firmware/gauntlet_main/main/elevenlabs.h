#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Speech-to-text (ElevenLabs Scribe). Returns a malloc'd string (caller frees) or NULL.
char *eleven_transcribe(const int16_t *pcm, size_t samples);

// Text-to-speech streamed as raw 16 kHz PCM straight to the speaker.
bool eleven_speak(const char *text);
