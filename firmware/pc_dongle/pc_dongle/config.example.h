// Copy to config.h. LINK_SECRET must match firmware/gauntlet_main/main/secrets.h
#pragma once
#define LINK_SECRET "change-me-to-a-long-random-phrase"

// Optional status LED (leave -1 to disable). AtomS3U: WS2812 on GPIO35 (uses rgbLedWrite).
#define STATUS_RGB_PIN -1
