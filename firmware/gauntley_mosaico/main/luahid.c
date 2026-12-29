// Lua side of the keyboard, mouse, Bluetooth and the smaller board features.
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "bsp/esp_mosaico.h"
#include "bsp/led.h"
#include "bsp/magnetometer.h"
#include "class/hid/hid.h"
#include "esp_heap_caps.h"
#include "g.h"
#include "lauxlib.h"
#include "luahid.h"

static uint8_t s_keys[8], s_btn;
static bool s_used;

static void send(lua_State *l, uint8_t id, const void *d, size_t n)
{
    script_pause(l, 0);                       // ends here if the person stopped the script
    s_used = true;
    if (!hid_send(id, d, n)) luaL_error(l, "no computer is listening (%s)", hid_describe());
}

void luahid_release(void)
{
    memset(s_keys, 0, sizeof(s_keys));
    s_btn = 0;
    if (s_used) hid_release_all();
    s_used = false;
    hid_use(LINK_AUTO);
}

static const uint8_t ASCII[128][2] = {HID_ASCII_TO_KEYCODE};
typedef struct { const char *n; uint8_t code; } name_t;
static const name_t MODS[] = {{"ctrl", 1}, {"control", 1}, {"shift", 2}, {"alt", 4}, {"option", 4}, {"win", 8}, {"gui", 8},
    {"cmd", 8}, {"meta", 8}, {"altgr", 64}, {0}};
static const name_t KEYS[] = {{"enter", 0x28}, {"return", 0x28}, {"esc", 0x29}, {"escape", 0x29}, {"backspace", 0x2A}, {"tab", 0x2B},
    {"space", 0x2C}, {"plus", 0x57}, {"capslock", 0x39}, {"printscreen", 0x46}, {"insert", 0x49}, {"home", 0x4A}, {"pageup", 0x4B},
    {"delete", 0x4C}, {"end", 0x4D}, {"pagedown", 0x4E}, {"right", 0x4F}, {"left", 0x50}, {"down", 0x51}, {"up", 0x52}, {"menu", 0x65}, {0}};
static const struct { const char *n; uint16_t code; } MEDIA[] = {{"playpause", 0xCD}, {"nexttrack", 0xB5}, {"prevtrack", 0xB6},
    {"stop", 0xB7}, {"mute", 0xE2}, {"volumeup", 0xE9}, {"volumedown", 0xEA}, {"brightnessup", 0x6F}, {"brightnessdown", 0x70}, {0}};

static int find(const name_t *t, const char *s) { for (; t->n; t++) if (!strcmp(t->n, s)) return t->code; return -1; }

static void chord(lua_State *l, const char *s, uint8_t *mod, uint8_t *key, uint16_t *media)
{
    char b[48], *save, *lone = NULL;
    strlcpy(b, s, sizeof(b));
    *mod = *key = 0;
    *media = 0;
    if (b[0] && !b[1]) lone = b;                                  // a single character such as '+' or 'A'
    for (char *t = lone ? lone : strtok_r(b, "+ ", &save); t; t = lone ? NULL : strtok_r(NULL, "+ ", &save)) {
        if (t[1]) for (char *c = t; *c; c++) *c = tolower((unsigned char)*c);
        int m = find(MODS, t), k = find(KEYS, t);
        if (m > 0) { *mod |= m; continue; }
        if (k < 0 && !t[1] && (uint8_t)t[0] < 128 && ASCII[(uint8_t)t[0]][1]) {
            k = ASCII[(uint8_t)t[0]][1];
            if (ASCII[(uint8_t)t[0]][0] && !*mod) *mod |= 2;
        }
        int f = 0;
        if (k < 0 && t[0] == 'f' && sscanf(t + 1, "%d", &f) == 1 && f >= 1 && f <= 24) k = f <= 12 ? 0x39 + f : 0x5B + f;
        for (int i = 0; k < 0 && MEDIA[i].n; i++) if (!strcmp(MEDIA[i].n, t)) { *media = MEDIA[i].code; k = 0; }
        if (k < 0) luaL_error(l, "unknown key '%s'", t);
        if (k) *key = k;
    }
}

