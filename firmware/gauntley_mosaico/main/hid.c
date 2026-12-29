// Keyboard, mouse and media keys for a computer or phone, over the USB-C port and over Bluetooth LE.
// Both links use one report layout. New Bluetooth pairings are only accepted for two minutes after
// hid_bt_pair(), and need the random code shown on Gauntley's screen.
#include <stdio.h>
#include <string.h>
#include "class/hid/hid_device.h"
#include "esp_bt.h"
#include "esp_hidd.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "g.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs.h"
#include "services/gap/ble_svc_gap.h"
#include "tinyusb.h"

static const char *TAG = "hid";
static const uint8_t REPORTS[] = {
    TUD_HID_REPORT_DESC_KEYBOARD(HID_REPORT_ID(HID_KEYS)),
    TUD_HID_REPORT_DESC_MOUSE(HID_REPORT_ID(HID_MOUSE)),
    TUD_HID_REPORT_DESC_CONSUMER(HID_REPORT_ID(HID_MEDIA)),
};

// ---------- USB: serial port + HID
#define CFG_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + TUD_HID_DESC_LEN)
#define CFG(bulk, poll) { \
    TUD_CONFIG_DESCRIPTOR(1, 3, 0, CFG_LEN, TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100), \
    TUD_CDC_DESCRIPTOR(0, 4, 0x81, 8, 0x02, 0x82, bulk), \
    TUD_HID_DESCRIPTOR(2, 0, HID_ITF_PROTOCOL_NONE, sizeof(REPORTS), 0x83, 16, poll)}
static const uint8_t FULL[] = CFG(64, 4), HIGH[] = CFG(512, 6);
const uint8_t *hid_usb_full(void) { return FULL; }
const uint8_t *hid_usb_high(void) { return HIGH; }
uint8_t const *tud_hid_descriptor_report_cb(uint8_t itf) { return REPORTS; }
uint16_t tud_hid_get_report_cb(uint8_t itf, uint8_t id, hid_report_type_t t, uint8_t *b, uint16_t n) { return 0; }
static volatile uint8_t s_usb_leds, s_bt_leds;             // what the computer says about Caps Lock and friends
void tud_hid_set_report_cb(uint8_t itf, uint8_t id, hid_report_type_t t, uint8_t const *b, uint16_t n)
{
    if (t == HID_REPORT_TYPE_OUTPUT && id == HID_KEYS && n) s_usb_leds = b[0];
}

// ---------- Bluetooth
void ble_store_config_init(void);
static esp_hidd_dev_t *s_dev;
static volatile bool s_synced, s_secure, s_boot_mode, s_scanning;
static volatile uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static volatile int64_t s_pair_until, s_conn_at;
static uint8_t s_own;
static bt_seen_t *s_seen;
static volatile int s_seen_n;
static int s_seen_max;

static bool pairing(void) { return esp_timer_get_time() < s_pair_until; }
static int gap(struct ble_gap_event *e, void *arg);

static void advertise(void)
{
    if (!s_synced || s_scanning || s_conn != BLE_HS_CONN_HANDLE_NONE || ble_gap_adv_active()) return;
    static ble_uuid16_t hid = BLE_UUID16_INIT(0x1812);
    struct ble_hs_adv_fields f = {
        .flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP,
        .appearance = ESP_HID_APPEARANCE_KEYBOARD, .appearance_is_present = 1,
        .name = (uint8_t *)"Gauntley", .name_len = 8, .name_is_complete = 1,
        .uuids16 = &hid, .num_uuids16 = 1, .uuids16_is_complete = 1,
    };
    struct ble_gap_adv_params p = {.conn_mode = BLE_GAP_CONN_MODE_UND, .disc_mode = BLE_GAP_DISC_MODE_GEN,
        .itvl_min = BLE_GAP_ADV_ITVL_MS(pairing() ? 40 : 200), .itvl_max = BLE_GAP_ADV_ITVL_MS(pairing() ? 60 : 250)};
    int rc = ble_gap_adv_set_fields(&f);
    if (!rc) rc = ble_gap_adv_start(s_own, NULL, BLE_HS_FOREVER, &p, gap, NULL);
    if (rc) ESP_LOGW(TAG, "advertising: %d", rc);
}

