// The motion sensor: turns the picture to stay upright, and recognises gestures the person has taught.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "bsp/esp_mosaico.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "g.h"
#include "gest.h"
#include "lauxlib.h"
#include "luahid.h"

#define STEP_MS 20
#define GESTURES 12
#define FILE_NAME "/s/gestures.bin"
#define FILE_ID 0x47455331
static const char *TAG = "motion";
typedef struct { char name[24], act[700]; float loose; gmodel_t m; } gesture_t;
static gesture_t *s_g, *s_new;
static int s_n;
static SemaphoreHandle_t s_lock;
static float s_a[3], s_w[3], s_slow[3];          // accel (g), turn rate (deg/s), and accel without shaking
static volatile bool s_ok;
static volatile int64_t s_ignore;
static volatile int s_learn;                     // 0 no, 1 waiting for him to finish talking, 2 watching
static int64_t s_learn_at;
static char s_last[40] = "none";

static int64_t ms(void) { return esp_timer_get_time() / 1000; }
bool motion_read(float a[3], float w[3])
{
    for (int i = 0; i < 3; i++) { if (a) a[i] = s_a[i]; if (w) w[i] = s_w[i]; }
    return s_ok;
}
void motion_ignore(int for_ms) { s_ignore = ms() + for_ms; }   // his own buzzing is not a gesture
bool motion_learning(void) { return s_learn; }
void motion_cancel(void) { if (s_learn) { s_learn = 0; face_notice("", "", 0); } }

// ---------- which way is up. Angles run counter-clockwise as seen from the front; z points out of the screen.
static float wrap(float d) { while (d > 180) d -= 360; while (d < -180) d += 360; return d; }
static float up_angle(void) { return atan2f(s_slow[1], s_slow[0]) * 57.29578f; }
static float lean(void) { return hypotf(s_slow[0], s_slow[1]); }

void motion_tilt(float *x, float *y)             // where "down" is in the picture, 0 when lying flat
{
    float r = wrap(up_angle() - g_set.up0 - g_set.turn * face_rotation()) / 57.29578f, k = lean();
    *x = k * sinf(r);
    *y = k * cosf(r);
}

static void keep_upright(void)
{
    static int want = -1;
    static int64_t since;
    if (!g_set.spin || lean() < 0.45f || hypotf(hypotf(s_w[0], s_w[1]), s_w[2]) > 120) { want = -1; return; }
    float off = wrap(up_angle() - g_set.up0 - g_set.turn * face_rotation());
    if (fabsf(off) < 55) { want = -1; return; }  // a little past half way, so it can't flicker between two
    int q = (int)lrintf(g_set.turn * wrap(up_angle() - g_set.up0) / 90.0f) * 90;
    q = (q % 360 + 360) % 360;
    if (q != want) { want = q; since = ms(); }
    else if (ms() - since > 200) { face_rotate(q); want = -1; }
}

// ---------- gestures
static bool save(void)
{
    FILE *f = fopen(FILE_NAME, "w");
    uint32_t h[3] = {FILE_ID, sizeof(gesture_t), s_n};
    bool ok = f && fwrite(h, 1, sizeof(h), f) == sizeof(h) && fwrite(s_g, sizeof(gesture_t), s_n, f) == s_n;
    if (f && fclose(f)) ok = false;
    if (!ok) ESP_LOGE(TAG, "gestures could not be saved");
    return ok;
}
static void load(void)
{
    uint32_t h[3];
    FILE *f = fopen(FILE_NAME, "r");
    if (!f) return;
    if (fread(h, 1, sizeof(h), f) == sizeof(h) && h[0] == FILE_ID && h[1] == sizeof(gesture_t) && h[2] <= GESTURES &&
        fread(s_g, sizeof(gesture_t), h[2], f) == h[2]) s_n = h[2];
    fclose(f);
}
static int find(const char *name) { for (int i = 0; i < s_n; i++) if (!strcasecmp(s_g[i].name, name)) return i; return -1; }

static void show_step(const char *small)
{
    char big[12];
    snprintf(big, sizeof(big), "%d of %d", s_new->m.n + 1, GTAKES);
    face_notice(big, small, 30000);
}

