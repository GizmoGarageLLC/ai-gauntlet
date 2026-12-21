// OPTIONAL USB HID host (espressif/usb_host_hid): lets you plug a USB keyboard/mouse
// receiver into the gauntlet and pass it through to the PC (GAUNTLET_ENABLE_USB_HOST).
#include <string.h>
#include "app.h"
#include "pc_link.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "usb/hid_host.h"
#include "usb/usb_host.h"
#include "usb_input.h"

static const char *TAG = "usb";
static QueueHandle_t s_dev_q;
static volatile int s_keyboards;
static uint8_t s_prev_keys[6];

typedef struct {
    hid_host_device_handle_t handle;
    hid_host_driver_event_t event;
} dev_evt_t;

bool usb_input_keyboard_present(void)
{
    return s_keyboards > 0;
}

// ---- HID usage -> ASCII (US layout) ----
static char usage_to_ascii(uint8_t u, bool shift)
{
    static const char *lower = "abcdefghijklmnopqrstuvwxyz1234567890";
    static const char *upper = "ABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()";
    if (u >= 0x04 && u <= 0x27) {
        return shift ? upper[u - 0x04] : lower[u - 0x04];
    }
    switch (u) {
    case 0x2C: return ' ';
    case 0x2D: return shift ? '_' : '-';
    case 0x2E: return shift ? '+' : '=';
    case 0x2F: return shift ? '{' : '[';
    case 0x30: return shift ? '}' : ']';
    case 0x31: return shift ? '|' : '\\';
    case 0x33: return shift ? ':' : ';';
    case 0x34: return shift ? '"' : '\'';
    case 0x35: return shift ? '~' : '`';
    case 0x36: return shift ? '<' : ',';
    case 0x37: return shift ? '>' : '.';
    case 0x38: return shift ? '?' : '/';
    default: return 0;
    }
}

static bool key_in(const uint8_t *keys, uint8_t k)
{
    for (int i = 0; i < 6; i++) {
        if (keys[i] == k) return true;
    }
    return false;
}

static void handle_keyboard(const uint8_t *r, size_t len)
{
    if (len < 8) {
        return;
    }
    const uint8_t mod = r[0];
    const uint8_t *keys = &r[2];
    bool f1_now = key_in(keys, 0x3A);

    // F1 always toggles PC mode locally (never forwarded)
    if (f1_now && !key_in(s_prev_keys, 0x3A)) {
        app_post(EV_PC_MODE, 0);
    }

    if (g_bridge_mode) {
        uint8_t fwd[8];
        memcpy(fwd, r, 8);
        for (int i = 2; i < 8; i++) {
            if (fwd[i] == 0x3A || fwd[i] == 0x3B) fwd[i] = 0;   // keep F1/F2 local
        }
        pc_link_keyboard(fwd);
    }

    bool shift = mod & (0x02 | 0x20);
    for (int i = 0; i < 6; i++) {
        uint8_t k = keys[i];
        if (k < 0x04 || key_in(s_prev_keys, k)) {
            continue;   // not a new press
        }
        if (k >= 0x3B && k <= 0x45) {            // F2..F12 always reach the app
            app_post(EV_KEY_FN, k - 0x3A + 1);
            continue;
        }
        if (g_bridge_mode) {
            continue;
        }
        if (k == 0x28 || k == 0x58) {
            app_post(EV_KEY_ENTER, 0);
        } else if (k == 0x2A) {
            app_post(EV_KEY_BACKSPACE, 0);
        } else if (k == 0x29) {
            app_post(EV_NEW_CHAT, 0);          // Esc = new conversation
        } else {
            char c = usage_to_ascii(k, shift);
            if (c) app_post(EV_KEY_CHAR, c);
        }
    }
    memcpy(s_prev_keys, keys, 6);
}

static void handle_mouse(const uint8_t *r, size_t len)
{
    if (len < 3) {
        return;
    }
    uint8_t buttons = r[0];
    int8_t dx = (int8_t)r[1], dy = (int8_t)r[2];
    int8_t wheel = len >= 4 ? (int8_t)r[3] : 0;
    if (g_bridge_mode) {
        pc_link_mouse(buttons, dx, dy, wheel);
    } else if (wheel) {
        app_post(EV_SCROLL, -wheel * 2);
    } else if (buttons & 0x04) {
        app_post(EV_SCROLL, dy / 4);           // middle-drag scrolls the reply
    }
}

