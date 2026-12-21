// Wi-Fi station + small HTTPS helpers (esp_http_client + certificate bundle).
#include <string.h>
#include "net.h"
#include "secrets.h"
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/event_groups.h"

static const char *TAG = "net";
static EventGroupHandle_t s_wifi_events;
#define WIFI_UP_BIT BIT0

// ---------------- PSRAM buffer ----------------
bool psbuf_reserve(psbuf_t *b, size_t extra)
{
    if (b->len + extra <= b->cap) {
        return true;
    }
    size_t ncap = b->cap ? b->cap : 4096;
    while (ncap < b->len + extra) {
        ncap *= 2;
    }
    uint8_t *n = heap_caps_realloc(b->data, ncap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!n) {
        return false;
    }
    b->data = n;
    b->cap = ncap;
    return true;
}

bool psbuf_append(psbuf_t *b, const void *src, size_t n)
{
    if (!psbuf_reserve(b, n + 1)) {
        return false;
    }
    memcpy(b->data + b->len, src, n);
    b->len += n;
    b->data[b->len] = 0;  // always NUL-terminated for convenience
    return true;
}

void psbuf_free(psbuf_t *b)
{
    heap_caps_free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
}

// ---------------- Wi-Fi ----------------
static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_wifi_events, WIFI_UP_BIT);
        ESP_LOGW(TAG, "Wi-Fi disconnected, retrying");
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
        ESP_LOGI(TAG, "got IP " IPSTR, IP2STR(&e->ip_info.ip));
        xEventGroupSetBits(s_wifi_events, WIFI_UP_BIT);
    }
}

esp_err_t net_wifi_start(void)
{
    s_wifi_events = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, NULL));
    wifi_config_t wc = {0};
    strlcpy((char *)wc.sta.ssid, WIFI_SSID, sizeof(wc.sta.ssid));
    strlcpy((char *)wc.sta.password, WIFI_PASSWORD, sizeof(wc.sta.password));
    wc.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());
    // Modem sleep is required when Wi-Fi and BLE run together (coexistence)
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
    return ESP_OK;
}

bool net_wifi_wait(int timeout_ms)
{
    EventBits_t b = xEventGroupWaitBits(s_wifi_events, WIFI_UP_BIT, pdFALSE, pdTRUE, pdMS_TO_TICKS(timeout_ms));
    return b & WIFI_UP_BIT;
}

bool net_wifi_connected(void)
{
    return s_wifi_events && (xEventGroupGetBits(s_wifi_events) & WIFI_UP_BIT);
}

// ---------------- HTTPS ----------------
static esp_http_client_handle_t open_post(const char *url, const http_header_t *headers, int n_headers,
                                          size_t body_len, int timeout_ms)
{
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = timeout_ms,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 4096,
        .buffer_size_tx = 2048,
        .keep_alive_enable = false,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        return NULL;
    }
    for (int i = 0; i < n_headers; i++) {
        esp_http_client_set_header(c, headers[i].name, headers[i].value);
    }
    if (esp_http_client_open(c, (int)body_len) != ESP_OK) {
        ESP_LOGE(TAG, "open failed: %s", url);
        esp_http_client_cleanup(c);
        return NULL;
    }
    return c;
}

static bool write_all(esp_http_client_handle_t c, const uint8_t *p, size_t n)
{
    while (n > 0) {
        int w = esp_http_client_write(c, (const char *)p, n > 8192 ? 8192 : (int)n);
        if (w <= 0) {
            return false;
        }
        p += w;
        n -= (size_t)w;
    }
    return true;
}

static int post_impl(const char *url, const http_header_t *headers, int n_headers,
                     const void *body, size_t body_len, net_chunk_cb_t on_data,
                     void *ctx, int timeout_ms, bool deliver_errors)
{
    esp_http_client_handle_t c = open_post(url, headers, n_headers, body_len, timeout_ms);
    if (!c) {
        return -1;
    }
    int status = -1;
    if (!write_all(c, body, body_len)) {
        ESP_LOGE(TAG, "write failed");
        goto done;
    }
    esp_http_client_fetch_headers(c);
    status = esp_http_client_get_status_code(c);
    if (status >= 300 && !deliver_errors) {
        char err[300] = {0};
        esp_http_client_read(c, err, sizeof(err) - 1);
        ESP_LOGE(TAG, "HTTP %d from %s: %s", status, url, err);
        goto done;
    }
    uint8_t *chunk = heap_caps_malloc(4096, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!chunk) {
        status = -1;
        goto done;
    }
    while (1) {
        int r = esp_http_client_read(c, (char *)chunk, 4096);
        if (r < 0) {
            ESP_LOGE(TAG, "read error");
            break;
        }
        if (r == 0) {
            break;  // end of body (esp_http_client_read de-chunks for us)
        }
        if (!on_data(chunk, (size_t)r, ctx)) {
            break;
        }
    }
    heap_caps_free(chunk);
done:
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return status;
}

int net_https_post_stream(const char *url, const http_header_t *headers, int n_headers,
                          const void *body, size_t body_len, net_chunk_cb_t on_data,
                          void *ctx, int timeout_ms)
{
    return post_impl(url, headers, n_headers, body, body_len, on_data, ctx, timeout_ms, false);
}

static bool collect_cb(const uint8_t *data, size_t len, void *ctx)
{
    return psbuf_append((psbuf_t *)ctx, data, len);
}

int net_https_post(const char *url, const http_header_t *headers, int n_headers,
                   const void *body, size_t body_len, psbuf_t *out, int timeout_ms)
{
    out->len = 0;
    return post_impl(url, headers, n_headers, body, body_len, collect_cb, out, timeout_ms, true);
}