static void learn_take(const take_t *t)
{
    gmodel_t *m = &s_new->m;
    s_learn_at = ms();
    if (m->n && gest_score(m, t) > 0.42f) {
        if (m->n == 1) m->n = 0;                 // can't tell which of the two was the odd one: start over from this
        else { sound_tone(220, 150); show_step("that looked different"); return; }
    }
    m->take[m->n++] = *t;
    sound_tone(m->n < GTAKES ? 880 : 1320, 70);
    if (m->n < GTAKES) { show_step(m->n == 1 ? "now the same again" : "again"); return; }
    gest_fit(m);
    s_learn = 0;
    char say[160];
    for (int i = 0; i < s_n; i++) {
        float d = 0;
        for (int k = 0; k < GTAKES; k++) d += gest_score(&s_g[i].m, &m->take[k]) / GTAKES;
        if (strcasecmp(s_g[i].name, s_new->name) && d < s_g[i].m.limit * s_g[i].loose) {
            face_notice("TOO ALIKE", s_g[i].name, 3000);
            snprintf(say, sizeof(say), "That's too close to your %s gesture, so I didn't keep it. Try a different movement.", s_g[i].name);
            brain_say(say);
            return;
        }
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int at = find(s_new->name);
    if (at < 0) at = s_n++;
    s_g[at] = *s_new;
    bool ok = save();
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "learned '%s', limit %.2f", s_new->name, m->limit);
    face_notice("GOT IT", s_new->name, 2000);
    snprintf(say, sizeof(say), ok ? "Got it. %s is ready." : "I learned %s, but couldn't save it, so I'll forget it when I restart.", s_new->name);
    brain_say(say);
}

static void recognise(const take_t *t)
{
    static int64_t last;
    int best = -1;
    float r1 = 9, r2 = 9;
    char act[sizeof(s_g->act)] = "";
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_n; i++) {
        float r = gest_score(&s_g[i].m, t) / (s_g[i].m.limit * s_g[i].loose);
        if (r < r1) { r2 = r1; r1 = r; best = i; } else if (r < r2) r2 = r;
    }
    if (best >= 0) snprintf(s_last, sizeof(s_last), "%s %.2f", s_g[best].name, r1);
    bool hit = best >= 0 && r1 < 1 && (r2 >= 1 || r2 - r1 > 0.15f) && ms() - last > 700;
    if (hit) strlcpy(act, s_g[best].act, sizeof(act));
    xSemaphoreGive(s_lock);
    if (best >= 0) ESP_LOGI(TAG, "movement: closest is %s (below 1 fits)%s", s_last, hit ? ", doing it" : "");
    if (!hit) return;
    last = ms();
    face_blink();
    motion_ignore(350);
    bsp_motor_set_strength(60);
    vTaskDelay(pdMS_TO_TICKS(40));
    bsp_motor_set(false);
    script_once(act);
}

static void watch(void)                          // cuts the motion stream into separate movements
{
    static float raw[GRAW + 1][GAXES], pre[6][GAXES], from[3], prev[3];
    static int n, calm, quiet_n, busy_n, pre_at;
    static bool moving, spoiled;
    float turn = hypotf(hypotf(s_w[0], s_w[1]), s_w[2]);
    float jerk = hypotf(hypotf(s_a[0] - prev[0], s_a[1] - prev[1]), s_a[2] - prev[2]);
    memcpy(prev, s_a, sizeof(prev));
    bool act = turn > 45 || jerk > 0.12f;
    if (ms() < s_ignore) { moving = false; busy_n = 0; return; }
    float now[GAXES] = {s_w[0], s_w[1], s_w[2], s_a[0], s_a[1], s_a[2]};
    if (!moving) {
        memcpy(pre[pre_at], now, sizeof(now));
        pre_at = (pre_at + 1) % 6;
        busy_n = act ? busy_n + 1 : 0;
        quiet_n = act ? 0 : quiet_n + 1;
        if (!act && quiet_n > 5) memcpy(from, s_slow, sizeof(from));     // gravity before the movement
        if (busy_n < 3) return;
        moving = true;
        spoiled = false;
        n = calm = 0;
        for (int i = 0; i < 6; i++) memcpy(raw[n++], pre[(pre_at + i) % 6], sizeof(now));
        return;
    }
    if (n < GRAW) memcpy(raw[n++], now, sizeof(now)); else spoiled = true;   // walking about, not a gesture
    calm = act ? 0 : calm + 1;
    if (calm < 14) return;
    moving = false;
    busy_n = quiet_n = 0;
    n -= 12;
    if (spoiled || n < 8) return;
    for (int i = 0; i < n; i++) for (int k = 0; k < 3; k++) raw[i][3 + k] -= from[k];
    take_t t;
    if (!gest_take(raw, n, &t)) return;
    if (s_learn == 2) learn_take(&t);
    else if (!s_learn && s_n && !brain_busy()) recognise(&t);
}

