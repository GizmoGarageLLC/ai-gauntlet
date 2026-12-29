#include <string.h>
#include <time.h>
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "freertos/semphr.h"
#include "lwip/sockets.h"
#include "g.h"

static const char *TAG = "net";
static volatile bool s_up;
static char s_ip[16] = "-";

bool buf_add(buf_t *b, const void *d, size_t n)
{
    if (b->len + n + 1 > b->cap) {
        size_t cap = (b->len + n + 1) * 3 / 2 + 1024;
        uint8_t *p = heap_caps_realloc(b->p, cap, MALLOC_CAP_SPIRAM);
        if (!p) return false;
        b->p = p;
        b->cap = cap;
    }
    memcpy(b->p + b->len, d, n);
    b->len += n;
    b->p[b->len] = 0;
    return true;
}
void buf_free(buf_t *b) { heap_caps_free(b->p); memset(b, 0, sizeof(*b)); }

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *e = data;
        s_up = false;
        ESP_LOGW(TAG, "Wi-Fi down (reason %d), retrying", e->reason);
        vTaskDelay(pdMS_TO_TICKS(1500));
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&e->ip_info.ip));
        s_up = true;
        esp_netif_sntp_start();        // ask for the time now, not at the next retry
        ESP_LOGI(TAG, "Wi-Fi up, %s", s_ip);
    }
}

void net_start(void)
{
    setenv("TZ", g_set.tz, 1);
    tzset();
    if (!g_set.wifi_ssid[0]) {
        ESP_LOGW(TAG, "no Wi-Fi set yet - run tools/gauntley_setup.py");
        return;
    }
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&ic));
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL);
    wifi_config_t wc = {0};
    memcpy(wc.sta.ssid, g_set.wifi_ssid, strnlen(g_set.wifi_ssid, sizeof(wc.sta.ssid)));
    memcpy(wc.sta.password, g_set.wifi_pass, strnlen(g_set.wifi_pass, sizeof(wc.sta.password)));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_sntp_config_t sc = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    sc.start = false;
    esp_netif_sntp_init(&sc);
}
bool net_up(void) { return s_up; }
const char *net_ip(void) { return s_ip; }

typedef struct { buf_t *out; chunk_cb cb; int timeout_ms; } rx_t;
static SemaphoreHandle_t s_now_lock;
static esp_http_client_handle_t s_now;                         // the request being waited for

static void hang_up(esp_http_client_handle_t c)
{
    int fd = esp_http_client_get_socket(c);
    if (fd >= 0) shutdown(fd, SHUT_RDWR);                       // the waiting read or write ends at once
}
void net_abort(void)
{
    if (!s_now_lock) return;
    xSemaphoreTake(s_now_lock, portMAX_DELAY);
    if (s_now) hang_up(s_now);
    xSemaphoreGive(s_now_lock);
}
static void set_now(esp_http_client_handle_t c)
{
    xSemaphoreTake(s_now_lock, portMAX_DELAY);
    s_now = c;
    xSemaphoreGive(s_now_lock);
}

static esp_err_t on_http(esp_http_client_event_t *e)
{
    rx_t *r = e->user_data;
    if (e->event_id == HTTP_EVENT_ON_CONNECTED) esp_http_client_set_timeout_ms(e->client, r->timeout_ms);
    if (brain_cancelled()) { hang_up(e->client); return ESP_OK; }
    if (e->event_id == HTTP_EVENT_ON_DATA && e->data_len > 0) {
        if (r->cb && esp_http_client_get_status_code(e->client) == 200) r->cb(e->data, e->data_len);
        else if (r->out && r->out->len < 512 * 1024) buf_add(r->out, e->data, e->data_len);
    }
    return ESP_OK;
}

int net_post(const char *url, const hdr_t *h, int nh, const void *body, size_t len,
             buf_t *out, chunk_cb cb, int timeout_ms)
{
    rx_t r = {.out = out, .cb = cb, .timeout_ms = timeout_ms};
    if (!s_now_lock) s_now_lock = xSemaphoreCreateMutex();      // only the brain task comes here
    if (!s_now_lock || brain_cancelled()) return -1;
    esp_http_client_config_t cfg = {
        .url = url, .method = HTTP_METHOD_POST, .timeout_ms = 10000, .event_handler = on_http,
        .user_data = &r, .crt_bundle_attach = esp_crt_bundle_attach, .buffer_size = 4096,
        .buffer_size_tx = 2048, .disable_auto_redirect = true,     // never carry keys to another host
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return -1;
    for (int i = 0; i < nh; i++) esp_http_client_set_header(c, h[i].k, h[i].v);
    esp_http_client_set_post_field(c, body, len);
    set_now(c);
    esp_err_t e = esp_http_client_perform(c);
    set_now(NULL);
    int st = e == ESP_OK ? esp_http_client_get_status_code(c) : -1;
    if (e != ESP_OK && !brain_cancelled()) ESP_LOGE(TAG, "POST failed: %s", esp_err_to_name(e));
    esp_http_client_cleanup(c);
    return st;
}