static int gap(struct ble_gap_event *e, void *arg)
{
    struct ble_gap_conn_desc d;
    switch (e->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (e->connect.status) break;
        s_secure = s_boot_mode = false;
        s_conn_at = esp_timer_get_time();
        s_conn = e->connect.conn_handle;
        ble_gap_security_initiate(s_conn);
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        s_secure = false;
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        ESP_LOGI(TAG, "Bluetooth disconnected (%d)", e->disconnect.reason);
        break;
    case BLE_GAP_EVENT_ENC_CHANGE:
        if (e->enc_change.status || ble_gap_conn_find(e->enc_change.conn_handle, &d) ||
            !d.sec_state.encrypted || !d.sec_state.authenticated) {
            ble_gap_terminate(e->enc_change.conn_handle, BLE_ERR_AUTH_FAIL);
            break;
        }
        s_secure = true;
        if (pairing()) face_notice("PAIRED", "", 2500);
        s_pair_until = 0;
        ESP_LOGI(TAG, "Bluetooth connected and encrypted");
        break;
    case BLE_GAP_EVENT_REPEAT_PAIRING:
        if (!pairing() || ble_gap_conn_find(e->repeat_pairing.conn_handle, &d)) return BLE_GAP_REPEAT_PAIRING_IGNORE;
        ble_store_util_delete_peer(&d.peer_id_addr);
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    case BLE_GAP_EVENT_PASSKEY_ACTION: {
        if (!pairing() || e->passkey.params.action != BLE_SM_IOACT_DISP) {
            ble_gap_terminate(e->passkey.conn_handle, BLE_ERR_AUTH_FAIL);
            break;
        }
        struct ble_sm_io io = {.action = BLE_SM_IOACT_DISP, .passkey = esp_random() % 1000000};
        char code[8];
        snprintf(code, sizeof(code), "%06u", (unsigned)io.passkey);
        s_conn_at = esp_timer_get_time() + 60000000LL;        // time to type it in
        face_notice(code, "type this to pair", 60000);
        ble_sm_inject_io(e->passkey.conn_handle, &io);
        break;
    }
    case BLE_GAP_EVENT_DISC: {
        struct ble_hs_adv_fields f;
        if (!s_seen || ble_hs_adv_parse_fields(&f, e->disc.data, e->disc.length_data)) break;
        char a[18];
        const uint8_t *m = e->disc.addr.val;
        snprintf(a, sizeof(a), "%02x:%02x:%02x:%02x:%02x:%02x", m[5], m[4], m[3], m[2], m[1], m[0]);
        int i = 0;
        while (i < s_seen_n && strcmp(s_seen[i].addr, a)) i++;
        if (i == s_seen_max) break;
        if (i == s_seen_n) { memset(&s_seen[i], 0, sizeof(bt_seen_t)); strcpy(s_seen[i].addr, a); s_seen_n = i + 1; }
        s_seen[i].rssi = e->disc.rssi;
        if (f.name && f.name_len) {
            int n = f.name_len < sizeof(s_seen[i].name) - 1 ? f.name_len : sizeof(s_seen[i].name) - 1;
            memcpy(s_seen[i].name, f.name, n);
            s_seen[i].name[n] = 0;
        }
        break;
    }
    }
    return 0;
}

static void on_hidd(void *arg, esp_event_base_t b, int32_t id, void *data)
{
    esp_hidd_event_data_t *d = data;
    if (id == ESP_HIDD_OUTPUT_EVENT && d->output.report_id == HID_KEYS && d->output.length) s_bt_leds = d->output.data[0];
    if (id == ESP_HIDD_PROTOCOL_MODE_EVENT) s_boot_mode = d->protocol_mode.protocol_mode == ESP_HID_PROTOCOL_MODE_BOOT;
}

static void on_sync(void)
{
    if (ble_hs_util_ensure_addr(0) == 0 && ble_hs_id_infer_auto(0, &s_own) == 0) s_synced = true;
}
static void host_task(void *arg) { nimble_port_run(); nimble_port_freertos_deinit(); }

static void keeper(void *arg)                 // re-advertises, and drops strangers who don't pair
{
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        uint16_t c = s_conn;
        if (c == BLE_HS_CONN_HANDLE_NONE) advertise();
        else if (!s_secure && esp_timer_get_time() - s_conn_at > 20000000LL) ble_gap_terminate(c, BLE_ERR_REM_USER_CONN_TERM);
    }
}