static void task(void *arg)
{
    TickType_t last = xTaskGetTickCount();
    struct bmi2_dev *dev = bsp_imu_get_handle();
    int bad = 0;
    while (true) {
        struct bmi2_sens_data d = {0};
        if (dev && bmi2_get_sensor_data(&d, dev) == BMI2_OK) {
            const float ka = 8.0f / 32768, kw = 2000.0f / 32768;
            const float a[3] = {d.acc.x * ka, d.acc.y * ka, d.acc.z * ka}, w[3] = {d.gyr.x * kw, d.gyr.y * kw, d.gyr.z * kw};
            memcpy(s_a, a, sizeof(a));
            memcpy(s_w, w, sizeof(w));
            for (int i = 0; i < 3; i++) s_slow[i] = s_ok ? s_slow[i] + (a[i] - s_slow[i]) * 0.15f : a[i];
            s_ok = true;
            bad = 0;
            if (s_learn == 1 && !brain_busy()) {                 // he has finished explaining
                s_learn = 2;
                s_learn_at = ms();
                sound_tone(660, 80);
                show_step("do the gesture");
            }
            if (s_learn == 2 && ms() - s_learn_at > 25000) {
                s_learn = 0;
                face_notice("STOPPED", "no gesture seen", 2500);
            }
            if (!s_learn) keep_upright();
            watch();
        } else if (++bad == 50) { s_ok = false; ESP_LOGW(TAG, "motion sensor not answering"); }
        if (!xTaskDelayUntil(&last, pdMS_TO_TICKS(STEP_MS))) last = xTaskGetTickCount();
    }
}

esp_err_t motion_start(void)
{
    s_g = heap_caps_calloc(GESTURES, sizeof(gesture_t), MALLOC_CAP_SPIRAM);
    s_new = heap_caps_calloc(1, sizeof(gesture_t), MALLOC_CAP_SPIRAM);
    s_lock = xSemaphoreCreateMutex();
    if (!s_g || !s_new || !s_lock) return ESP_ERR_NO_MEM;
    load();
    return xTaskCreatePinnedToCore(task, "motion", 8192, NULL, 5, NULL, 0) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void motion_describe(char *out, size_t cap)      // for his agent, so he remembers what he was taught
{
    size_t n = 0;
    *out = 0;
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_n && n < cap; i++) n += snprintf(out + n, cap - n, "%s'%s' does: %.120s", i ? "; " : "", s_g[i].name, s_g[i].act);
    xSemaphoreGive(s_lock);
}
void motion_status(void)
{
    printf("motion: %s, up at %.0f deg, lean %.2f, picture turned %d (%s, up0 %d, turn %+d); %d gestures%s, last movement: %s\n",
           s_ok ? "ok" : "no sensor", up_angle(), lean(), face_rotation(), g_set.spin ? "follows the hand" : "fixed", g_set.up0, g_set.turn,
           s_n, s_learn ? ", learning" : "", s_last);
}

