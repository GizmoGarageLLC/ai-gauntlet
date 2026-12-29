// Gauntley's hands: a sandboxed Lua VM. No file, OS or secret access; a runaway script is
// stopped by a watchdog hook, and holding the AI button at power-on skips the saved script.
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bsp/esp_mosaico.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_spiffs.h"
#include "esp_timer.h"
#include "font8x8_basic.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "g.h"
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
#include "luahid.h"

#define SAVED "/s/main.lua"
#define MEM_MAX (1024 * 1024)
#define STUCK_MS 4000

static const char *TAG = "script";
typedef struct { char type; char name[6]; int x, y; bool down; char *code; bool save; } ev_t;
static QueueHandle_t s_q;
static lua_State *L;
static uint16_t *s_fb;
static atomic_int s_pending;              // new script / stop waiting: the current one must end
#define s_kill (atomic_load(&s_pending) > 0)
static volatile bool s_running, s_own_button;   // running: a VM exists (perhaps only for script_once)
static bool s_main;                               // it has a main script
static QueueHandle_t s_onceq;
static bool s_in_once;
static int64_t s_once_end;
static char s_status[200] = "none";
static int64_t s_deadline;
static size_t s_mem;

const char *script_status(void) { return s_status; }
bool script_wants_button(void) { return s_running && s_own_button; }

// ---------- pins
static const int8_t LEFT[] = {4, 12, 13, 14, 15, 16, 17, 18, 19, 33, 34, 48, 53, 55};
static const int8_t RIGHT[] = {5, 10, 11, 38, 39, 46, 47, 58, 59};
#define PWM_N 4
static int8_t s_pwm_pin[PWM_N] = {-1, -1, -1, -1};
static uint64_t s_used;

static int pin_arg(lua_State *l)
{
    int p = luaL_checkinteger(l, 1);
    if (p == 14 || p == 39) slots_scan(false);            // module scanner drives these two
    for (size_t i = 0; i < sizeof(LEFT); i++) {
        if (LEFT[i] == p) {
            if (cam_is_open()) luaL_error(l, "GPIO%d is in use by the camera; call camera.hide() first", p);
            s_used |= 1ULL << p;
            return p;
        }
    }
    for (size_t i = 0; i < sizeof(RIGHT); i++) if (RIGHT[i] == p) { s_used |= 1ULL << p; return p; }
    return luaL_error(l, "GPIO%d is not on the headers or runs the screen, sound or memory", p);
}

static void pwm_free(int p)
{
    for (int i = 0; i < PWM_N; i++) {
        if (s_pwm_pin[i] == p) {
            ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2 + i, 0);
            s_pwm_pin[i] = -1;
        }
    }
}

static void pins_release(uint64_t mask)
{
    for (int p = 0; p < 62; p++) {
        if (mask & (1ULL << p)) {
            pwm_free(p);
            gpio_reset_pin(p);
            gpio_set_pull_mode(p, GPIO_FLOATING);
        }
    }
    s_used &= ~mask;
}

static int l_mode(lua_State *l)
{
    static const char *const M[] = {"out", "in", "pullup", "pulldown", NULL};
    int p = pin_arg(l), m = luaL_checkoption(l, 2, NULL, M);
    pwm_free(p);
    gpio_config_t c = {.pin_bit_mask = 1ULL << p, .mode = m ? GPIO_MODE_INPUT : GPIO_MODE_INPUT_OUTPUT,
                       .pull_up_en = m == 2, .pull_down_en = m == 3};
    if (gpio_config(&c) != ESP_OK) return luaL_error(l, "can't set GPIO%d", p);
    return 0;
}
static int l_write(lua_State *l)
{
    int p = pin_arg(l);
    gpio_set_level(p, lua_isboolean(l, 2) ? lua_toboolean(l, 2) : luaL_checkinteger(l, 2) != 0);
    return 0;
}
static int l_read(lua_State *l) { lua_pushinteger(l, gpio_get_level(pin_arg(l))); return 1; }
static int l_release(lua_State *l) { pins_release(1ULL << pin_arg(l)); return 0; }