static void remember_bt(bool on)
{
    nvs_handle_t h;
    if (nvs_open("gauntley", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "bt", on);
    nvs_commit(h);
    nvs_close(h);
}

esp_err_t hid_bt_start(void)
{
    static SemaphoreHandle_t once;
    static esp_err_t result = ESP_ERR_INVALID_STATE;
    if (!once) once = xSemaphoreCreateMutex();
    xSemaphoreTake(once, portMAX_DELAY);
    if (result == ESP_ERR_INVALID_STATE) {
        esp_err_t e = nimble_port_init();
        if (e == ESP_OK) {
            ble_hs_cfg.sync_cb = on_sync;
            ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
            ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_DISP_ONLY;
            ble_hs_cfg.sm_bonding = ble_hs_cfg.sm_mitm = ble_hs_cfg.sm_sc = 1;
            ble_hs_cfg.sm_our_key_dist = ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ID | BLE_SM_PAIR_KEY_DIST_ENC;
            static esp_hid_raw_report_map_t map = {.data = REPORTS, .len = sizeof(REPORTS)};
            static const esp_hid_device_config_t cfg = {.vendor_id = 0x303A, .product_id = 0x4005, .version = 0x0100,
                .device_name = "Gauntley", .manufacturer_name = "Gizmo Garage", .serial_number = "1",
                .report_maps = &map, .report_maps_len = 1};
            e = esp_hidd_dev_init(&cfg, ESP_HID_TRANSPORT_BLE, on_hidd, &s_dev);
        }
        if (e == ESP_OK) {
            ble_svc_gap_device_name_set("Gauntley");
            ble_store_config_init();
            nimble_port_freertos_init(host_task);
            xTaskCreate(keeper, "bt", 4096, NULL, 3, NULL);
        }
        result = e;
        ESP_LOGI(TAG, "Bluetooth start: %s", esp_err_to_name(e));
    }
    xSemaphoreGive(once);
    for (int i = 0; i < 30 && result == ESP_OK && !s_synced; i++) vTaskDelay(pdMS_TO_TICKS(100));
    return result == ESP_OK && !s_synced ? ESP_ERR_TIMEOUT : result;
}

esp_err_t hid_bt_pair(void)
{
    esp_err_t e = hid_bt_start();
    if (e != ESP_OK) return e;
    s_pair_until = esp_timer_get_time() + 120000000LL;
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
    ble_gap_adv_stop();                       // the keeper starts it again, faster
    remember_bt(true);
    face_notice("Gauntley", "choose me in Bluetooth", 6000);
    return ESP_OK;
}

esp_err_t hid_bt_forget(void)
{
    esp_err_t e = hid_bt_start();
    if (e != ESP_OK) return e;
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
    remember_bt(false);
    return ble_store_clear() ? ESP_FAIL : ESP_OK;
}

int hid_bt_scan(bt_seen_t *out, int max, bool begin)   // begin, wait a few seconds, then call again to end
{
    if (begin) {
        if (hid_bt_start() != ESP_OK) return -1;
        s_scanning = true;
        ble_gap_adv_stop();
        s_seen_n = 0;
        s_seen_max = max;
        s_seen = out;
        struct ble_gap_disc_params p = {.itvl = 160, .window = 60};   // leaves radio time for Wi-Fi
        return ble_gap_disc(s_own, 30000, &p, gap, NULL) ? -1 : 0;
    }
    ble_gap_disc_cancel();
    vTaskDelay(pdMS_TO_TICKS(50));
    s_seen = NULL;
    s_scanning = false;
    return s_seen_n;
}

void hid_start(void)                          // Bluetooth comes up by itself once something was paired
{
    nvs_handle_t h;
    uint8_t on = 0;
    if (nvs_open("gauntley", NVS_READONLY, &h) != ESP_OK) return;
    nvs_get_u8(h, "bt", &on);
    nvs_close(h);
    if (on) hid_bt_start();
}

// ---------- sending
static volatile hid_link_t s_link = LINK_AUTO;
void hid_use(hid_link_t l) { s_link = l; }
bool hid_usb_ready(void) { return tud_mounted() && !tud_suspended(); }
bool hid_bt_ready(void) { return s_dev && s_conn != BLE_HS_CONN_HANDLE_NONE && s_secure && !s_boot_mode; }

bool hid_caps_lock(void)
{
    bool bt = s_link == LINK_BT || (s_link == LINK_AUTO && hid_bt_ready());
    return (bt ? s_bt_leds : s_usb_leds) & KEYBOARD_LED_CAPSLOCK;
}

bool hid_send(uint8_t id, const void *data, size_t n)
{
    if (s_link == LINK_BT || (s_link == LINK_AUTO && hid_bt_ready())) {
        if (!hid_bt_ready()) return false;
        uint8_t b[8];
        memcpy(b, data, n);
        bool ok = esp_hidd_dev_input_set(s_dev, 0, id, b, n) == ESP_OK;
        vTaskDelay(pdMS_TO_TICKS(12));        // about one Bluetooth interval, so nothing piles up
        return ok;
    }
    for (int i = 0; i < 100 && hid_usb_ready(); i++) {
        if (tud_hid_ready()) return tud_hid_report(id, data, n);
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    return false;
}

void hid_release_all(void)
{
    static const uint8_t none[8];
    hid_link_t was = s_link;
    if (hid_usb_ready()) { s_link = LINK_USB; hid_send(HID_KEYS, none, 8); hid_send(HID_MOUSE, none, 5); hid_send(HID_MEDIA, none, 2); }
    if (hid_bt_ready()) { s_link = LINK_BT; hid_send(HID_KEYS, none, 8); hid_send(HID_MOUSE, none, 5); hid_send(HID_MEDIA, none, 2); }
    s_link = was;
}

const char *hid_describe(void)
{
    static char b[80];
    snprintf(b, sizeof(b), "USB %s, Bluetooth %s", hid_usb_ready() ? "ready" : "not connected",
             !s_dev ? "off" : hid_bt_ready() ? "ready" : pairing() ? "waiting to pair" : "not connected");
    return b;
}
