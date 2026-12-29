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
typedef struct { char type; bool photo; char *text; uint8_t *img; size_t n; } job_t;     // 't'alk 'w'ake 'f'ollow-up 's'ay 'a'sk
static QueueHandle_t s_jobs;
static volatile bool s_ai, s_touch, s_busy, s_cancel;
static int16_t *s_pcm;

bool brain_busy(void) { return s_busy; }
bool brain_cancelled(void) { return s_cancel; }

static void queue_job(char type, const char *text, bool photo)
{
    job_t j = {.type = type, .photo = photo, .text = text ? strdup(text) : NULL};
    if (xQueueSend(s_jobs, &j, 0) != pdTRUE) { free(j.text); ESP_LOGW(TAG, "too much queued, dropped"); }
}
void brain_say(const char *t) { queue_job('s', t, false); }
void brain_ask(const char *t, bool photo) { queue_job('a', t, photo); }

void brain_ask_screen(const char *t, uint8_t *img, size_t n)
{
    job_t j = {.type = 'a', .text = strdup(t), .img = img, .n = n};
    if (xQueueSend(s_jobs, &j, 0) != pdTRUE) { free(j.text); heap_caps_free(img); ESP_LOGW(TAG, "too much queued, dropped"); }
}

void brain_cancel(void)
{
    job_t j;
    motion_cancel();
    s_cancel = s_busy;
    while (xQueueReceive(s_jobs, &j, 0) == pdTRUE) { free(j.text); heap_caps_free(j.img); }
    net_abort();
}

