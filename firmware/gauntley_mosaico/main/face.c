// Gauntley's face: a green personality-core eye (drawn in eye.c), plus the
// canvas that scripts draw on and the live camera view. One task owns the panel.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "bsp/esp_mosaico.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "eye.h"
#include "font8x8_basic.h"
#include "g.h"

#define FB_BYTES (SCR * SCR * 2)

static const char *TAG = "face";
static esp_lcd_panel_handle_t s_panel;
static SemaphoreHandle_t s_done, s_lock;
static uint16_t *s_wire, *s_script, *s_work, *s_metal;
static volatile face_state_t s_state;
static volatile view_t s_view;
static volatile bool s_script_dirty;
static volatile int s_level, s_fps, s_blink_req, s_mood;
static volatile uint32_t s_rgb = 0x20F028;
static volatile float s_look_x, s_look_y;
static volatile int64_t s_look_until;

static char s_big[12], s_small[32];
static volatile int64_t s_notice_until;

static void text(uint16_t *fb, int y, const char *s, int size, uint16_t c)
{
    int x0 = (SCR - 8 * size * (int)strlen(s)) / 2;
    for (; *s; s++, x0 += 8 * size) for (int r = 0; r < 8 * size; r++) for (int k = 0; k < 8 * size; k++) {
        int x = x0 + k;
        if (x >= 0 && x < SCR && (font8x8_basic[*s & 127][r / size] >> (k / size)) & 1) fb[(y + r) * SCR + x] = c;
    }
}

void face_notice(const char *big, const char *small, int ms)
{
    strlcpy(s_big, big, sizeof(s_big));
    strlcpy(s_small, small, sizeof(s_small));
    s_notice_until = esp_timer_get_time() + ms * 1000LL;
}

static volatile int s_turn_want, s_turn;
void face_rotate(int d) { s_turn_want = d; }
int face_rotation(void) { return s_turn; }

static bool IRAM_ATTR on_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *e, void *ctx)
{
    BaseType_t w = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)ctx, &w);
    return w == pdTRUE;
}