static void pwm_set(lua_State *l, int p, int hz, float duty)
{
    int i = -1;
    for (int k = 0; k < PWM_N; k++) if (s_pwm_pin[k] == p) i = k;
    for (int k = 0; k < PWM_N && i < 0; k++) if (s_pwm_pin[k] < 0) i = k;
    if (i < 0) luaL_error(l, "only %d PWM pins at once", PWM_N);
    if (duty < 0) duty = 0;
    if (duty > 1) duty = 1;
    // timers 2 and 3 are ours, so two different frequencies are possible; the board uses the others
    ledc_timer_t tm = i < 2 ? LEDC_TIMER_2 : LEDC_TIMER_3;
    int bits = hz <= 1000 ? 13 : hz <= 10000 ? 11 : 9;
    ledc_timer_config_t tc = {.speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = bits, .timer_num = tm,
                              .freq_hz = hz, .clk_cfg = LEDC_AUTO_CLK};
    ledc_channel_config_t cc = {.gpio_num = p, .speed_mode = LEDC_LOW_SPEED_MODE, .channel = LEDC_CHANNEL_2 + i,
                                .timer_sel = tm, .duty = (uint32_t)(duty * ((1 << bits) - 1))};
    if (ledc_timer_config(&tc) != ESP_OK || ledc_channel_config(&cc) != ESP_OK) luaL_error(l, "PWM setup failed");
    s_pwm_pin[i] = p;
}
static int l_pwm(lua_State *l)
{
    int p = pin_arg(l), hz = luaL_checkinteger(l, 2);
    luaL_argcheck(l, hz >= 10 && hz <= 100000, 2, "10 to 100000 Hz");
    pwm_set(l, p, hz, luaL_checknumber(l, 3) / 100.0f);
    return 0;
}
static int l_servo(lua_State *l)
{
    int p = pin_arg(l);
    float d = luaL_checknumber(l, 2);
    d = d < 0 ? 0 : d > 180 ? 180 : d;
    pwm_set(l, p, 50, (500 + d * 2000 / 180) / 20000.0f);
    return 0;
}
static int l_analog(lua_State *l)
{
    static adc_oneshot_unit_handle_t U[4];
    static adc_cali_handle_t C[4];
    int p = pin_arg(l), raw = 0, mv = 0;
    adc_unit_t u;
    adc_channel_t ch;
    if (adc_oneshot_io_to_channel(p, &u, &ch) != ESP_OK || u > 3) return luaL_error(l, "GPIO%d has no analog input", p);
    pwm_free(p);
    if (!U[u]) {
        adc_oneshot_unit_init_cfg_t ic = {.unit_id = u};
        if (adc_oneshot_new_unit(&ic, &U[u]) != ESP_OK) return luaL_error(l, "analog input failed");
        adc_cali_line_fitting_config_t cc = {.unit_id = u, .atten = ADC_ATTEN_DB_0, .bitwidth = ADC_BITWIDTH_DEFAULT};
        if (adc_cali_create_scheme_line_fitting(&cc, &C[u]) != ESP_OK) C[u] = NULL;
    }
    adc_oneshot_chan_cfg_t oc = {.atten = ADC_ATTEN_DB_0, .bitwidth = ADC_BITWIDTH_DEFAULT};
    if (adc_oneshot_config_channel(U[u], ch, &oc) != ESP_OK || adc_oneshot_read(U[u], ch, &raw) != ESP_OK) return luaL_error(l, "analog read failed");
    if (!C[u] || adc_cali_chan_raw_to_voltage(C[u], ch, raw, &mv) != ESP_OK) return luaL_error(l, "analog calibration failed");
    lua_pushinteger(l, mv);
    return 1;
}