// A tap on the screen or a press of the button while he thinks or speaks.
static bool interrupt(void)
{
    if (!s_busy || s_cancel || (face_get() != FACE_THINK && face_get() != FACE_SPEAK)) return false;
    ESP_LOGI(TAG, "interrupted");
    brain_cancel();
    face_notice("OKAY", "stopped", 900);
    return true;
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

// Takes every [tag] of this kind out of the reply; true if there was one.
static bool take_tag(char *s, const char *tag)
{
    bool found = false;
    for (char *p; (p = strcasestr(s, tag)); found = true) memmove(p, p + strlen(tag), strlen(p + strlen(tag)) + 1);
    return found;
}

static bool converse(const char *heard, bool photo, const uint8_t *img, size_t in, bool follow)   // true: he wants to hear an answer
{
    if (!net_up()) { trouble("no Wi-Fi"); return false; }
    if (!g_set.ask_url[0]) { trouble("no agent address set - run gauntley_setup.py"); return false; }
    face_set(FACE_THINK);
    uint8_t *jpg = NULL;
    size_t jn = 0;
    char note[300] = "";
    bool more = false;
    if (follow) strcpy(note, "you were still listening after your last answer, so this came without your name. If it was clearly not meant for you, reply with only [quiet]");
    if (photo) {
        bool was = cam_is_open();
        esp_err_t e = cam_open();
        if (e == ESP_OK) e = cam_jpeg(&jpg, &jn);
        if (!was) cam_close();
        if (e != ESP_OK) snprintf(note, sizeof(note), "you tried to take a photo but the camera failed: %s", esp_err_to_name(e));
    }
    char *reply = cloud_ask(heard, note, img ? img : jpg, img ? in : jn, img != NULL);
    heap_caps_free(jpg);
    if (s_cancel) { free(reply); return false; }
    for (int attempt = 0; reply; attempt++) {
        char *lua = take_script(reply);
        more = take_tag(reply, "[listen]");
        ESP_LOGI(TAG, "reply: %u characters, script: %s, keeps listening: %s", (unsigned)strlen(reply),
                 !lua ? "none" : !strncmp(lua, "-- once", 7) ? "once" : !strncmp(lua, "-- save", 7) ? "saved" : "new", more ? "yes" : "no");
        if (lua) {
            script_run(lua, strncmp(lua, "-- save", 7) == 0);
            free(lua);
        }
        if (take_tag(reply, "[quiet]")) { free(reply); return false; }
        if (strspn(reply, " \r\n\t") < strlen(reply) && !cloud_say(reply) && !s_cancel) trouble(cloud_error());
        free(reply);
        reply = NULL;
        if (s_cancel) return false;
        if (!lua) return more;
        vTaskDelay(pdMS_TO_TICKS(1200));
        if (strncmp(script_status(), "error", 5) || attempt >= 2) return more;
        face_set(FACE_THINK);
        snprintf(note, sizeof(note), "your last script failed with %s", script_status());
        reply = cloud_ask("(automatic) Your script failed. Send a corrected one, with a very short comment.", note, NULL, 0, false);
        if (s_cancel) { free(reply); return false; }
    }
    if (cloud_error()[0]) {
        char why[100];
        strlcpy(why, cloud_error(), sizeof(why));
        cloud_say(why);
        trouble(why);
    }
    return false;
}

// After the wake word, or when he expects an answer: record until the person has been quiet for a moment.
static int64_t s_t0, s_last_voice;
static bool s_voice;
static int s_patience;                                          // ms he waits for the first word
static bool until_quiet(void)
{
    int64_t now = esp_timer_get_time() / 1000;
    int loud = sound_level(), limit = wake_noise() * 5 / 2;
    if (limit < 220) limit = 220;
    if (now - s_t0 > 250 && loud > limit) { s_voice = true; s_last_voice = now; }   // the buzz ends first
    if (s_ai) return true;                                       // the button always keeps it open
    if (s_cancel) return false;
    return s_voice ? now - s_last_voice < 1100 : now - s_t0 < s_patience && !uxQueueMessagesWaiting(s_jobs);
}
void brain_wake(void) { if (!s_busy) queue_job('w', NULL, false); }

static bool talk(char how)
{
    if (!net_up() || !g_set.el_key[0]) { trouble(net_up() ? "no ElevenLabs key set" : "no Wi-Fi"); return false; }
    face_set(FACE_LISTEN);
    int n = 0;
    if (how == 'f') {
        s_t0 = esp_timer_get_time() / 1000;
        s_voice = false;
        s_patience = 8000;
        n = sound_record(s_pcm, RATE * MAX_SECONDS, until_quiet, false);
        if (!s_voice || s_cancel) return false;
    } else if (how == 'w') {
        n = wake_take_recent(s_pcm, WAKE_KEEP);
        s_patience = 5000;
        motion_ignore(400);
        bsp_motor_set_strength(60);
        vTaskDelay(pdMS_TO_TICKS(45));
        bsp_motor_set(false);
        s_t0 = esp_timer_get_time() / 1000;
        s_voice = false;
        n += sound_record(s_pcm + n, RATE * MAX_SECONDS - n, until_quiet, true);
        if (!s_voice || s_cancel) return false;                  // only the name, nothing asked
    } else {
        n = sound_record(s_pcm, RATE * MAX_SECONDS, held, false);
        if (n < RATE / 3) return false;                                // just a tap
    }
    face_set(FACE_THINK);
    char *heard = cloud_hear(s_pcm, n);
    if (s_cancel) { free(heard); return false; }
    if (!heard) {
        if (cloud_error()[0]) trouble(cloud_error());
        return false;
    }
    ESP_LOGI(TAG, "heard %u characters", (unsigned)strlen(heard));
    bool more = converse(heard, false, NULL, 0, how == 'f');
    free(heard);
    return more;
}

static void brain_task(void *arg)
{
    job_t j;
    bool more = false;                                           // his last answer asked for a reply
    while (true) {
        if (xQueueReceive(s_jobs, &j, more ? 0 : portMAX_DELAY) != pdTRUE) j = (job_t){.type = 'f'};
        s_cancel = false;
        s_busy = true;
        if (j.type == 'a') more = converse(j.text ? j.text : "", j.photo, j.img, j.n, false);
        else if (j.type != 's') more = talk(j.type);
        else if ((!net_up() || !cloud_say(j.text)) && !s_cancel) trouble(net_up() ? cloud_error() : "no Wi-Fi");
        if (s_cancel || motion_learning()) more = false;
        free(j.text);
        heap_caps_free(j.img);
        if (more) continue;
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
            bool cut = a && interrupt();                         // keep holding to say something else
            if (!cut) script_event_button("ai", a);
            if (cut || !script_wants_button()) {
                s_ai = a;
                if (a && (cut || !s_busy)) queue_job('t', NULL, false);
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
                if (!t || !interrupt()) script_event_touch(tx, ty, t);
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
    bsp_imu_config_t ic = BSP_IMU_CONFIG_DEFAULT();
    ic.accel_range = BMI2_ACC_RANGE_8G;                          // room for quick gestures
    TRY("motion sensor start", bsp_imu_start(&ic));
    slots_scan(true);
    net_start();
    hid_start();
    TRY("scripts", script_start(safe));
    TRY("gestures", motion_start());                             // after scripts: they share the storage
    TRY("wake word", wake_start());
    xTaskCreatePinnedToCore(brain_task, "brain", 16384, NULL, 5, NULL, 0);
    xTaskCreatePinnedToCore(input_task, "input", 4096, tp, 6, NULL, 0);
    sound_tone(660, 70);
    sound_tone(990, 110);
    console_ready();
    ESP_LOGI(TAG, "Gauntley is awake");
}
