// PC link over ESP-NOW to the USB dongle (+ BLE HID fan-out).
//
// Pairing: the dongle hops Wi-Fi channels broadcasting PING{nonce, tag}. The gauntlet
// answers PONG{nonce, tag} on its own channel when the tag proves the dongle knows
// LINK_SECRET. Both then add each other as ENCRYPTED ESP-NOW peers (keys derived from
// LINK_SECRET) and all HID traffic is encrypted + acknowledged at the MAC layer.
#include <string.h>
#include "ble_hid.h"
#include "esp_log.h"
#include "esp_now.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "link_protocol.h"
#include "mbedtls/sha256.h"
#include "pc_link.h"
#include "secrets.h"

static const char *TAG = "pc_link";
static const uint8_t BCAST[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

static uint8_t s_dongle[6];
static volatile bool s_has_dongle;
static uint16_t s_seq;
static uint8_t s_pmk[16], s_lmk[16];
static QueueHandle_t s_rx_q;

typedef struct {
    uint8_t mac[6];
    link_pair_t pkt;
} rx_item_t;

static void derive(const char *label, uint8_t out16[16])
{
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

static void make_tag(uint32_t nonce, const char *label, uint8_t out[8])
{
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

static void hdr(link_hdr_t *h, uint8_t type)
{
    h->magic[0] = LINK_MAGIC0;
    h->magic[1] = LINK_MAGIC1;
    h->version = LINK_VERSION;
    h->type = type;
    h->seq = s_seq++;
}

// Runs in the Wi-Fi task: copy and hand off
static void on_recv(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    if (len != sizeof(link_pair_t) || data[0] != LINK_MAGIC0 || data[1] != LINK_MAGIC1) {
        return;
    }
    rx_item_t it;
    memcpy(it.mac, info->src_addr, 6);
    memcpy(&it.pkt, data, sizeof(link_pair_t));
    xQueueSend(s_rx_q, &it, 0);
}

static void pair_with(const uint8_t mac[6])
{
    if (s_has_dongle && memcmp(mac, s_dongle, 6) == 0) {
        return;
    }
    if (s_has_dongle) {
        esp_now_del_peer(s_dongle);
    }
    esp_now_peer_info_t p = {0};
    memcpy(p.peer_addr, mac, 6);
    memcpy(p.lmk, s_lmk, 16);
    p.channel = 0;                  // current channel
    p.ifidx = WIFI_IF_STA;
    p.encrypt = true;
    if (esp_now_add_peer(&p) == ESP_OK) {
        memcpy(s_dongle, mac, 6);
        s_has_dongle = true;
        ESP_LOGI(TAG, "dongle paired " MACSTR, MAC2STR(mac));
    }
}

static void link_task(void *arg)
{
    rx_item_t it;
    int64_t last_hb = 0;
    while (true) {
        if (xQueueReceive(s_rx_q, &it, pdMS_TO_TICKS(200))) {
            if (it.pkt.h.type == LINK_PING) {
                uint8_t want[8];
                make_tag(it.pkt.nonce, "ping", want);
                if (memcmp(want, it.pkt.tag, 8) == 0) {
                    link_pair_t pong;
                    hdr(&pong.h, LINK_PONG);
                    pong.nonce = it.pkt.nonce;
                    make_tag(pong.nonce, "pong", pong.tag);
                    esp_now_send(BCAST, (const uint8_t *)&pong, sizeof(pong));
                    pair_with(it.mac);
                }
            }
        }
        int64_t now = esp_timer_get_time();
        if (s_has_dongle && now - last_hb > 1000000) {
            link_hdr_t hb;
            hdr(&hb, LINK_HEARTBEAT);
            esp_now_send(s_dongle, (const uint8_t *)&hb, sizeof(hb));
            last_hb = now;
        }
    }
}

esp_err_t pc_link_start(void)
{
    derive("pmk", s_pmk);
    derive("lmk", s_lmk);
    s_rx_q = xQueueCreate(8, sizeof(rx_item_t));
    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_set_pmk(s_pmk));
    ESP_ERROR_CHECK(esp_now_register_recv_cb(on_recv));
    esp_now_peer_info_t b = {0};
    memcpy(b.peer_addr, BCAST, 6);
    b.ifidx = WIFI_IF_STA;
    b.encrypt = false;
    esp_now_add_peer(&b);
    xTaskCreatePinnedToCore(link_task, "pc_link", 4096, NULL, 5, NULL, 0);
    return ESP_OK;
}

bool pc_link_dongle_linked(void)
{
    return s_has_dongle;
}

bool pc_link_connected(void)
{
    return s_has_dongle || ble_hid_connected();
}

void pc_link_keyboard(const uint8_t report[8])
{
    if (s_has_dongle) {
        link_kbd_t k;
        hdr(&k.h, LINK_KEYBOARD);
        memcpy(k.report, report, 8);
        esp_now_send(s_dongle, (const uint8_t *)&k, sizeof(k));
    }
    ble_hid_send_keyboard(report);
}

void pc_link_mouse(uint8_t buttons, int8_t dx, int8_t dy, int8_t wheel)
{
    if (s_has_dongle) {
        link_mouse_t m;
        hdr(&m.h, LINK_MOUSE);
        m.buttons = buttons;
        m.dx = dx;
        m.dy = dy;
        m.wheel = wheel;
        esp_now_send(s_dongle, (const uint8_t *)&m, sizeof(m));
    }
    ble_hid_send_mouse(buttons, dx, dy, wheel);
}

void pc_link_click(uint8_t button)
{
    pc_link_mouse(button, 0, 0, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    pc_link_mouse(0, 0, 0, 0);
}

void pc_link_type(const char *text)
{
    if (!text) {
        return;
    }
    if (s_has_dongle) {
        // the dongle types locally; send in chunks
        size_t n = strlen(text);
        for (size_t off = 0; off < n; off += LINK_TEXT_MAX) {
            link_text_t t;
            hdr(&t.h, LINK_TEXT);
            t.len = (uint8_t)((n - off) > LINK_TEXT_MAX ? LINK_TEXT_MAX : (n - off));
            memcpy(t.text, text + off, t.len);
            esp_now_send(s_dongle, (const uint8_t *)&t, sizeof(link_hdr_t) + 1 + t.len);
            vTaskDelay(pdMS_TO_TICKS(30));
        }
    }
    ble_hid_type_text(text);
}