static void hold(lua_State *l, uint8_t mod, uint8_t key, bool down)
{
    if (down) {
        s_keys[0] |= mod;
        int i = 2, slot = 0;
        for (; i < 8; i++) { if (s_keys[i] == key) break; if (!s_keys[i] && !slot) slot = i; }
        if (key && i == 8) { if (!slot) luaL_error(l, "too many keys held"); s_keys[slot] = key; }
    } else {
        s_keys[0] &= ~mod;
        for (int i = 2; i < 8; i++) if (s_keys[i] == key) s_keys[i] = 0;
    }
    send(l, HID_KEYS, s_keys, 8);
}

static int key_event(lua_State *l, bool down, bool up)
{
    uint8_t m, k;
    uint16_t c;
    chord(l, luaL_checkstring(l, 1), &m, &k, &c);
    if (c) {
        if (down) send(l, HID_MEDIA, &c, 2);
        if (down && up) script_pause(l, 30);
        c = 0;
        if (up) send(l, HID_MEDIA, &c, 2);
        return 0;
    }
    if (down) hold(l, m, k, true);
    if (down && up) script_pause(l, 30);
    if (up) hold(l, m, k, false);
    return 0;
}
static int l_press(lua_State *l) { return key_event(l, true, true); }
static int l_kdown(lua_State *l) { return key_event(l, true, false); }
static int l_kup(lua_State *l) { return key_event(l, false, true); }

static int type(lua_State *l, const char *s, int gap, int press)   // US layout; returns how many characters it couldn't type
{
    int missed = 0;
    for (const uint8_t *p = (const uint8_t *)s; *p; p++) {
        if (*p == '\r') continue;
        if (*p > 127 || !ASCII[*p][1]) { if ((*p & 0xC0) != 0x80) missed++; continue; }
        uint8_t m = ASCII[*p][0] ? 2 : 0, k = ASCII[*p][1];
        if (isalpha(*p) && hid_caps_lock()) m ^= 2;           // the computer has Caps Lock on
        hold(l, m, k, true);
        script_pause(l, press);
        hold(l, m, k, false);
        script_pause(l, gap < 0 ? 0 : gap > 1000 ? 1000 : gap);
    }
    return missed;
}
static int l_type(lua_State *l) { lua_pushinteger(l, type(l, luaL_checkstring(l, 1), luaL_optinteger(l, 2, 12), 6)); return 1; }
void luahid_type(lua_State *l, const char *s) { type(l, s, 1, 1); }
void luahid_press(lua_State *l, const char *keys)
{
    uint8_t m, k;
    uint16_t c;
    chord(l, keys, &m, &k, &c);
    hold(l, m, k, true);
    script_pause(l, 40);
    hold(l, m, k, false);
}

static void mouse(lua_State *l, int x, int y, int wheel) { int8_t r[5] = {s_btn, x, y, wheel, 0}; send(l, HID_MOUSE, r, 5); }
static int clip(int v, int m) { return v < -m ? -m : v > m ? m : v; }
static int l_move(lua_State *l)
{
    int x = clip(luaL_checknumber(l, 1), 8000), y = clip(luaL_checknumber(l, 2), 8000);
    int big = abs(x) > abs(y) ? abs(x) : abs(y), n = (big + 99) / 100;
    for (int i = 0, px = 0, py = 0; i < n; i++) {
        int tx = x * (i + 1) / n, ty = y * (i + 1) / n;
        mouse(l, tx - px, ty - py, 0);
        px = tx;
        py = ty;
    }
    return 0;
}
static int button(lua_State *l)
{
    static const char *const B[] = {"left", "right", "middle", "back", "forward", NULL};
    return 1 << luaL_checkoption(l, 1, "left", B);
}
static int l_click(lua_State *l)
{
    int b = button(l), n = clip(luaL_optinteger(l, 2, 1), 5);
    for (int i = 0; i < n; i++) {
        s_btn |= b; mouse(l, 0, 0, 0); script_pause(l, 30);
        s_btn &= ~b; mouse(l, 0, 0, 0); script_pause(l, 50);
    }
    return 0;
}
static int l_mdown(lua_State *l) { s_btn |= button(l); mouse(l, 0, 0, 0); return 0; }
static int l_mup(lua_State *l) { s_btn &= ~button(l); mouse(l, 0, 0, 0); return 0; }
static int l_scroll(lua_State *l)
{
    int n = clip(luaL_checkinteger(l, 1), 200);
    for (int i = 0; i < abs(n); i++) { mouse(l, 0, 0, n > 0 ? 1 : -1); script_pause(l, 8); }
    return 0;
}

