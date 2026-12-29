#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "g.h"
#include "nvs.h"
#include "nvs_flash.h"

settings_t g_set;

typedef struct { const char *key; char *dst; size_t cap; const char *def; bool secret; } item_t;
static const item_t ITEMS[] = {
    {"wifi_ssid", g_set.wifi_ssid, sizeof(g_set.wifi_ssid), "", false},
    {"wifi_pass", g_set.wifi_pass, sizeof(g_set.wifi_pass), "", true},
    {"el_key", g_set.el_key, sizeof(g_set.el_key), "", true},
    {"el_voice", g_set.el_voice, sizeof(g_set.el_voice), "JBFqnCBsd6RMkjVDRZzb", false},   // "George"
    {"el_model", g_set.el_model, sizeof(g_set.el_model), "eleven_multilingual_v2", false},
    {"ask_url", g_set.ask_url, sizeof(g_set.ask_url), "", false},
    {"tz", g_set.tz, sizeof(g_set.tz), "EST5EDT,M3.2.0,M11.1.0", false},
    {"wake", g_set.wake, sizeof(g_set.wake), "gauntley,gontley,gantley,guntley,gaunley,hey gauntley,hey gontley,hey gantley,"
     "hey gaunley,hey gauntlet,hi gauntley,okay gauntley,yo gauntley", false},
    {"os", g_set.os, sizeof(g_set.os), "windows", false},
};
static const struct { const char *key; int *dst, def, min, max; } NUMS[] = {
    {"volume", &g_set.volume, 90, 0, 100}, {"rotation", &g_set.rotation, 0, 0, 270}, {"spin", &g_set.spin, 1, 0, 1},
    {"up0", &g_set.up0, 90, 0, 359}, {"turn", &g_set.turn, -1, -1, 1},
};
#define M (sizeof(NUMS) / sizeof(NUMS[0]))
#define N (sizeof(ITEMS) / sizeof(ITEMS[0]))

void settings_load(void)
{
    nvs_handle_t h = 0;
    bool ok = nvs_open("gauntley", NVS_READONLY, &h) == ESP_OK;
    for (size_t i = 0; i < N; i++) {
        size_t n = ITEMS[i].cap;
        if (!ok || nvs_get_str(h, ITEMS[i].key, ITEMS[i].dst, &n) != ESP_OK) {
            strlcpy(ITEMS[i].dst, ITEMS[i].def, ITEMS[i].cap);
        }
    }
    int32_t v;
    for (size_t i = 0; i < M; i++) *NUMS[i].dst = ok && nvs_get_i32(h, NUMS[i].key, &v) == ESP_OK ? v : NUMS[i].def;
    if (ok) nvs_close(h);
}

bool settings_put(const char *key, const char *value)
{
    nvs_handle_t h;
    if (nvs_open("gauntley", NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = false;
    for (size_t i = 0; i < N; i++) {
        if (!strcmp(key, ITEMS[i].key) && strlen(value) < ITEMS[i].cap) {
            ok = nvs_set_str(h, key, value) == ESP_OK;
            if (ok) strlcpy(ITEMS[i].dst, value, ITEMS[i].cap);
        }
    }
    char *end;
    int v = strtol(value, &end, 10);
    bool number = end != value && !*end;
    for (size_t i = 0; i < M; i++) {
        if (strcmp(key, NUMS[i].key) || !number || v < NUMS[i].min || v > NUMS[i].max) continue;
        if ((!strcmp(key, "rotation") && v % 90) || (!strcmp(key, "turn") && !v)) continue;
        ok = nvs_set_i32(h, key, v) == ESP_OK;
        *NUMS[i].dst = v;
    }
    if (ok) ok = nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

void settings_print(void)
{
    for (size_t i = 0; i < N; i++) {
        printf("  %-10s %s\n", ITEMS[i].key,
               !ITEMS[i].dst[0] ? "(not set)" : ITEMS[i].secret ? "(set)" : ITEMS[i].dst);
    }
    for (size_t i = 0; i < M; i++) printf("  %-10s %d\n", NUMS[i].key, *NUMS[i].dst);
}
