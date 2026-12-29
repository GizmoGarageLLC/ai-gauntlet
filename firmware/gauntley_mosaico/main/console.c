// Line console on the USB-C port (TinyUSB serial). Settings go in here, straight to NVS.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bsp/esp_mosaico.h"
#include "esp_core_dump.h"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "g.h"
#include "soc/lp_system_reg.h"
#include "soc/soc.h"
#include "tinyusb.h"
#include "tinyusb_cdc_acm.h"
#include "tinyusb_console.h"
#include "tinyusb_default_config.h"

static QueueHandle_t s_rx;

static void on_rx(int itf, cdcacm_event_t *e)
{
    uint8_t b[64];
    size_t n = 0;
    while (tinyusb_cdcacm_read(itf, b, sizeof(b), &n) == ESP_OK && n) {
        for (size_t i = 0; i < n; i++) xQueueSend(s_rx, &b[i], 0);
    }
}

static bool unhex(char *s)               // in place; keeps odd characters and spaces intact
{
    size_t n = strlen(s);
    if (n % 2) return false;
    for (size_t i = 0; i < n; i += 2) {
        if (!isxdigit((unsigned char)s[i]) || !isxdigit((unsigned char)s[i + 1])) return false;
        char h[3] = {s[i], s[i + 1], 0};
        s[i / 2] = strtol(h, NULL, 16);
    }
    s[n / 2] = 0;
    return true;
}

static volatile bool s_ready;
void console_ready(void) { s_ready = true; }      // until then, commands wait: the rest isn't running yet

static esp_core_dump_summary_t *s_crash;
static char s_why[160];
void console_map_crash(void)
{
    s_crash = heap_caps_calloc(1, sizeof(*s_crash), MALLOC_CAP_SPIRAM);
    if (!s_crash || esp_core_dump_image_check() != ESP_OK || esp_core_dump_get_summary(s_crash) != ESP_OK) {
        free(s_crash);
        s_crash = NULL;
    } else esp_core_dump_get_panic_reason(s_why, sizeof(s_why));
}

static void show_crash(void)                      // addresses are for addr2line with the build's .elf
{
    esp_core_dump_summary_t *c = s_crash;
    if (!c) { printf("OK no crash recorded\n"); return; }
    printf("task %s, pc %08lx, ra %08lx, cause %lu, value %08lx %s\ncode on stack:", c->exc_task, (unsigned long)c->exc_pc,
           (unsigned long)c->ex_info.ra, (unsigned long)c->ex_info.mcause, (unsigned long)c->ex_info.mtval, s_why);
    for (uint32_t i = 0, n = 0; i + 4 <= c->exc_bt_info.dump_size && n < 40; i += 4) {
        uint32_t w;
        memcpy(&w, c->exc_bt_info.stackdump + i, 4);
        if (esp_ptr_executable((void *)w)) { printf(" %08lx", (unsigned long)w); n++; }
    }
    printf("\nOK crash\n");
}