static int l_use(lua_State *l)
{
    static const char *const U[] = {"auto", "usb", "bluetooth", NULL};
    int u = luaL_checkoption(l, 1, "auto", U);
    if (s_used) { memset(s_keys, 0, 8); s_btn = 0; hid_release_all(); }
    hid_use(u);
    return 0;
}
static int l_ready(lua_State *l) { lua_pushboolean(l, hid_usb_ready()); lua_pushboolean(l, hid_bt_ready()); return 2; }

static int check(lua_State *l, esp_err_t e) { script_pause(l, 0); return e == ESP_OK ? 0 : luaL_error(l, "Bluetooth: %s", esp_err_to_name(e)); }
static int l_pair(lua_State *l) { return check(l, hid_bt_pair()); }
static int l_forget(lua_State *l) { return check(l, hid_bt_forget()); }
static int l_scan(lua_State *l)
{
    static bt_seen_t *seen;
    if (!seen) seen = heap_caps_calloc(40, sizeof(bt_seen_t), MALLOC_CAP_SPIRAM);
    if (!seen || hid_bt_scan(seen, 40, true) < 0) return luaL_error(l, "Bluetooth scan could not start");
    int ms = clip(luaL_optinteger(l, 1, 4), 15) * 1000;
    for (int i = 0; i < ms && !script_ending(); i += 100) { script_nap(100); }
    int n = hid_bt_scan(NULL, 0, false);      // always ends the scan, also when the script is being stopped
    script_pause(l, 0);
    lua_createtable(l, n, 0);
    for (int i = 0; i < n; i++) {
        lua_createtable(l, 0, 3);
        lua_pushstring(l, seen[i].name); lua_setfield(l, -2, "name");
        lua_pushstring(l, seen[i].addr); lua_setfield(l, -2, "addr");
        lua_pushinteger(l, seen[i].rssi); lua_setfield(l, -2, "rssi");
        lua_rawseti(l, -2, i + 1);
    }
    return 1;
}

