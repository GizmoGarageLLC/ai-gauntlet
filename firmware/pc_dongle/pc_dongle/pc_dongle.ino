// AI Gauntlet - PC dongle (ESP32-S3 USB stick: M5Stack AtomS3U, LilyGO T-Dongle-S3,
// or any ESP32-S3 board with native USB).
//
// Plugs into any computer and enumerates as a standard USB keyboard + mouse (no drivers,
// works in BIOS too). Receives input from the gauntlet over ESP-NOW (encrypted after
// pairing) and replays it as USB HID.
//
// Arduino IDE settings (Tools menu):
//   Board: "ESP32S3 Dev Module" (or your stick's board), USB Mode: "USB-OTG (TinyUSB)",
//   USB CDC On Boot: "Disabled". Hold BOOT while plugging in to flash.
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include "USB.h"
#include "USBHIDKeyboard.h"
#include "USBHIDMouse.h"
#include "mbedtls/sha256.h"
#include "config.h"
#include "link_protocol.h"

USBHIDKeyboard Keyboard;
USBHIDMouse Mouse;

static const uint8_t BCAST[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
static uint8_t s_pmk[16], s_lmk[16];
static uint8_t s_gauntlet[6];
static volatile bool s_linked = false;
static volatile uint32_t s_last_rx_ms = 0;
static uint32_t s_ping_nonce = 0;
static uint8_t s_channel = 1;
static uint8_t s_buttons = 0;
static uint16_t s_seq = 0;

// incoming packets are queued and replayed from loop() (USB calls stay out of the Wi-Fi task)
struct RxItem {
  uint8_t mac[6];
  uint8_t len;
  uint8_t data[250];
};
static QueueHandle_t s_rx_q;

static void derive(const char *label, uint8_t out16[16]) {
  uint8_t h[32];
  mbedtls_sha256_context c;
  mbedtls_sha256_init(&c);
  mbedtls_sha256_starts(&c, 0);
  mbedtls_sha256_update(&c, (const uint8_t *)LINK_SECRET, strlen(LINK_SECRET));
  mbedtls_sha256_update(&c, (const uint8_t *)label, strlen(label));
  mbedtls_sha256_finish(&c, h);
  mbedtls_sha256_free(&c);
  memcpy(out16, h, 16);
}

static void make_tag(uint32_t nonce, const char *label, uint8_t out[8]) {
  uint8_t h[32];
  mbedtls_sha256_context c;
  mbedtls_sha256_init(&c);
  mbedtls_sha256_starts(&c, 0);
  mbedtls_sha256_update(&c, (const uint8_t *)LINK_SECRET, strlen(LINK_SECRET));
  mbedtls_sha256_update(&c, (const uint8_t *)&nonce, sizeof(nonce));
  mbedtls_sha256_update(&c, (const uint8_t *)label, strlen(label));
  mbedtls_sha256_finish(&c, h);
  mbedtls_sha256_free(&c);
  memcpy(out, h, 8);
}

static void led(uint8_t r, uint8_t g, uint8_t b) {
#if STATUS_RGB_PIN >= 0
  rgbLedWrite(STATUS_RGB_PIN, r, g, b);
#endif
}

static void on_recv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  if (len < (int)sizeof(link_hdr_t) || len > 250 || data[0] != LINK_MAGIC0 || data[1] != LINK_MAGIC1) {
    return;
  }
  RxItem it;
  memcpy(it.mac, info->src_addr, 6);
  it.len = (uint8_t)len;
  memcpy(it.data, data, len);
  xQueueSend(s_rx_q, &it, 0);
}

static void unlink() {
  if (s_linked) {
    esp_now_del_peer(s_gauntlet);
  }
  s_linked = false;
  Keyboard.releaseAll();
  Mouse.release(MOUSE_LEFT | MOUSE_RIGHT | MOUSE_MIDDLE);
  s_buttons = 0;
  led(20, 0, 0);
}

