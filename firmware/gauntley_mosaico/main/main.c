// Gauntley: hold the AI button (or the screen, if a script took the button) and talk.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "bsp/esp_mosaico.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "g.h"
#include "nvs_flash.h"

#define MAX_SECONDS 30
static const char *TAG = "gauntley";
typedef struct { char type; bool photo; char *text; } job_t;     // 't'alk 'w'ake 's'ay 'a'sk
static QueueHandle_t s_jobs;
static volatile bool s_ai, s_touch, s_busy, s_cancel;
static int16_t *s_pcm;

bool brain_busy(void) { return s_busy; }

static void queue_job(char type, const char *text, bool photo)
{
    job_t j = {.type = type, .photo = photo, .text = text ? strdup(text) : NULL};
    if (xQueueSend(s_jobs, &j, 0) != pdTRUE) { free(j.text); ESP_LOGW(TAG, "too much queued, dropped"); }
}
void brain_say(const char *t) { queue_job('s', t, false); }
void brain_ask(const char *t, bool photo) { queue_job('a', t, photo); }

void brain_cancel(void)
{
    job_t j;
    s_cancel = s_busy;
    while (xQueueReceive(s_jobs, &j, 0) == pdTRUE) free(j.text);
}

static bool held(void) { return s_ai || s_touch; }

static int64_t s_mic_until;
static bool mic_window(void) { return esp_timer_get_time() < s_mic_until; }
int brain_mic_test(void)
{
    if (s_busy) return -1;
    s_mic_until = esp_timer_get_time() + 1500000;
    int n = sound_record(s_pcm, RATE, mic_window, false);
    face_level(0);
    double sum = 0;
    for (int i = 0; i < n; i++) sum += (double)s_pcm[i] * s_pcm[i];
    return n ? (int)sqrt(sum / n) : -1;
}

static void trouble(const char *why)
{
    ESP_LOGE(TAG, "%s", why);
    face_set(FACE_ERROR);
    sound_tone(220, 180);
    sound_tone(150, 260);
    vTaskDelay(pdMS_TO_TICKS(1500));
}

// Splits a reply into speech and its ```lua block (either may be empty).
static char *take_script(char *reply)
{
    char *a = strstr(reply, "```");
    if (!a) return NULL;
    char *body = strchr(a, '\n'), *z = body ? strstr(body, "```") : NULL;
    if (!body || !z) { *a = 0; return NULL; }                    // cut off: never run half a script
    char *lua = strndup(body + 1, z - body - 1);
    memmove(a, z + 3, strlen(z + 3) + 1);
    return lua;
}

static void converse(const char *heard, bool photo)
{
    if (!net_up()) { trouble("no Wi-Fi"); return; }
    if (!g_set.ask_url[0]) { trouble("no agent address set - run gauntley_setup.py"); return; }
    face_set(FACE_THINK);
    uint8_t *jpg = NULL;
    size_t jn = 0;
    char note[300] = "";
    if (photo) {
        bool was = cam_is_open();
        esp_err_t e = cam_open();
        if (e == ESP_OK) e = cam_jpeg(&jpg, &jn);
        if (!was) cam_close();
        if (e != ESP_OK) snprintf(note, sizeof(note), "you tried to take a photo but the camera failed: %s", esp_err_to_name(e));
    }
    char *reply = cloud_ask(heard, note, jpg, jn);
    heap_caps_free(jpg);
    if (s_cancel) { free(reply); return; }
    for (int attempt = 0; reply; attempt++) {
        char *lua = take_script(reply);
        if (lua) {
            script_run(lua, strncmp(lua, "-- save", 7) == 0);
            free(lua);
        }
        if (strspn(reply, " \r\n\t") < strlen(reply) && !cloud_say(reply)) trouble(cloud_error());
        free(reply);
        reply = NULL;
        if (!lua) return;
        vTaskDelay(pdMS_TO_TICKS(1200));
        if (strncmp(script_status(), "error", 5) || attempt >= 2) return;
        face_set(FACE_THINK);
        snprintf(note, sizeof(note), "your last script failed with %s", script_status());
        reply = cloud_ask("(automatic) Your script failed. Send a corrected one, with a very short comment.", note, NULL, 0);
        if (s_cancel) { free(reply); return; }
    }
    if (cloud_error()[0]) {
        char why[100];
        strlcpy(why, cloud_error(), sizeof(why));
        cloud_say(why);
        trouble(why);
    }
}

// After the wake word: record until the person has been quiet for a moment.
static int64_t s_t0, s_last_voice;
static bool s_voice;
static bool until_quiet(void)
{
    int64_t now = esp_timer_get_time() / 1000;
    int loud = sound_level(), limit = wake_noise() * 5 / 2;
    if (limit < 220) limit = 220;
    if (now - s_t0 > 250 && loud > limit) { s_voice = true; s_last_voice = now; }   // the buzz ends first
    if (s_ai) return true;                                       // the button always keeps it open
    if (s_cancel) return false;
    return s_voice ? now - s_last_voice < 1000 : now - s_t0 < 5000;
}
void brain_wake(void) { if (!s_busy) queue_job('w', NULL, false); }