// ---------- LED, gyro, compass, clock, storage
static int l_led(lua_State *l)
{
    static esp_err_t init = ESP_ERR_INVALID_STATE;
    if (init == ESP_ERR_INVALID_STATE) init = bsp_led_init();
    if (init != ESP_OK) return luaL_error(l, "this board version has no status LED");
    bsp_led_set(lua_toboolean(l, 1));
    return 0;
}
static int l_gyro(lua_State *l)
{
    float w[3];
    if (!motion_read(NULL, w)) return luaL_error(l, "gyro not answering");
    for (int i = 0; i < 3; i++) lua_pushnumber(l, w[i]);
    return 3;
}
static int l_magnet(lua_State *l)
{
    int id = luaL_optinteger(l, 1, 1) - 1;
    static bool up[BSP_MAGNETOMETER_NUM];
    if (id < 0 || id >= BSP_MAGNETOMETER_NUM) return luaL_error(l, "magnet sensor 1 or 2");
    struct bmm150_mag_data d = {0};
    if (!up[id]) up[id] = bsp_magnetometer_init(id) == ESP_OK;
    if (!up[id] || bsp_magnetometer_read(id, &d) != ESP_OK) return luaL_error(l, "magnet sensor %d not answering", id + 1);
    lua_pushnumber(l, d.x); lua_pushnumber(l, d.y); lua_pushnumber(l, d.z);
    return 3;
}
static int l_words(lua_State *l)               // no argument: returns them; "" switches the wake word off
{
    if (!lua_isnoneornil(l, 1)) {
        if (!settings_put("wake", luaL_checkstring(l, 1))) return luaL_error(l, "wake words: at most 239 characters");
        wake_reload();
    }
    lua_pushstring(l, g_set.wake);
    return 1;
}
static int l_clock(lua_State *l)
{
    time_t t = time(NULL);
    struct tm m;
    if (t < 1700000000) return luaL_error(l, "the clock isn't set yet");
    localtime_r(&t, &m);
    const int v[] = {m.tm_year + 1900, m.tm_mon + 1, m.tm_mday, m.tm_hour, m.tm_min, m.tm_sec, m.tm_wday};
    for (int i = 0; i < 7; i++) lua_pushinteger(l, v[i]);
    return 7;
}
static const char *slot(lua_State *l, char *path)
{
    size_t n;
    const char *k = luaL_checklstring(l, 1, &n);
    for (size_t i = 0; i < n; i++) if (!isalnum((unsigned char)k[i]) && k[i] != '_') n = 0;
    if (!n || n > 16) luaL_error(l, "a store name is 1 to 16 letters, digits or _");
    sprintf(path, "/s/k_%s", k);
    return path;
}
static int l_set(lua_State *l)
{
    char p[32];
    slot(l, p);
    if (lua_isnoneornil(l, 2)) { remove(p); return 0; }
    size_t n;
    const char *v = luaL_checklstring(l, 2, &n);
    if (n > 4000) return luaL_error(l, "too long to store");
    FILE *f = fopen(p, "w");
    bool ok = f && fwrite(v, 1, n, f) == n;
    if (f && fclose(f)) ok = false;
    return ok ? 0 : luaL_error(l, "storage is full");
}
static int l_get(lua_State *l)
{
    char p[32];
    luaL_Buffer b;
    char *d = luaL_buffinitsize(l, &b, 4000);
    FILE *f = fopen(slot(l, p), "r");
    if (!f) { lua_pushnil(l); return 1; }
    size_t n = fread(d, 1, 4000, f);
    fclose(f);
    luaL_pushresultsize(&b, n);
    return 1;
}

void luahid_open(lua_State *l)
{
    static const luaL_Reg K[] = {{"type", l_type}, {"press", l_press}, {"down", l_kdown}, {"up", l_kup}, {0}};
    static const luaL_Reg M[] = {{"move", l_move}, {"click", l_click}, {"down", l_mdown}, {"up", l_mup}, {"scroll", l_scroll}, {0}};
    static const luaL_Reg H[] = {{"use", l_use}, {"ready", l_ready}, {0}};
    static const luaL_Reg B[] = {{"pair", l_pair}, {"forget", l_forget}, {"scan", l_scan}, {0}};
    static const luaL_Reg S[] = {{"set", l_set}, {"get", l_get}, {0}};
    static const luaL_Reg W[] = {{"words", l_words}, {0}};
    luaL_newlib(l, W); lua_setglobal(l, "wake");
    static const luaL_Reg G[] = {{"led", l_led}, {"gyro", l_gyro}, {"magnet", l_magnet}, {"clock", l_clock}, {0}};
    luaL_newlib(l, K); lua_setglobal(l, "keyboard");
    luaL_newlib(l, M); lua_setglobal(l, "mouse");
    luaL_newlib(l, H); lua_setglobal(l, "computer");
    luaL_newlib(l, B); lua_setglobal(l, "bluetooth");
    luaL_newlib(l, S); lua_setglobal(l, "store");
    lua_pushglobaltable(l);
    luaL_setfuncs(l, G, 0);
    lua_pop(l, 1);
}