// ---------- expansion I2C bus
static i2c_master_dev_handle_t i2c_dev(lua_State *l, int addr)
{
    luaL_argcheck(l, addr >= 0x08 && addr < 0x78, 1, "address 8 to 119");
    luaL_argcheck(l, addr != BSP_SUBBOARD_EEPROM_ADDR_LEFT && addr != BSP_SUBBOARD_EEPROM_ADDR_RIGHT, 1,
                  "module ID memory is protected");
    if (cam_is_open()) luaL_error(l, "the camera is using the expansion bus");
    i2c_master_bus_handle_t b = bsp_subboard_get_i2c_bus();
    i2c_device_config_t c = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr, .scl_speed_hz = 100000};
    i2c_master_dev_handle_t d = NULL;
    if (!b || i2c_master_bus_add_device(b, &c, &d) != ESP_OK) luaL_error(l, "expansion bus not available");
    return d;
}
static int l_i2c_read(lua_State *l)
{
    int a = luaL_checkinteger(l, 1), n = luaL_checkinteger(l, 3);
    uint8_t reg = luaL_checkinteger(l, 2), b[64];
    luaL_argcheck(l, n > 0 && n <= 64, 3, "1 to 64 bytes");
    i2c_master_dev_handle_t d = i2c_dev(l, a);
    esp_err_t e = i2c_master_transmit_receive(d, &reg, 1, b, n, 100);
    i2c_master_bus_rm_device(d);
    if (e != ESP_OK) return luaL_error(l, "no answer from 0x%x", a);
    lua_createtable(l, n, 0);
    for (int i = 0; i < n; i++) { lua_pushinteger(l, b[i]); lua_rawseti(l, -2, i + 1); }
    return 1;
}
static int l_i2c_write(lua_State *l)
{
    int a = luaL_checkinteger(l, 1), n = lua_gettop(l) - 1;
    uint8_t b[64];
    luaL_argcheck(l, n > 0 && n <= 64, 2, "1 to 64 bytes");
    for (int i = 0; i < n; i++) b[i] = luaL_checkinteger(l, i + 2);
    i2c_master_dev_handle_t d = i2c_dev(l, a);
    esp_err_t e = i2c_master_transmit(d, b, n, 100);
    i2c_master_bus_rm_device(d);
    if (e != ESP_OK) return luaL_error(l, "no answer from 0x%x", a);
    return 0;
}
static int l_i2c_scan(lua_State *l)
{
    if (cam_is_open()) return luaL_error(l, "the camera is using the expansion bus");
    i2c_master_bus_handle_t b = bsp_subboard_get_i2c_bus();
    lua_newtable(l);
    int k = 0;
    for (int a = 8; b && a < 0x78; a++) if (i2c_master_probe(b, a, 20) == ESP_OK) { lua_pushinteger(l, a); lua_rawseti(l, -2, ++k); }
    return 1;
}

// ---------- drawing
static uint16_t col(lua_State *l, int i)
{
    int r = luaL_checknumber(l, i), g = luaL_checknumber(l, i + 1), b = luaL_checknumber(l, i + 2);
    r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}
