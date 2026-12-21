// Gauntlet <-> PC dongle radio protocol (ESP-NOW). Keep this file IDENTICAL in
// firmware/gauntlet_main/main/ and firmware/pc_dongle/pc_dongle/.
#pragma once
#include <stdint.h>

#define LINK_MAGIC0 'G'
#define LINK_MAGIC1 'L'
#define LINK_VERSION 1

enum {
    LINK_PING = 1,      // dongle -> broadcast : nonce + tag("ping")   (unencrypted, pairing)
    LINK_PONG = 2,      // gauntlet -> broadcast: nonce + tag("pong")  (unencrypted, pairing)
    LINK_HEARTBEAT = 3, // gauntlet -> dongle, every second (encrypted)
    LINK_KEYBOARD = 4,  // 8-byte boot keyboard report             (encrypted)
    LINK_MOUSE = 5,     // buttons, dx, dy, wheel                   (encrypted)
    LINK_TEXT = 6,      // UTF-8/ASCII text for the dongle to type  (encrypted)
};

#define LINK_TEXT_MAX 200

typedef struct __attribute__((packed)) {
    uint8_t magic[2];
    uint8_t version;
    uint8_t type;
    uint16_t seq;
} link_hdr_t;

typedef struct __attribute__((packed)) {
    link_hdr_t h;
    uint32_t nonce;
    uint8_t tag[8];     // first 8 bytes of SHA-256(secret | nonce | "ping"/"pong")
} link_pair_t;

typedef struct __attribute__((packed)) {
    link_hdr_t h;
    uint8_t report[8];
} link_kbd_t;

typedef struct __attribute__((packed)) {
    link_hdr_t h;
    uint8_t buttons;
    int8_t dx, dy, wheel;
} link_mouse_t;

typedef struct __attribute__((packed)) {
    link_hdr_t h;
    uint8_t len;
    char text[LINK_TEXT_MAX];
} link_text_t;
