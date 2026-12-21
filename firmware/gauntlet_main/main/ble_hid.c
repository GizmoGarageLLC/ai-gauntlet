// BLE HID device (keyboard + mouse) using ESP-IDF's esp_hidd on the NimBLE host.
#include <string.h>
#include "ble_hid.h"
#include "esp_hidd.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"

static const char *TAG = "ble_hid";
static esp_hidd_dev_t *s_dev;
static volatile bool s_connected;

void ble_store_config_init(void);   // provided by NimBLE's store/config

#define RID_KEYBOARD 1
#define RID_MOUSE    2

static const uint8_t s_report_map[] = {
    // ---- Keyboard (report ID 1) ----
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, RID_KEYBOARD,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x08, 0x81, 0x02,             // modifiers
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01,             // reserved
    0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02,  // LEDs
    0x95, 0x01, 0x75, 0x03, 0x91, 0x01,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65,
    0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00, // 6 keys
    0xC0,
    // ---- Mouse (report ID 2) ----
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, RID_MOUSE,
    0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x05, 0x15, 0x00, 0x25, 0x01,
    0x95, 0x05, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x03, 0x81, 0x01,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38,
    0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06,
    0xC0, 0xC0,
};

static esp_hid_raw_report_map_t s_maps[] = {{.data = s_report_map, .len = sizeof(s_report_map)}};

static esp_hid_device_config_t s_cfg = {
    .vendor_id = 0x16C0,
    .product_id = 0x05DF,
    .version = 0x0100,
    .device_name = "AI Gauntlet",
    .manufacturer_name = "Gauntlet Works",
    .serial_number = "0001",
    .report_maps = s_maps,
    .report_maps_len = 1,
};

static void start_advertising(void);

static int gap_event(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status != 0) {
            start_advertising();
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
    case BLE_GAP_EVENT_ADV_COMPLETE:
        start_advertising();
        break;
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        struct ble_gap_conn_desc desc;
        if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) == 0) {
            ble_store_util_delete_peer(&desc.peer_id_addr);
        }
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
    default:
        break;
    }
    return 0;
}

static void start_advertising(void)
{
    struct ble_hs_adv_fields f = {0};
    const char *name = ble_svc_gap_device_name();
    static ble_uuid16_t hid_uuid = BLE_UUID16_INIT(0x1812);
    f.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    f.appearance = 0x03C1;           // keyboard
    f.appearance_is_present = 1;
    f.name = (uint8_t *)name;
    f.name_len = strlen(name);
    f.name_is_complete = 1;
    f.uuids16 = &hid_uuid;
    f.num_uuids16 = 1;
    f.uuids16_is_complete = 1;
    if (ble_gap_adv_set_fields(&f) != 0) {
        ESP_LOGE(TAG, "adv fields failed");
        return;
    }
    struct ble_gap_adv_params p = {0};
    p.conn_mode = BLE_GAP_CONN_MODE_UND;
    p.disc_mode = BLE_GAP_DISC_MODE_GEN;
    p.itvl_min = BLE_GAP_ADV_ITVL_MS(30);
    p.itvl_max = BLE_GAP_ADV_ITVL_MS(50);
    int rc = ble_gap_adv_start(BLE_OWN_ADDR_PUBLIC, NULL, BLE_HS_FOREVER, &p, gap_event, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGW(TAG, "adv start rc=%d", rc);
    }
}

static void on_sync(void)
{
    ble_hs_util_ensure_addr(0);
    start_advertising();
}

static void hidd_event_cb(void *handler_args, esp_event_base_t base, int32_t id, void *event_data)
{
    switch ((esp_hidd_event_t)id) {
    case ESP_HIDD_START_EVENT:
        start_advertising();
        break;
    case ESP_HIDD_CONNECT_EVENT:
        s_connected = true;
        ESP_LOGI(TAG, "PC connected");
        break;
    case ESP_HIDD_DISCONNECT_EVENT:
        s_connected = false;
        ESP_LOGI(TAG, "PC disconnected");
        start_advertising();
        break;
    default:
        break;
    }
}