static int coord(lua_State *l, int i)      // keeps huge numbers from overflowing the loops
{
    double v = luaL_checknumber(l, i);
    return v != v ? 0 : v < -2000 ? -2000 : v > 2000 ? 2000 : (int)v;
}
static inline void px(int x, int y, uint16_t c) { if ((unsigned)x < SCR && (unsigned)y < SCR) s_fb[y * SCR + x] = c; }
static void hline(int x, int y, int w, uint16_t c)
{
    if ((unsigned)y >= SCR) return;
    int e = x + w > SCR ? SCR : x + w;
    for (int i = x < 0 ? 0 : x; i < e; i++) s_fb[y * SCR + i] = c;
}
static int l_clear(lua_State *l)
{
    uint16_t c = lua_gettop(l) ? col(l, 1) : 0;
    for (int i = 0; i < SCR * SCR; i++) s_fb[i] = c;
    return 0;
}
static int l_rect(lua_State *l)
{
    int x = coord(l, 1), y = coord(l, 2), w = coord(l, 3), h = coord(l, 4);
    uint16_t c = col(l, 5);
    if (lua_isnone(l, 8) || lua_toboolean(l, 8)) for (int i = 0; i < h; i++) hline(x, y + i, w, c);
    else { hline(x, y, w, c); hline(x, y + h - 1, w, c); for (int i = 0; i < h; i++) { px(x, y + i, c); px(x + w - 1, y + i, c); } }
    return 0;
}
static int l_circle(lua_State *l)
{
    int cx = coord(l, 1), cy = coord(l, 2), r = coord(l, 3);
    uint16_t c = col(l, 4);
    bool fill = lua_isnone(l, 7) || lua_toboolean(l, 7);
    for (int y = -r; y <= r; y++) {
        int w = (int)sqrtf(r * r - y * y);
        if (fill) hline(cx - w, cy + y, 2 * w + 1, c);
        else { px(cx - w, cy + y, c); px(cx + w, cy + y, c); px(cx + y, cy - w, c); px(cx + y, cy + w, c); }
    }
    return 0;
}
static int l_line(lua_State *l)
{
    int x0 = coord(l, 1), y0 = coord(l, 2), x1 = coord(l, 3), y1 = coord(l, 4);
    uint16_t c = col(l, 5);
    int dx = abs(x1 - x0), dy = -abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy;
    while (true) {
        px(x0, y0, c); px(x0 + 1, y0, c); px(x0, y0 + 1, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
    return 0;
}
static int l_pixel(lua_State *l) { px(coord(l, 1), coord(l, 2), col(l, 3)); return 0; }
static int l_text(lua_State *l)
{
    int x = coord(l, 1), y = coord(l, 2), z = luaL_optinteger(l, 4, 3), x0 = x;
    const char *s = luaL_tolstring(l, 3, NULL);
    uint16_t c = lua_gettop(l) >= 8 ? col(l, 5) : 0xFFFF;     // tolstring pushed one value
    if (z < 1) z = 1;
    if (z > 40) z = 40;
    for (; *s; s++) {
        if (*s == '\n') { x = x0; y += 9 * z; continue; }
        const char *g = font8x8_basic[*s & 0x7F];
        for (int r = 0; r < 8; r++) for (int b = 0; b < 8; b++) if (g[r] & (1 << b))
            for (int k = 0; k < z; k++) hline(x + b * z, y + r * z + k, z, c);
        x += 8 * z;
    }
    return 0;
}
static int l_show(lua_State *l) { face_script_push(s_fb); face_view(VIEW_SCRIPT); return 0; }
static int l_eye(lua_State *l) { face_view(VIEW_EYE); return 0; }
static int l_bright(lua_State *l) { face_brightness(luaL_checkinteger(l, 1)); return 0; }

static int l_ecolor(lua_State *l) { face_color(luaL_checkinteger(l, 1), luaL_checkinteger(l, 2), luaL_checkinteger(l, 3)); return 0; }
static int l_elook(lua_State *l) { face_look(luaL_checknumber(l, 1), luaL_checknumber(l, 2), luaL_optinteger(l, 3, 2000)); return 0; }
static int l_eblink(lua_State *l) { face_blink(); return 0; }
static int l_emood(lua_State *l) { face_mood(luaL_checkstring(l, 1)); return 0; }

// ---------- everything else
static void check_stop(lua_State *l, lua_Debug *ar)
{
    int64_t t = esp_timer_get_time() / 1000;
    bool late = s_in_once && t > s_once_end;
    if (!s_kill && t <= s_deadline && !late) return;
    lua_sethook(l, check_stop, LUA_MASKCOUNT, 1);       // from here every step fails, so pcall can't hide it
    if (s_kill) luaL_error(l, "stopped");
    if (late) luaL_error(l, "a '-- once' block must finish by itself within 5 minutes");
    if (esp_timer_get_time() / 1000 > s_deadline) luaL_error(l, "ran %d s without wait() - use on_tick() or wait()", STUCK_MS / 1000);
}
static void fail(const char *m);
static void pump(lua_State *l)                           // runs what script_once() queued, inside the current script
{
    char *code;
    while (!s_in_once && !s_kill && xQueueReceive(s_onceq, &code, 0) == pdTRUE) {
        s_in_once = true;
        s_once_end = esp_timer_get_time() / 1000 + 300000;
        s_deadline = esp_timer_get_time() / 1000 + STUCK_MS;
        int top = lua_gettop(l);
        bool ok = luaL_loadbufferx(l, code, strlen(code), "=script", "t") == LUA_OK && lua_pcall(l, 0, 0, 0) == LUA_OK;
        free(code);
        s_in_once = false;
        pc_close();
        if (!s_kill) {
            if (ok) strcpy(s_status, s_main ? "running" : "none");
            else fail(lua_tostring(l, -1));              // the main script carries on
        }
        lua_settop(l, top);
        lua_sethook(l, check_stop, LUA_MASKCOUNT, 2000);
        s_deadline = esp_timer_get_time() / 1000 + STUCK_MS;
    }
}
static int l_wait(lua_State *l)
{
    int ms = luaL_checkinteger(l, 1);
    while (ms > 0) {
        int k = ms > 20 ? 20 : ms;
        vTaskDelay(pdMS_TO_TICKS(k) ? pdMS_TO_TICKS(k) : 1);
        ms -= k;
        s_deadline = esp_timer_get_time() / 1000 + STUCK_MS;
        check_stop(l, NULL);
        pump(l);
    }
    return 0;
}
void script_nap(int ms)
{
    vTaskDelay(pdMS_TO_TICKS(ms));
    s_deadline = esp_timer_get_time() / 1000 + STUCK_MS;
}
bool script_ending(void) { return s_kill; }
void script_pause(lua_State *l, int ms)
{
    script_nap(ms);
    check_stop(l, NULL);
}
void script_ration(lua_State *l)                         // a script can't run up a bill by itself
{
    static int64_t t[30];
    static int i;
    int64_t now = esp_timer_get_time();
    if (t[i] && now - t[i] < 600000000LL) luaL_error(l, "asked 30 times in 10 minutes; wait a little");
    t[i] = now;
    i = (i + 1) % 30;
}
static int l_millis(lua_State *l) { lua_pushinteger(l, esp_timer_get_time() / 1000); return 1; }
static int l_log(lua_State *l) { ESP_LOGI(TAG, "%s", luaL_tolstring(l, 1, NULL)); return 0; }
static int l_say(lua_State *l) { brain_say(luaL_checkstring(l, 1)); return 0; }
static int l_ask(lua_State *l) { const char *q = luaL_checkstring(l, 1); script_ration(l); brain_ask(q, false); return 0; }
static int l_buzz(lua_State *l)
{
    int ms = luaL_optinteger(l, 1, 150), pct = luaL_optinteger(l, 2, 80);
    ms = ms < 0 ? 0 : ms > 3000 ? 3000 : ms;
    bsp_motor_set_strength(pct < 0 ? 0 : pct > 100 ? 100 : pct);
    motion_ignore(ms + 300);
    vTaskDelay(pdMS_TO_TICKS(ms));
    bsp_motor_set(false);
    s_deadline = esp_timer_get_time() / 1000 + STUCK_MS;
    return 0;
}
static int l_beep(lua_State *l)
{
    int hz = luaL_optinteger(l, 1, 880), ms = luaL_optinteger(l, 2, 120);
    if (!brain_busy()) sound_tone(hz < 50 ? 50 : hz > 7000 ? 7000 : hz, ms < 0 ? 0 : ms > 3000 ? 3000 : ms);
    s_deadline = esp_timer_get_time() / 1000 + STUCK_MS;
    return 0;
}
static int l_volume(lua_State *l) { int v = luaL_checkinteger(l, 1); sound_volume(v < 0 ? 0 : v > 100 ? 100 : v); return 0; }
static int l_battery(lua_State *l)
{
    bsp_battery_status_t s = {0};
    if (bsp_battery_read(&s) != ESP_OK) return luaL_error(l, "battery gauge not answering");
    lua_pushinteger(l, s.state_of_charge);
    lua_pushinteger(l, s.voltage_mv);
    return 2;
}
static int l_motion(lua_State *l)
{
    float a[3];
    if (!motion_read(a, NULL)) return luaL_error(l, "motion sensor not answering");
    for (int i = 0; i < 3; i++) lua_pushnumber(l, a[i]);
    return 3;
}
static int l_cshow(lua_State *l)
{
    uint64_t left = 0;                                    // hand the left header to the camera
    for (size_t i = 0; i < sizeof(LEFT); i++) left |= 1ULL << LEFT[i];
    pins_release(s_used & left);
    esp_err_t e = cam_open();
    s_deadline = esp_timer_get_time() / 1000 + STUCK_MS;
    if (e != ESP_OK) return luaL_error(l, "no camera found in the left slot (%s)", esp_err_to_name(e));
    face_view(VIEW_CAMERA);
    return 0;
}
static int l_chide(lua_State *l) { face_view(VIEW_EYE); cam_close(); return 0; }
static int l_cask(lua_State *l) { const char *q = luaL_optstring(l, 1, "What do you see?"); script_ration(l); brain_ask(q, true); return 0; }
static int l_cpresent(lua_State *l) { lua_pushboolean(l, strstr(slots_describe(), "camera") != NULL); return 1; }

static const luaL_Reg F_SCREEN[] = {{"clear", l_clear}, {"rect", l_rect}, {"circle", l_circle}, {"line", l_line}, {"pixel", l_pixel}, {"text", l_text}, {"show", l_show}, {"eye", l_eye}, {"brightness", l_bright}, {0}};
static const luaL_Reg F_EYE[] = {{"color", l_ecolor}, {"look", l_elook}, {"blink", l_eblink}, {"mood", l_emood}, {0}};
static const luaL_Reg F_GPIO[] = {{"mode", l_mode}, {"write", l_write}, {"read", l_read}, {"pwm", l_pwm}, {"servo", l_servo}, {"analog", l_analog}, {"release", l_release}, {0}};
static const luaL_Reg F_I2C[] = {{"read", l_i2c_read}, {"write", l_i2c_write}, {"scan", l_i2c_scan}, {0}};
static const luaL_Reg F_CAM[] = {{"show", l_cshow}, {"hide", l_chide}, {"ask", l_cask}, {"present", l_cpresent}, {0}};
static const luaL_Reg F_MOTOR[] = {{"buzz", l_buzz}, {0}};
static const luaL_Reg F_SOUND[] = {{"beep", l_beep}, {"volume", l_volume}, {0}};
static const luaL_Reg F_G[] = {{"wait", l_wait}, {"millis", l_millis}, {"log", l_log}, {"print", l_log}, {"say", l_say}, {"ask", l_ask}, {"battery", l_battery}, {"motion", l_motion}, {0}};

static void *lalloc(void *ud, void *p, size_t o, size_t n)
{
    if (!p) o = 0;
    if (!n) { heap_caps_free(p); s_mem -= o; return NULL; }
    if (n > o && s_mem + n - o > MEM_MAX) return NULL;
    void *q = heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM);
    if (q) s_mem += n - o;
    return q;
}

static void fail(const char *m)
{
    snprintf(s_status, sizeof(s_status), "error: %.180s", m ? m : "?");
    ESP_LOGW(TAG, "%s", s_status);
}

static bool call(int nargs)      // function and args are on the stack
{
    s_deadline = esp_timer_get_time() / 1000 + STUCK_MS;
    lua_sethook(L, check_stop, LUA_MASKCOUNT, 2000);
    if (lua_pcall(L, nargs, 0, 0) == LUA_OK) return true;
    if (!s_kill) fail(lua_tostring(L, -1));
    lua_settop(L, 0);
    return false;
}

static void shut(void)
{
    if (L) lua_close(L);
    L = NULL;
    s_running = s_own_button = s_main = s_in_once = false;
    pc_close();
    luahid_release();
    pins_release(s_used);
    bsp_motor_set(false);
}

static int l_open(lua_State *l)                          // runs protected: out of memory can't abort()
{
    luaL_requiref(l, "_G", luaopen_base, 1);
    luaL_requiref(l, LUA_TABLIBNAME, luaopen_table, 1);
    luaL_requiref(l, LUA_STRLIBNAME, luaopen_string, 1);
    luaL_requiref(l, LUA_MATHLIBNAME, luaopen_math, 1);
    static const char *const no[] = {"dofile", "loadfile", "load", "require", "collectgarbage"};
    for (int i = 0; i < 5; i++) { lua_pushnil(l); lua_setglobal(l, no[i]); }
    // string.dump/rep: bytecode is never loadable, and rep is bounded by the memory cap
#define LIB(n, f) luaL_newlib(l, f); lua_setglobal(l, n)
    LIB("screen", F_SCREEN); LIB("eye", F_EYE); LIB("gpio", F_GPIO); LIB("i2c", F_I2C);
    LIB("camera", F_CAM); LIB("motor", F_MOTOR); LIB("sound", F_SOUND);
    lua_pushglobaltable(l);
    luaL_setfuncs(l, F_G, 0);
    luahid_open(l);
    luanet_open(l);
    luapc_open(l);
    luamotion_open(l);
    return 0;
}

static bool open_vm(void)
{
    shut();
    slots_scan(true);
    s_mem = 0;
    L = lua_newstate(lalloc, NULL, (unsigned)esp_timer_get_time());
    if (!L) { fail("out of memory"); return false; }
    lua_sethook(L, check_stop, LUA_MASKCOUNT, 2000);
    memset(s_fb, 0, SCR * SCR * 2);
    lua_pushcfunction(L, l_open);
    if (!call(0)) { shut(); return false; }
    return s_running = true;
}

static void begin(const char *code)
{
    if (!open_vm()) return;
    if (luaL_loadbufferx(L, code, strlen(code), "=script", "t") != LUA_OK) { fail(lua_tostring(L, -1)); shut(); return; }
    strcpy(s_status, "running");
    s_main = true;
    if (!call(0)) { shut(); return; }
    lua_getglobal(L, "own_button");
    s_own_button = lua_toboolean(L, -1);
    lua_settop(L, 0);
}

static void task(void *arg)
{
    TickType_t last = 0;
    ev_t e;
    while (true) {
        if (xQueueReceive(s_q, &e, s_running ? pdMS_TO_TICKS(5) : portMAX_DELAY) == pdTRUE) {
            if (e.type == 'x') {
                shut();
                char *c;
                while (xQueueReceive(s_onceq, &c, 0) == pdTRUE) free(c);
                atomic_fetch_sub(&s_pending, 1);
                strcpy(s_status, "none");
                face_view(VIEW_EYE);
            } else if (e.type == 'r') {
                face_view(VIEW_EYE);
                atomic_fetch_sub(&s_pending, 1);
                begin(e.code);
                if (s_running && e.save) {
                    FILE *f = fopen(SAVED, "w");
                    if (f) { fputs(e.code, f); fclose(f); ESP_LOGI(TAG, "saved as start-up script"); }
                }
                free(e.code);
            } else if (e.type == 'o') {
                if (s_running || open_vm()) pump(L);
            } else if (s_running) {
                lua_getglobal(L, e.type == 'b' ? "on_button" : "on_touch");
                if (!lua_isfunction(L, -1)) { lua_settop(L, 0); continue; }
                if (e.type == 'b') { lua_pushstring(L, e.name); lua_pushboolean(L, e.down); }
                else { lua_pushinteger(L, e.x); lua_pushinteger(L, e.y); lua_pushboolean(L, e.down); }
                if (!call(e.type == 'b' ? 2 : 3)) shut();
            }
        }
        if (s_running && xTaskGetTickCount() - last >= pdMS_TO_TICKS(33)) {
            last = xTaskGetTickCount();
            lua_getglobal(L, "on_tick");
            if (lua_isfunction(L, -1)) { if (!call(0)) shut(); }
            else lua_settop(L, 0);
        }
    }
}

void script_run(const char *lua, bool save)
{
    if (!strncmp(lua, "-- once", 7)) { script_once(lua); return; }
    ev_t e = {.type = 'r', .save = save, .code = strdup(lua)};
    if (!e.code) return;
    atomic_fetch_add(&s_pending, 1);                     // ends the current one at its next step
    strcpy(s_status, "starting");
    if (xQueueSend(s_q, &e, pdMS_TO_TICKS(5000)) != pdTRUE) {
        atomic_fetch_sub(&s_pending, 1);
        free(e.code);
    }
}
void script_once(const char *lua)
{
    char *c = strdup(lua);
    ev_t e = {.type = 'o'};
    if (!c) return;
    if (xQueueSend(s_onceq, &c, 0) != pdTRUE) { free(c); ESP_LOGW(TAG, "too many one-time blocks waiting"); return; }
    xQueueSend(s_q, &e, 0);                              // wakes the task when no script is running
}
void script_stop(bool forget)
{
    ev_t e = {.type = 'x'};
    atomic_fetch_add(&s_pending, 1);
    if (forget) remove(SAVED);
    if (xQueueSend(s_q, &e, pdMS_TO_TICKS(5000)) != pdTRUE) atomic_fetch_sub(&s_pending, 1);
}
void script_event_button(const char *n, bool d)
{
    ev_t e = {.type = 'b', .down = d};
    strlcpy(e.name, n, sizeof(e.name));
    if (s_running) xQueueSend(s_q, &e, 0);
}
void script_event_touch(int x, int y, bool d)
{
    ev_t e = {.type = 't', .x = x, .y = y, .down = d};
    if (s_running) xQueueSend(s_q, &e, 0);
}

esp_err_t script_start(bool safe)
{
    s_q = xQueueCreate(16, sizeof(ev_t));
    s_fb = heap_caps_calloc(1, SCR * SCR * 2, MALLOC_CAP_SPIRAM);
    s_onceq = xQueueCreate(4, sizeof(char *));
    if (!s_q || !s_fb || !s_onceq) return ESP_ERR_NO_MEM;
    esp_vfs_spiffs_conf_t c = {.base_path = "/s", .partition_label = "scripts", .max_files = 3, .format_if_mount_failed = true};
    esp_err_t fs = esp_vfs_spiffs_register(&c);
    if (xTaskCreatePinnedToCore(task, "script", 16384, NULL, 3, NULL, 0) != pdPASS) return ESP_ERR_NO_MEM;
    if (fs != ESP_OK) return fs;
    FILE *f = safe ? NULL : fopen(SAVED, "r");
    if (safe) ESP_LOGW(TAG, "safe start: saved script skipped");
    if (f) {
        buf_t b = {0};
        char t[256];
        size_t n;
        while ((n = fread(t, 1, sizeof(t), f)) > 0) buf_add(&b, t, n);
        fclose(f);
        if (b.len) script_run((char *)b.p, false);
        buf_free(&b);
    }
    return ESP_OK;
}
