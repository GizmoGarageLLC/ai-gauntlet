// Always-on wake word, recognised on the device: nothing heard here leaves Gauntley. Only after the
// wake word (or the AI button) is a question recorded and sent for transcription.
#include <ctype.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mn_iface.h"
#include "esp_mn_models.h"
#include "esp_mn_speech_commands.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "g.h"
#include "model_path.h"

static const char *TAG = "wake";
static int16_t *s_ring;                       // the last moments, so "Gauntley, what time is it" is not cut off
static int s_at, s_have;
static volatile bool s_reload = true, s_on;
static volatile int s_noise = 150;            // how loud this room is when nobody talks
static char s_status[48] = "off";

int wake_noise(void) { return s_noise; }
void wake_reload(void) { s_reload = true; }
const char *wake_describe(void) { return s_status; }

int wake_take_recent(int16_t *out, int max)   // oldest first
{
    int n = s_have < max ? s_have : max, from = (s_at - n + WAKE_KEEP) % WAKE_KEEP;
    for (int i = 0; i < n; i++) out[i] = s_ring[(from + i) % WAKE_KEEP];
    s_have = 0;
    return n;
}

// The model's own sound alphabet for the words we know; any other phrase is guessed from its spelling.
static bool sounds(const char *phrase, char *out, size_t cap)
{
    static const char *const W[][2] = {{"gauntley", "GeNTLm"}, {"gontley", "GnNTLm"}, {"gantley", "GaNTLm"}, {"guntley", "GcNTLm"},
        {"gaunley", "GeNLm"}, {"gauntlet", "GeNTLcT"}, {"hey", "hd"}, {"hi", "hi"}, {"okay", "bKd"}, {"yo", "Yb"}};
    char b[64], *save;
    strlcpy(b, phrase, sizeof(b));
    *out = 0;
    for (char *w = strtok_r(b, " ", &save); w; w = strtok_r(NULL, " ", &save)) {
        size_t i = 0;
        while (i < sizeof(W) / sizeof(W[0]) && strcmp(W[i][0], w)) i++;
        if (i == sizeof(W) / sizeof(W[0])) return false;
        if (*out) strlcat(out, " ", cap);
        strlcat(out, W[i][1], cap);
    }
    return *out;
}

static void load_words(void)
{
    char b[sizeof(g_set.wake)], *save;
    strlcpy(b, g_set.wake, sizeof(b));
    int n = 0;
    esp_mn_commands_clear();
    for (char *w = strtok_r(b, ",", &save); w; w = strtok_r(NULL, ",", &save)) {
        while (*w == ' ') w++;
        bool ok = strlen(w) > 3;
        for (char *c = w; *c; c++) { *c = tolower((unsigned char)*c); if (!isalpha((unsigned char)*c) && *c != ' ' && *c != '\'') ok = false; }
        char ph[64];
        if (ok && (sounds(w, ph, sizeof(ph)) ? esp_mn_commands_phoneme_add(n + 1, w, ph) : esp_mn_commands_add(n + 1, w)) == ESP_OK) n++;
        else ESP_LOGW(TAG, "can't listen for '%s'", w);
    }
    if (n) {
        esp_mn_error_t *bad = esp_mn_commands_update();
        for (int i = 0; bad && i < bad->num; i++) ESP_LOGW(TAG, "can't listen for '%s'", bad->phrases[i]->string);
        if (bad) n -= bad->num;
    }
    s_on = n > 0;
    snprintf(s_status, sizeof(s_status), s_on ? "listening for %d phrases" : "off", n);
    ESP_LOGI(TAG, "%s", s_status);
}

static srmodel_list_t *s_models;
void wake_map_model(void) { s_models = esp_srmodel_init("model"); }

static void task(void *arg)
{
    srmodel_list_t *models = s_models;
    char *name = models ? esp_srmodel_filter(models, ESP_MN_PREFIX, ESP_MN_ENGLISH) : NULL;
    esp_mn_iface_t *mn = name ? esp_mn_handle_from_name(name) : NULL;
    model_iface_data_t *m = mn ? mn->create(name, 6000) : NULL;
    int n = m ? mn->get_samp_chunksize(m) : 0;
    int16_t *b = n ? heap_caps_malloc(n * 2, MALLOC_CAP_INTERNAL) : NULL;
    s_ring = heap_caps_calloc(WAKE_KEEP, 2, MALLOC_CAP_SPIRAM);
    if (!b || !s_ring) {
        strcpy(s_status, "model missing");
        ESP_LOGE(TAG, "speech model not available");
        vTaskDelete(NULL);
        return;
    }
    esp_mn_commands_alloc(mn, m);
    bool stale = true;
    while (true) {
        if (s_reload) { s_reload = false; load_words(); stale = true; }
        if (!s_on || brain_busy()) { stale = true; vTaskDelay(pdMS_TO_TICKS(50)); continue; }
        if (stale) { mn->clean(m); s_have = 0; stale = false; }
        int loud = sound_listen(b, n);
        if (loud < 0) { vTaskDelay(pdMS_TO_TICKS(50)); continue; }
        s_noise += loud < s_noise ? (loud - s_noise) / 8 : loud < s_noise * 3 ? (loud - s_noise) / 64 + 1 : 1;
        for (int i = 0; i < n; i++) { s_ring[s_at] = b[i]; s_at = (s_at + 1) % WAKE_KEEP; }
        s_have = s_have + n > WAKE_KEEP ? WAKE_KEEP : s_have + n;
        esp_mn_state_t st = mn->detect(m, b);
        if (st == ESP_MN_STATE_TIMEOUT) mn->clean(m);
        if (st == ESP_MN_STATE_DETECTED) {
            esp_mn_results_t *r = mn->get_results(m);
            float p = r && r->num ? r->prob[0] : 0;
            ESP_LOGI(TAG, "heard '%s' (%.2f)", r ? r->string : "", p);
            bool greeted = r && strchr(r->string, ' ');   // a lone word needs to be clearer
            if (p >= (greeted ? 0.25f : 0.40f) && !brain_busy()) brain_wake();
            stale = true;
            vTaskDelay(pdMS_TO_TICKS(60));
        }
    }
}

esp_err_t wake_start(void)
{
    return xTaskCreatePinnedToCore(task, "wake", 10240, NULL, 4, NULL, 0) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