static void flush(const uint16_t *fb)     // NULL: the picture is already in s_wire
{
    if (fb) for (int i = 0; i < SCR * SCR; i++) s_wire[i] = __builtin_bswap16(fb[i]);
    esp_cache_msync(s_wire, FB_BYTES, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
    xSemaphoreTake(s_done, 0);
    if (esp_lcd_panel_draw_bitmap(s_panel, 0, 0, SCR, SCR, s_wire) == ESP_OK) {
        xSemaphoreTake(s_done, pdMS_TO_TICKS(500));
    }
}

static void eye_step(bool all)
{
    static float lx, ly, tx, ty, open = 1, lid = 0.42f, bot = 1, slant, zoom = 1;
    static int64_t next_look, next_blink, next_lid, blink_t0 = -1;
    static float idle_lid = 0.42f;
    int64_t now = esp_timer_get_time() / 1000;
    float t = now / 1000.0f, glow = 1, target_open = 1;
    float want_lid = 1, want_bot = 1, want_slant = 0, want_zoom = 1;
    int mood = s_mood;
    face_state_t st = s_state;

    if (now < s_look_until) {
        tx = s_look_x;
        ty = s_look_y;
    } else if (st == FACE_THINK) {
        tx = 0.8f * cosf(t * 4);
        ty = 0.8f * sinf(t * 4);
    } else if (st == FACE_LISTEN || st == FACE_SPEAK) {
        tx = ty = 0;
    } else if (now > next_look) {
        bool centre = esp_random() % 3 == 0;
        tx = centre ? 0 : (int)(esp_random() % 201 - 100) / 100.0f;
        ty = centre ? 0 : (int)(esp_random() % 201 - 100) / 160.0f;
        next_look = now + 900 + esp_random() % 2600;
    }
    if (st == FACE_LISTEN) {
        glow = 0.95f + s_level / 400.0f;                    // wide open, all attention
    } else if (st == FACE_SPEAK) {
        want_lid = 0.5f + s_level / 250.0f;
    } else if (st == FACE_IDLE) {
        glow = 0.92f + 0.08f * sinf(t * 1.6f);
        if (now > next_lid) {                               // mostly the cocky half-lidded look
            idle_lid = esp_random() % 3 ? 0.36f + (esp_random() % 16) / 100.0f : 0.85f;
            next_lid = now + 3000 + esp_random() % 5000;
        }
        want_lid = idle_lid;
    } else {
        want_lid = st == FACE_THINK ? 0.7f : 0.5f;
    }
    if (mood == 1) { want_bot = 0.2f; want_lid = fmaxf(want_lid, 0.85f); }
    if (mood == 2) { want_slant = 0.28f; want_lid = fminf(want_lid, 0.38f); }
    if (mood == 3) want_lid = fminf(want_lid, 0.1f);
    if (mood == 4) { want_lid = 1; want_zoom = 1.08f; }
    if (target_open > 1) target_open = 1;
    if (s_blink_req || (now > next_blink && st != FACE_LISTEN)) {
        s_blink_req = 0;
        blink_t0 = now;
        next_blink = now + 2200 + esp_random() % 4200;
    }
    if (blink_t0 >= 0) {
        float b = (now - blink_t0) / 180.0f;
        if (b >= 1) blink_t0 = -1;
        else target_open *= fabsf(1 - 2 * b);
        open = target_open;
    }
    lx += (tx - lx) * 0.35f;
    ly += (ty - ly) * 0.35f;
    open += (target_open - open) * 0.6f;
    static float gx, gy;
    static int skip;
    if (++skip % 4 == 0) {
        float x = 0, y = 0;
        if (motion_read(NULL, NULL)) {
            motion_tilt(&x, &y);
            gx += (x - gx) * 0.3f;
            gy += (y - gy) * 0.3f;
        }
    }
    lid += (want_lid - lid) * 0.3f;
    bot += (want_bot - bot) * 0.3f;
    slant += (want_slant - slant) * 0.3f;
    zoom += (want_zoom - zoom) * 0.3f;
    // A blink brings both lids together a little below the middle. Tilting the hand rolls the eye slightly.
    eye_t e = {.lx = fmaxf(-1, fminf(1, lx + gx * 0.2f)), .ly = fmaxf(-1, fminf(1, ly + gy * 0.1f)),
               .top = (lid + 0.12f) * open - 0.12f, .bot = (bot - 0.12f) * open + 0.12f, .slant = slant * open,
               .t = fmodf(now / 1000.0f, 6283.0f), .level = s_level / 100.0f, .glow = glow, .zoom = zoom,
               .rgb = s_rgb, .mode = (eye_mode_t)st};
    eye_draw(s_wire, s_metal, &e, all);
}

static void face_task(void *arg)
{
    int frames = 0, cam_fail = 0;
    int64_t t0 = esp_timer_get_time();
    TickType_t last = xTaskGetTickCount();
    while (true) {
        view_t v = s_state == FACE_IDLE ? s_view : VIEW_EYE;   // talking always shows the eye
        enum { VIEW_NOTICE = 9 };
        if (esp_timer_get_time() < s_notice_until) v = (view_t)VIEW_NOTICE;
        static view_t shown = VIEW_EYE;
        static bool first = true;
        bool draw = true;
        if (s_turn_want != s_turn) {                           // snaps round between two pictures
            int d = s_turn_want;
            if (bsp_display_set_rotation((bsp_display_rotation_t)d) == ESP_OK) s_turn = d;
            else s_turn_want = s_turn;
            s_script_dirty = true;
        }
        if (v == (view_t)VIEW_NOTICE) {
            memset(s_work, 0, FB_BYTES);
            text(s_work, 190, s_big, strlen(s_big) > 7 ? 6 : 8, 0x2F85);
            text(s_work, 290, s_small, 2, 0xC618);
        } else if (v == VIEW_SCRIPT) {
            draw = s_script_dirty || shown != v;
            if (draw) {
                xSemaphoreTake(s_lock, portMAX_DELAY);
                s_script_dirty = false;
                memcpy(s_work, s_script, FB_BYTES);
                xSemaphoreGive(s_lock);
            }
        } else if (v == VIEW_CAMERA) {
            draw = cam_frame(s_work) == ESP_OK;
            cam_fail = draw ? 0 : cam_fail + 1;
            if (cam_fail > 60) {
                ESP_LOGW(TAG, "camera stopped sending frames; back to the eye");
                s_view = VIEW_EYE;
                cam_fail = 0;
            }
        } else {
            eye_step(shown != v || first);
            first = false;
        }
        shown = v;
        if (draw) {
            flush(v == VIEW_EYE ? NULL : s_work);
            frames++;
        }
        int64_t now = esp_timer_get_time();
        if (now - t0 > 2000000) {
            s_fps = frames * 1000000LL / (now - t0);
            frames = 0;
            t0 = now;
        }
        if (!xTaskDelayUntil(&last, pdMS_TO_TICKS(33))) {
            vTaskDelay(1);
            last = xTaskGetTickCount();
        }
    }
}

esp_err_t face_start(void)
{
    uint32_t caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
    s_wire = heap_caps_aligned_calloc(128, 1, FB_BYTES, caps);
    s_script = heap_caps_aligned_calloc(128, 1, FB_BYTES, caps);
    s_work = heap_caps_aligned_calloc(128, 1, FB_BYTES, caps);
    s_metal = heap_caps_malloc(FB_BYTES, MALLOC_CAP_SPIRAM);
    s_done = xSemaphoreCreateBinary();
    s_lock = xSemaphoreCreateMutex();
    if (!s_wire || !s_script || !s_work || !s_metal || !s_done || !s_lock) return ESP_ERR_NO_MEM;
    eye_make_metal(s_metal);
    bsp_display_config_t cfg = BSP_DISPLAY_DEFAULT_CONFIG();
    s_turn = s_turn_want = g_set.rotation;
    cfg.rotation = (bsp_display_rotation_t)g_set.rotation;
    esp_err_t e = bsp_display_new(&cfg, &s_panel);
    if (e != ESP_OK) return e;
    esp_lcd_panel_io_callbacks_t cb = {.on_color_trans_done = on_done};
    e = esp_lcd_panel_io_register_event_callbacks(bsp_display_get_panel_io(), &cb, s_done);
    if (e != ESP_OK) return e;
    return xTaskCreatePinnedToCore(face_task, "face", 8192, NULL, 4, NULL, 1) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void face_set(face_state_t s) { s_state = s; if (s != FACE_SPEAK && s != FACE_LISTEN) s_level = 0; }
face_state_t face_get(void) { return s_state; }
void face_level(int l) { s_level = l < 0 ? 0 : l > 100 ? 100 : l; }
void face_view(view_t v) { s_view = v; }
view_t face_get_view(void) { return s_view; }
void face_color(uint8_t r, uint8_t g, uint8_t b) { s_rgb = (r << 16) | (g << 8) | b; }
void face_blink(void) { s_blink_req = 1; }
int face_fps(void) { return s_fps; }
esp_err_t face_brightness(int pct) { return bsp_display_brightness_set(pct < 5 ? 5 : pct > 100 ? 100 : pct); }

void face_look(float x, float y, int ms)
{
    s_look_x = x < -1 ? -1 : x > 1 ? 1 : x;
    s_look_y = y < -1 ? -1 : y > 1 ? 1 : y;
    s_look_until = esp_timer_get_time() / 1000 + ms;
}

void face_mood(const char *m)
{
    static const char *M[] = {"normal", "happy", "angry", "sleepy", "surprised"};
    for (int i = 0; i < 5; i++) if (!strcmp(m, M[i])) s_mood = i;
}

void face_script_push(const uint16_t *fb)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_script, fb, FB_BYTES);
    s_script_dirty = true;
    xSemaphoreGive(s_lock);
}