static void talk(bool woken)
{
    if (!net_up() || !g_set.el_key[0]) { trouble(net_up() ? "no ElevenLabs key set" : "no Wi-Fi"); return; }
    face_set(FACE_LISTEN);
    int n = 0;
    if (woken) {
        n = wake_take_recent(s_pcm, WAKE_KEEP);
        bsp_motor_set_strength(60);
        vTaskDelay(pdMS_TO_TICKS(45));
        bsp_motor_set(false);
        s_t0 = esp_timer_get_time() / 1000;
        s_voice = false;
        n += sound_record(s_pcm + n, RATE * MAX_SECONDS - n, until_quiet, true);
        if (!s_voice || s_cancel) return;                        // only the name, nothing asked
    } else {
        n = sound_record(s_pcm, RATE * MAX_SECONDS, held, false);
        if (n < RATE / 3) return;                                // just a tap
    }
    face_set(FACE_THINK);
    char *heard = cloud_hear(s_pcm, n);
    if (!heard) {
        if (cloud_error()[0]) trouble(cloud_error());
        return;
    }
    ESP_LOGI(TAG, "heard %u characters", (unsigned)strlen(heard));
    converse(heard, false);
    free(heard);
}

static void brain_task(void *arg)
{
    job_t j;
    while (true) {
        xQueueReceive(s_jobs, &j, portMAX_DELAY);
        s_cancel = false;
        s_busy = true;
        if (j.type == 't' || j.type == 'w') talk(j.type == 'w');
        else if (j.type == 'a') converse(j.text ? j.text : "", j.photo);
        else if (!net_up() || !cloud_say(j.text)) trouble(net_up() ? cloud_error() : "no Wi-Fi");
        free(j.text);
        face_set(FACE_IDLE);
        s_busy = false;
    }
}

static void input_task(void *arg)
{
    esp_lcd_touch_handle_t tp = arg;
    bool ai = false, boot = false, touch = false, talk_sent = false;
    int64_t touch_t0 = 0, boot_t0 = 0;
    int ai_n = 0, boot_n = 0;
    int tx = 0, ty = 0;
    while (true) {
        int64_t now = esp_timer_get_time() / 1000;
        ai_n = gpio_get_level(BSP_BUTTON_AI_GPIO) ? 0 : ai_n + 1;
        boot_n = gpio_get_level(BSP_BUTTON_BOOT_GPIO) ? 0 : boot_n + 1;
        bool a = ai_n >= 2, b = boot_n >= 2;
        if (a != ai) {
            ai = a;
            script_event_button("ai", a);
            if (!script_wants_button()) {
                s_ai = a;
                if (a && !s_busy) queue_job('t', NULL, false);
            } else s_ai = false;
        }
        if (b != boot) { boot = b; boot_t0 = now; script_event_button("boot", b); }
        if (boot && boot_t0 && now - boot_t0 > 1000) {           // panic button: hold BOOT 1 s
            boot_t0 = 0;
            ESP_LOGW(TAG, "script stopped by the BOOT button");
            brain_cancel();
            script_stop(false);
            face_notice("STOPPED", "", 1200);
        }
        if (tp && esp_lcd_touch_read_data(tp) == ESP_OK) {
            esp_lcd_touch_point_data_t pt[1];
            uint8_t n = 0;
            bool t = esp_lcd_touch_get_data(tp, pt, &n, 1) == ESP_OK && n > 0;
            if (t) { tx = pt[0].x; ty = pt[0].y; }
            if (t != touch) {
                touch = t;
                touch_t0 = now;
                script_event_touch(tx, ty, t);
                if (!t) s_touch = talk_sent = false;
            }
            if (t && face_get() == FACE_IDLE) face_look(tx / 240.0f - 1, ty / 240.0f - 1, 400);
            if (t && !talk_sent && !s_busy && script_wants_button() && now - touch_t0 > 900) {
                talk_sent = s_touch = true;
                queue_job('t', NULL, false);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

#define TRY(what, x) do { esp_err_t _e = (x); if (_e != ESP_OK) ESP_LOGE(TAG, "%s failed: %s", what, esp_err_to_name(_e)); } while (0)

void app_main(void)
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        e = nvs_flash_init();
    }
    ESP_ERROR_CHECK(e);
    // Mapping flash stops the cache without pausing the other core, which crashes whatever runs there from
    // flash. So everything that maps flash is done here, before any task exists on the other core.
    console_map_crash();
    wake_map_model();
    settings_load();
    TRY("identity key", jwt_start(false));
    s_jobs = xQueueCreate(6, sizeof(job_t));
    s_pcm = heap_caps_malloc(RATE * MAX_SECONDS * 2, MALLOC_CAP_SPIRAM);
    assert(s_jobs && s_pcm);

    TRY("power", bsp_power_init());
    gpio_config_t bc = {.pin_bit_mask = BIT64(BSP_BUTTON_AI_GPIO) | BIT64(BSP_BUTTON_BOOT_GPIO),
                        .mode = GPIO_MODE_INPUT, .pull_up_en = 1};
    gpio_config(&bc);
    vTaskDelay(pdMS_TO_TICKS(30));
    bool safe = !gpio_get_level(BSP_BUTTON_AI_GPIO);

    console_start();
    TRY("screen", face_start());
    face_brightness(80);
    esp_lcd_touch_handle_t tp = NULL;
    TRY("touch", bsp_touch_new((bsp_display_rotation_t)g_set.rotation, &tp));
    TRY("sound", sound_start());
    TRY("vibration", bsp_motor_init());
    TRY("battery gauge", bsp_battery_init());
    TRY("motion sensor", bsp_imu_init());
    TRY("motion sensor start", bsp_imu_start(NULL));
    slots_scan(true);
    net_start();
    hid_start();
    TRY("scripts", script_start(safe));
    TRY("wake word", wake_start());
    xTaskCreatePinnedToCore(brain_task, "brain", 16384, NULL, 5, NULL, 0);
    xTaskCreatePinnedToCore(input_task, "input", 4096, tp, 6, NULL, 0);
    sound_tone(660, 70);
    sound_tone(990, 110);
    console_ready();
    ESP_LOGI(TAG, "Gauntley is awake");
}