static void host_task(void *param)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

esp_err_t ble_hid_start(void)
{
    ESP_ERROR_CHECK(nimble_port_init());
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;   // "Just Works" pairing
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 0;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_svc_gap_device_name_set("AI Gauntlet");
    ble_svc_gap_device_appearance_set(0x03C1);

    esp_err_t err = esp_hidd_dev_init(&s_cfg, ESP_HID_TRANSPORT_BLE, hidd_event_cb, &s_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_hidd_dev_init: %s", esp_err_to_name(err));
        return err;
    }
    ble_store_config_init();
    nimble_port_freertos_init(host_task);
    return ESP_OK;
}

bool ble_hid_connected(void)
{
    return s_connected;
}

void ble_hid_send_keyboard(const uint8_t report[8])
{
    if (s_connected) {
        esp_hidd_dev_input_set(s_dev, 0, RID_KEYBOARD, (uint8_t *)report, 8);
    }
}

void ble_hid_send_mouse(uint8_t buttons, int8_t dx, int8_t dy, int8_t wheel)
{
    if (s_connected) {
        uint8_t r[4] = {buttons, (uint8_t)dx, (uint8_t)dy, (uint8_t)wheel};
        esp_hidd_dev_input_set(s_dev, 0, RID_MOUSE, r, sizeof(r));
    }
}

static bool ascii_to_usage(char c, uint8_t *usage, bool *shift)
{
    static const char *sh = "!@#$%^&*()";
    *shift = false;
    if (c >= 'a' && c <= 'z') { *usage = 0x04 + (c - 'a'); return true; }
    if (c >= 'A' && c <= 'Z') { *usage = 0x04 + (c - 'A'); *shift = true; return true; }
    if (c >= '1' && c <= '9') { *usage = 0x1E + (c - '1'); return true; }
    if (c == '0') { *usage = 0x27; return true; }
    for (int i = 0; sh[i]; i++) {
        if (c == sh[i]) { *usage = 0x1E + i; *shift = true; return true; }
    }
    struct { char c; uint8_t u; bool s; } map[] = {
        {' ', 0x2C, 0}, {'\n', 0x28, 0}, {'-', 0x2D, 0}, {'_', 0x2D, 1}, {'=', 0x2E, 0}, {'+', 0x2E, 1},
        {'[', 0x2F, 0}, {'{', 0x2F, 1}, {']', 0x30, 0}, {'}', 0x30, 1}, {'\\', 0x31, 0}, {'|', 0x31, 1},
        {';', 0x33, 0}, {':', 0x33, 1}, {'\'', 0x34, 0}, {'"', 0x34, 1}, {'`', 0x35, 0}, {'~', 0x35, 1},
        {',', 0x36, 0}, {'<', 0x36, 1}, {'.', 0x37, 0}, {'>', 0x37, 1}, {'/', 0x38, 0}, {'?', 0x38, 1},
    };
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (map[i].c == c) { *usage = map[i].u; *shift = map[i].s; return true; }
    }
    return false;
}

void ble_hid_type_text(const char *text)
{
    if (!s_connected || !text) {
        return;
    }
    const uint8_t up[8] = {0};
    for (const char *p = text; *p; p++) {
        uint8_t u;
        bool shift;
        if (!ascii_to_usage(*p, &u, &shift)) {
            continue;   // skip non-ASCII (e.g. smart quotes)
        }
        uint8_t down[8] = {shift ? 0x02 : 0x00, 0, u, 0, 0, 0, 0, 0};
        esp_hidd_dev_input_set(s_dev, 0, RID_KEYBOARD, down, 8);
        vTaskDelay(pdMS_TO_TICKS(8));
        esp_hidd_dev_input_set(s_dev, 0, RID_KEYBOARD, (uint8_t *)up, 8);
        vTaskDelay(pdMS_TO_TICKS(8));
    }
}