static void handle(const RxItem &it) {
  const link_hdr_t *h = (const link_hdr_t *)it.data;
  if (!s_linked) {
    if (h->type == LINK_PONG && it.len == sizeof(link_pair_t)) {
      const link_pair_t *p = (const link_pair_t *)it.data;
      uint8_t want[8];
      make_tag(p->nonce, "pong", want);
      if (p->nonce == s_ping_nonce && memcmp(want, p->tag, 8) == 0) {
        esp_now_peer_info_t peer = {};
        memcpy(peer.peer_addr, it.mac, 6);
        memcpy(peer.lmk, s_lmk, 16);
        peer.channel = 0;
        peer.ifidx = WIFI_IF_STA;
        peer.encrypt = true;
        if (esp_now_add_peer(&peer) == ESP_OK) {
          memcpy(s_gauntlet, it.mac, 6);
          s_linked = true;
          s_last_rx_ms = millis();
          led(0, 20, 0);
        }
      }
    }
    return;
  }
  if (memcmp(it.mac, s_gauntlet, 6) != 0) {
    return;   // only the paired gauntlet (and those frames are encrypted)
  }
  s_last_rx_ms = millis();
  switch (h->type) {
    case LINK_KEYBOARD:
      if (it.len >= sizeof(link_kbd_t)) {
        const link_kbd_t *k = (const link_kbd_t *)it.data;
        KeyReport r;
        r.modifiers = k->report[0];
        r.reserved = 0;
        memcpy(r.keys, &k->report[2], 6);
        Keyboard.sendReport(&r);
      }
      break;
    case LINK_MOUSE:
      if (it.len >= sizeof(link_mouse_t)) {
        const link_mouse_t *m = (const link_mouse_t *)it.data;
        const uint8_t btns[3] = {MOUSE_LEFT, MOUSE_RIGHT, MOUSE_MIDDLE};
        for (uint8_t b : btns) {
          bool now = m->buttons & b, before = s_buttons & b;
          if (now && !before) Mouse.press(b);
          if (!now && before) Mouse.release(b);
        }
        s_buttons = m->buttons;
        if (m->dx || m->dy || m->wheel) {
          Mouse.move(m->dx, m->dy, m->wheel);
        }
      }
      break;
    case LINK_TEXT:
      if (it.len >= sizeof(link_hdr_t) + 1) {
        const link_text_t *t = (const link_text_t *)it.data;
        uint8_t avail = it.len - sizeof(link_hdr_t) - 1;
        uint8_t n = t->len < avail ? t->len : avail;
        for (uint8_t i = 0; i < n; i++) {
          char ch = t->text[i];
          if ((ch >= 32 && ch < 127) || ch == '\n') {
            Keyboard.write(ch);   // US layout
            delay(4);
          }
        }
      }
      break;
    default:
      break;  // heartbeat
  }
}

static void send_ping() {
  link_pair_t p;
  p.h.magic[0] = LINK_MAGIC0;
  p.h.magic[1] = LINK_MAGIC1;
  p.h.version = LINK_VERSION;
  p.h.type = LINK_PING;
  p.h.seq = s_seq++;
  s_ping_nonce = esp_random();
  p.nonce = s_ping_nonce;
  make_tag(p.nonce, "ping", p.tag);
  esp_now_send(BCAST, (const uint8_t *)&p, sizeof(p));
}

void setup() {
  led(20, 0, 0);
  Keyboard.begin();
  Mouse.begin();
  USB.productName("AI Gauntlet Dongle");
  USB.manufacturerName("AI Gauntlet");
  USB.begin();

  derive("pmk", s_pmk);
  derive("lmk", s_lmk);
  s_rx_q = xQueueCreate(16, sizeof(RxItem));

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_ps(WIFI_PS_NONE);
  esp_now_init();
  esp_now_set_pmk(s_pmk);
  esp_now_register_recv_cb(on_recv);
  esp_now_peer_info_t b = {};
  memcpy(b.peer_addr, BCAST, 6);
  b.ifidx = WIFI_IF_STA;
  b.encrypt = false;
  esp_now_add_peer(&b);
}

void loop() {
  RxItem it;
  while (xQueueReceive(s_rx_q, &it, 0) == pdTRUE) {
    handle(it);
  }
  static uint32_t last_hop = 0;
  if (!s_linked) {
    // hop channels 1..13 looking for the gauntlet (it lives on its Wi-Fi router's channel)
    if (millis() - last_hop > 120) {
      s_channel = s_channel % 13 + 1;
      esp_wifi_set_channel(s_channel, WIFI_SECOND_CHAN_NONE);
      delay(2);
      send_ping();
      last_hop = millis();
    }
  } else if (millis() - s_last_rx_ms > 4000) {
    unlink();   // gauntlet out of range / changed channel: search again
  }
  delay(1);
}