static void iface_cb(hid_host_device_handle_t h, const hid_host_interface_event_t event, void *arg)
{
    uint8_t data[64];
    size_t len = 0;
    hid_host_dev_params_t p;
    if (hid_host_device_get_params(h, &p) != ESP_OK) {
        return;
    }
    switch (event) {
    case HID_HOST_INTERFACE_EVENT_INPUT_REPORT:
        if (hid_host_device_get_raw_input_report_data(h, data, sizeof(data), &len) != ESP_OK) {
            return;
        }
        if (p.sub_class == HID_SUBCLASS_BOOT_INTERFACE && p.proto == HID_PROTOCOL_KEYBOARD) {
            handle_keyboard(data, len);
        } else if (p.sub_class == HID_SUBCLASS_BOOT_INTERFACE && p.proto == HID_PROTOCOL_MOUSE) {
            handle_mouse(data, len);
        }
        break;
    case HID_HOST_INTERFACE_EVENT_DISCONNECTED:
        ESP_LOGI(TAG, "HID iface %d disconnected", p.iface_num);
        if (p.proto == HID_PROTOCOL_KEYBOARD && s_keyboards > 0) s_keyboards--;
        hid_host_device_close(h);
        break;
    case HID_HOST_INTERFACE_EVENT_TRANSFER_ERROR:
        ESP_LOGW(TAG, "HID transfer error");
        break;
    default:
        break;
    }
}

static void open_device(hid_host_device_handle_t h)
{
    hid_host_dev_params_t p;
    ESP_ERROR_CHECK(hid_host_device_get_params(h, &p));
    const hid_host_device_config_t cfg = {.callback = iface_cb, .callback_arg = NULL};
    if (hid_host_device_open(h, &cfg) != ESP_OK) {
        return;
    }
    if (p.sub_class == HID_SUBCLASS_BOOT_INTERFACE) {
        // Boot protocol = fixed, simple report layout (works for Logitech receivers)
        hid_class_request_set_protocol(h, HID_REPORT_PROTOCOL_BOOT);
        if (p.proto == HID_PROTOCOL_KEYBOARD) {
            hid_class_request_set_idle(h, 0, 0);
            s_keyboards++;
        }
    }
    ESP_LOGI(TAG, "HID iface %d opened (proto %d)", p.iface_num, p.proto);
    hid_host_device_start(h);
}

static void driver_cb(hid_host_device_handle_t h, const hid_host_driver_event_t event, void *arg)
{
    dev_evt_t e = {.handle = h, .event = event};
    xQueueSend(s_dev_q, &e, 0);
}

static void usb_lib_task(void *arg)
{
    const usb_host_config_t host_cfg = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
    };
    ESP_ERROR_CHECK(usb_host_install(&host_cfg));
    xTaskNotifyGive((TaskHandle_t)arg);
    while (true) {
        uint32_t flags;
        usb_host_lib_handle_events(portMAX_DELAY, &flags);
        if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
            usb_host_device_free_all();
        }
    }
}

static void hid_app_task(void *arg)
{
    dev_evt_t e;
    while (true) {
        if (xQueueReceive(s_dev_q, &e, portMAX_DELAY) && e.event == HID_HOST_DRIVER_EVENT_CONNECTED) {
            open_device(e.handle);
        }
    }
}

esp_err_t usb_input_start(void)
{
    s_dev_q = xQueueCreate(8, sizeof(dev_evt_t));
    xTaskCreatePinnedToCore(usb_lib_task, "usb_lib", 4096, xTaskGetCurrentTaskHandle(), 5, NULL, 0);
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2000));   // wait for usb_host_install

    const hid_host_driver_config_t cfg = {
        .create_background_task = true,
        .task_priority = 5,
        .stack_size = 4096,
        .core_id = 0,
        .callback = driver_cb,
        .callback_arg = NULL,
    };
    ESP_ERROR_CHECK(hid_host_install(&cfg));
    xTaskCreatePinnedToCore(hid_app_task, "hid_app", 4096, NULL, 4, NULL, 0);
    return ESP_OK;
}