// ---------- Lua: gesture.* and screen.rotate / upright / reverse
static const char *action(lua_State *l, int i)
{
    size_t n;
    const char *a = luaL_checklstring(l, i, &n);
    luaL_argcheck(l, n < sizeof(s_g->act), i, "action longer than 699 characters");
    if (luaL_loadbufferx(l, a, n, "=action", "t") != LUA_OK) lua_error(l);
    lua_pop(l, 1);
    return a;
}
static int l_learn(lua_State *l)
{
    size_t n;
    const char *name = luaL_checklstring(l, 1, &n), *a = action(l, 2);
    luaL_argcheck(l, n > 0 && n < sizeof(s_g->name), 1, "name must be 1 to 23 characters");
    if (find(name) < 0 && s_n >= GESTURES) return luaL_error(l, "already know %d gestures; forget one first", GESTURES);
    if (!s_ok) return luaL_error(l, "motion sensor not answering");
    s_learn = 0;
    script_pause(l, 2 * STEP_MS);                // the motion task is done with s_new
    memset(s_new, 0, sizeof(*s_new));
    strlcpy(s_new->name, name, sizeof(s_new->name));
    strlcpy(s_new->act, a, sizeof(s_new->act));
    s_new->loose = 1;
    s_learn = 1;
    return 0;
}
static int need(lua_State *l) { int i = find(luaL_checkstring(l, 1)); return i < 0 ? luaL_error(l, "no gesture called '%s'", lua_tostring(l, 1)) : i; }
static int l_forget(lua_State *l)
{
    bool all = !strcasecmp(luaL_checkstring(l, 1), "all") && find("all") < 0;
    int i = all ? 0 : need(l);
    char name[sizeof(s_g->name)];
    strlcpy(name, all ? "all gestures" : s_g[i].name, sizeof(name));
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (all) s_n = 0;
    else memmove(s_g + i, s_g + i + 1, sizeof(gesture_t) * (--s_n - i));
    strcpy(s_last, "none");
    bool ok = save();
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "forgot %s, %d left", name, s_n);
    if (!ok) return luaL_error(l, "forgotten for now, but it could not be saved and will be back after a restart");
    face_notice("FORGOTTEN", name, 2000);
    return 0;
}
static int l_action(lua_State *l)
{
    int i = need(l);
    const char *a = action(l, 2);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(s_g[i].act, a, sizeof(s_g[i].act));
    save();
    xSemaphoreGive(s_lock);
    return 0;
}
static int l_loose(lua_State *l)
{
    int i = need(l);
    float v = luaL_checknumber(l, 2);
    luaL_argcheck(l, v >= 0.5f && v <= 2, 2, "0.5 (strict) to 2 (loose), 1 is normal");
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_g[i].loose = v;
    save();
    xSemaphoreGive(s_lock);
    return 0;
}
static int l_list(lua_State *l)
{
    lua_createtable(l, s_n, 0);
    for (int i = 0; i < s_n; i++) {
        lua_createtable(l, 0, 3);
        lua_pushstring(l, s_g[i].name); lua_setfield(l, -2, "name");
        lua_pushstring(l, s_g[i].act); lua_setfield(l, -2, "action");
        lua_pushnumber(l, s_g[i].loose); lua_setfield(l, -2, "sensitivity");
        lua_rawseti(l, -2, i + 1);
    }
    return 1;
}
static int l_cancel(lua_State *l) { motion_cancel(); return 0; }

static void put(const char *k, int v) { char b[12]; snprintf(b, sizeof(b), "%d", v); settings_put(k, b); }
static int l_rotate(lua_State *l)                // 'auto' or 0/90/180/270; kept after a restart
{
    if (lua_type(l, 1) == LUA_TSTRING && !strcmp(lua_tostring(l, 1), "auto")) { put("spin", 1); return 0; }
    int d = luaL_checkinteger(l, 1);
    luaL_argcheck(l, d >= 0 && d < 360 && d % 90 == 0, 1, "'auto', 0, 90, 180 or 270");
    put("spin", 0);
    put("rotation", d);
    face_rotate(d);
    return 0;
}
static int l_upright(lua_State *l)               // the picture looks right as he is held now
{
    if (!s_ok || lean() < 0.45f) return luaL_error(l, "hold me upright, not lying flat");
    put("up0", (int)lrintf(wrap(roundf((up_angle() - g_set.turn * face_rotation()) / 90) * 90) + 360) % 360);
    put("spin", 1);
    return 0;
}
static int l_reverse(lua_State *l)               // for when sideways pictures come out upside down
{
    put("turn", -g_set.turn);
    return 0;
}

void luamotion_open(lua_State *l)
{
    static const luaL_Reg G[] = {{"learn", l_learn}, {"forget", l_forget}, {"action", l_action}, {"sensitivity", l_loose}, {"list", l_list}, {"cancel", l_cancel}, {0}};
    static const luaL_Reg S[] = {{"rotate", l_rotate}, {"upright", l_upright}, {"reverse", l_reverse}, {0}};
    luaL_newlib(l, G); lua_setglobal(l, "gesture");
    lua_getglobal(l, "screen");
    luaL_setfuncs(l, S, 0);
    lua_pop(l, 1);
}