static void run(char *l)
{
    static buf_t lua;
    static bool in_lua;
    if (in_lua) {
        if (!strcmp(l, ".")) {
            in_lua = false;
            script_run(lua.p ? (char *)lua.p : "", false);
            buf_free(&lua);
            printf("OK script sent\n");
        } else { buf_add(&lua, l, strlen(l)); buf_add(&lua, "\n", 1); }
        return;
    }
    char *a = strchr(l, ' ');
    if (a) *a++ = 0; else a = l + strlen(l);
    if (!strcmp(l, "set")) {                                // set <name> <value as hex>; never echoed
        char *v = strchr(a, ' ');
        if (v) *v++ = 0; else v = a + strlen(a);
        bool ok = unhex(v) && settings_put(a, v);
        if (ok && !strcmp(a, "wake")) wake_reload();
        printf(ok ? "OK %s\n" : "ERR %s\n", a);
    } else if (!strcmp(l, "status")) {
        bsp_battery_status_t b = {0};
        bsp_battery_read(&b);
        static const char *const R[] = {"unknown", "power on", "reset pin", "software", "CRASH", "interrupt watchdog", "task watchdog",
                                        "watchdog", "deep sleep", "low voltage"};
        int why = esp_reset_reason();
        printf("up %lld s, last start: %s\n", esp_timer_get_time() / 1000000, why < 10 ? R[why] : "other");
        printf("computer: %s; wake word: %s\n", hid_describe(), wake_describe());
        printf("Gauntley: wifi %s (%s), screen %d fps, slots [%s], script [%s], battery %d%% %d mV, free %u KB internal %u KB psram\n",
               net_up() ? "up" : "down", net_ip(), face_fps(), slots_describe(), script_status(),
               b.state_of_charge, b.voltage_mv,
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024, (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
        motion_status();
        settings_print();
        printf("OK status\n");
    } else if (!strcmp(l, "crash")) { show_crash();
    } else if (!strcmp(l, "hang")) { abort();                 // records what every task is waiting for, then restarts
    } else if (!strcmp(l, "pair")) { printf(hid_bt_pair() == ESP_OK ? "OK pairing for 2 minutes\n" : "ERR Bluetooth\n");
    } else if (!strcmp(l, "unpair")) { printf(hid_bt_forget() == ESP_OK ? "OK pairings erased\n" : "ERR Bluetooth\n");
    } else if (!strcmp(l, "pubkey")) { jwt_print_public();
    } else if (!strcmp(l, "newkey")) {                      // n8n must then be given the new public key
        printf(jwt_start(true) == ESP_OK ? "OK new key made\n" : "ERR key\n");
    } else if (!strcmp(l, "ask")) { brain_ask(a, false); printf("OK asking\n");
    } else if (!strcmp(l, "say")) { brain_say(a); printf("OK saying\n");
    } else if (!strcmp(l, "lua")) { in_lua = true; printf("OK end with a line holding only .\n");
    } else if (!strcmp(l, "stop")) { script_stop(false); printf("OK stopped\n");
    } else if (!strcmp(l, "forget")) { script_stop(true); printf("OK saved script deleted\n");
    } else if (!strcmp(l, "camera")) {
        esp_err_t e = cam_open();
        uint8_t *j = NULL;
        size_t n = 0;
        if (e == ESP_OK) e = cam_jpeg(&j, &n);
        printf("%s camera: %s, %u byte photo\n", e == ESP_OK ? "OK" : "ERR", esp_err_to_name(e), (unsigned)n);
        heap_caps_free(j);
        cam_close();
    } else if (!strcmp(l, "mic")) {
        extern int brain_mic_test(void);
        printf("OK mic loudness %d\n", brain_mic_test());
    } else if (!strcmp(l, "reboot")) { printf("OK\n"); vTaskDelay(200); esp_restart();
    } else if (!strcmp(l, "flash")) {                       // ROM download mode, ready for esptool
        printf("OK\n");
        vTaskDelay(200);
        REG_SET_BIT(LP_SYSTEM_REG_SYS_CTRL_REG, LP_SYSTEM_REG_FORCE_DOWNLOAD_BOOT);
        esp_restart();
    } else if (l[0]) printf("commands: status set pair unpair pubkey newkey ask say lua stop forget camera mic reboot flash hang\n");
}

static void task(void *arg)
{
    static char line[2048];
    size_t n = 0;
    char c;
    while (!s_ready) vTaskDelay(pdMS_TO_TICKS(50));
    while (true) {
        if (xQueueReceive(s_rx, &c, pdMS_TO_TICKS(100)) != pdTRUE) { fflush(stdout); continue; }
        if (c == '\r') continue;
        if (c == '\n') { line[n] = 0; run(line); memset(line, 0, sizeof(line)); n = 0; fflush(stdout); }
        else if (n + 1 < sizeof(line)) line[n++] = c;
    }
}

void console_start(void)
{
    s_rx = xQueueCreate(4096, 1);
    tinyusb_config_t uc = TINYUSB_DEFAULT_CONFIG();
    uc.descriptor.full_speed_config = hid_usb_full();     // serial port plus keyboard and mouse
    uc.descriptor.high_speed_config = hid_usb_high();
    ESP_ERROR_CHECK(tinyusb_driver_install(&uc));
    const tinyusb_config_cdcacm_t ac = {.cdc_port = TINYUSB_CDC_ACM_0, .callback_rx = on_rx};
    ESP_ERROR_CHECK(tinyusb_cdcacm_init(&ac));
    ESP_ERROR_CHECK(tinyusb_console_init(TINYUSB_CDC_ACM_0));
    xTaskCreate(task, "console", 8192, NULL, 5, NULL);
}
