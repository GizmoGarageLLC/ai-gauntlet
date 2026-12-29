// Gauntley firmware - shared declarations.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

// ---------- settings (NVS; typed in over USB with tools/gauntley_setup.py, never compiled in)
typedef struct {
    char wifi_ssid[33], wifi_pass[65];
    char el_key[96], el_voice[40], el_model[40];
    char ask_url[160];
    char tz[48];
    char wake[240];                     // phrases to listen for, separated by commas; empty = off
    char os[8];                         // computer he types on: windows, mac or linux
    int volume, rotation;               // 0-100, 0/90/180/270
    int spin, up0, turn;                // picture follows the hand; sensor angle of "up" and direction (motion.c)
} settings_t;
extern settings_t g_set;
void settings_load(void);
bool settings_put(const char *key, const char *value);   // false = unknown key / bad value
void settings_print(void);                               // secrets are masked

// ---------- face / screen
#define SCR 480
typedef enum { FACE_IDLE, FACE_LISTEN, FACE_THINK, FACE_SPEAK, FACE_ERROR } face_state_t;
typedef enum { VIEW_EYE, VIEW_SCRIPT, VIEW_CAMERA } view_t;
esp_err_t face_start(void);
void face_set(face_state_t s);
face_state_t face_get(void);
void face_level(int level);             // 0-100 loudness while speaking / listening
void face_view(view_t v);
view_t face_get_view(void);
void face_color(uint8_t r, uint8_t g, uint8_t b);
void face_look(float x, float y, int ms);   // -1..1
void face_blink(void);
void face_mood(const char *mood);       // "normal" "happy" "angry" "sleepy" "surprised"
void face_script_push(const uint16_t *fb);  // copy the script's canvas to what is shown
void face_notice(const char *big, const char *small, int ms);   // text over everything, e.g. a pairing code
esp_err_t face_brightness(int pct);
int face_fps(void);
void face_rotate(int degrees);
int face_rotation(void);

// ---------- sound (16 kHz mono in and out)
#define RATE 16000
esp_err_t sound_start(void);
int  sound_listen(int16_t *pcm, int n);                // one block from the microphone; its loudness or -1
int  sound_level(void);                                // loudness of the newest 20 ms while recording
int  sound_record(int16_t *pcm, int max_samples, bool (*keep_going)(void), bool fresh);   // fresh: keep the first 100 ms
void sound_play(const uint8_t *pcm16, size_t bytes);   // any chunk size, also odd
void sound_play_end(void);
void sound_tone(int hz, int ms);
void sound_volume(int pct);

// ---------- network
typedef struct { uint8_t *p; size_t len, cap; } buf_t;
bool buf_add(buf_t *b, const void *d, size_t n);       // PSRAM; always NUL-terminated
void buf_free(buf_t *b);
void net_start(void);
bool net_up(void);
const char *net_ip(void);
typedef struct { const char *k, *v; } hdr_t;
typedef void (*chunk_cb)(const uint8_t *d, size_t n);
int net_post(const char *url, const hdr_t *h, int nh, const void *body, size_t len,
             buf_t *out, chunk_cb cb, int timeout_ms);  // HTTP status or -1; gives up when brain_cancelled()
void net_abort(void);                                  // ends the net_post() in progress

// ---------- identity (signs a short-lived token for each request to n8n)
esp_err_t jwt_start(bool new_key);
bool jwt_bearer(char *out, size_t cap);
void jwt_print_public(void);

// ---------- cloud
char *cloud_hear(const int16_t *pcm, int samples);      // ElevenLabs speech-to-text (malloc'd)
bool cloud_say(const char *text);                       // ElevenLabs text-to-speech
char *cloud_ask(const char *heard, const char *note, const uint8_t *img, size_t img_len, bool screen); // n8n; screen: not the camera
const char *cloud_error(void);

// ---------- Lua scripts (Gauntley's hands)
esp_err_t script_start(bool safe_mode);
void script_run(const char *lua, bool save);            // replaces the running script
void script_once(const char *lua);                      // runs it beside the running script, which keeps going
void script_stop(bool forget);
const char *script_status(void);                        // "none" / "running" / "error: ..."
bool script_wants_button(void);
void script_event_button(const char *name, bool down);
void script_event_touch(int x, int y, bool down);

// ---------- camera (left slot, H2)
esp_err_t cam_open(void);
void cam_close(void);
bool cam_is_open(void);
esp_err_t cam_frame(uint16_t *rgb565);                  // 480x480 native-endian
esp_err_t cam_jpeg(uint8_t **jpg, size_t *len);         // free with heap_caps_free
const char *slots_describe(void);
void slots_scan(bool on);                               // module detection (uses GPIO14 and 39)

// ---------- keyboard and mouse for a computer (USB-C and Bluetooth)
enum { HID_KEYS = 1, HID_MOUSE, HID_MEDIA };
typedef enum { LINK_AUTO, LINK_USB, LINK_BT } hid_link_t;   // auto: Bluetooth when connected, else USB
typedef struct { char name[32], addr[18]; int rssi; } bt_seen_t;
void hid_start(void);
void hid_use(hid_link_t l);
bool hid_usb_ready(void);
bool hid_bt_ready(void);
bool hid_caps_lock(void);
void pc_close(void);
bool hid_send(uint8_t report, const void *data, size_t n);
void hid_release_all(void);
esp_err_t hid_bt_start(void);
esp_err_t hid_bt_pair(void);
esp_err_t hid_bt_forget(void);
int hid_bt_scan(bt_seen_t *out, int max, bool begin);
const char *hid_describe(void);
const uint8_t *hid_usb_full(void);
const uint8_t *hid_usb_high(void);

// ---------- motion sensor
esp_err_t motion_start(void);
bool motion_read(float accel_g[3], float turn_dps[3]);  // either may be NULL
void motion_tilt(float *x, float *y);                   // which way is down in the picture
void motion_ignore(int ms);
bool motion_learning(void);
void motion_cancel(void);
void motion_describe(char *out, size_t cap);
void motion_status(void);

// ---------- wake word (runs on the device)
#define WAKE_KEEP (RATE * 3 / 2)
void wake_map_model(void);
esp_err_t wake_start(void);
void wake_reload(void);
int wake_noise(void);
int wake_take_recent(int16_t *out, int max);
const char *wake_describe(void);

// ---------- brain
void brain_wake(void);                                  // the wake word was heard
void brain_cancel(void);                                // drop queued work and the answer being waited for
void brain_say(const char *text);                       // queue speech
void brain_ask(const char *text, bool with_photo);      // queue a question
void brain_ask_screen(const char *text, uint8_t *img, size_t n);   // takes over img
bool brain_busy(void);
bool brain_cancelled(void);
void console_start(void);
void console_ready(void);
void console_map_crash(void);
