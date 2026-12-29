#include <math.h>
#include <string.h>
#include "bsp/esp_mosaico.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "g.h"

#define CHUNK 320      // 20 ms

static const char *TAG = "sound";
static esp_codec_dev_handle_t s_mic, s_spk;
static SemaphoreHandle_t s_play, s_ear;
static volatile int s_level;
static uint8_t s_odd;
static bool s_has_odd;

static int loudness(const int16_t *p, int n, int full)
{
    int64_t sum = 0;
    for (int i = 0; i < n; i++) sum += (int64_t)p[i] * p[i];
    return n ? (int)(sqrtf((float)sum / n) * 100 / full) : 0;
}

esp_err_t sound_start(void)
{
    s_play = xSemaphoreCreateRecursiveMutex();
    s_ear = xSemaphoreCreateMutex();
    s_mic = bsp_audio_codec_microphone_init();
    s_spk = bsp_audio_codec_speaker_init();
    if (!s_mic || !s_spk || !s_play) return ESP_FAIL;
    esp_codec_dev_sample_info_t fs = {.sample_rate = RATE, .bits_per_sample = 16, .channel = 2};
    if (esp_codec_dev_open(s_mic, &fs) != ESP_CODEC_DEV_OK || esp_codec_dev_open(s_spk, &fs) != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "codec open failed");
        return ESP_FAIL;
    }
    esp_codec_dev_set_in_gain(s_mic, 30.0f);
    sound_volume(g_set.volume);
    return ESP_OK;
}

void sound_volume(int pct) { if (s_spk) esp_codec_dev_set_out_vol(s_spk, pct); }

int sound_level(void) { return s_level; }

static int rms(const int16_t *p, int n) { return loudness(p, n, 100); }

int sound_listen(int16_t *pcm, int n)
{
    if (!s_mic) return -1;
    static int16_t st[CHUNK * 2];                  // only the wake word task comes here
    int got = 0;
    xSemaphoreTake(s_ear, portMAX_DELAY);
    while (got < n) {
        int k = n - got < CHUNK ? n - got : CHUNK;
        if (esp_codec_dev_read(s_mic, st, k * 4) != ESP_CODEC_DEV_OK) break;
        for (int i = 0; i < k; i++) pcm[got + i] = st[2 * i];
        got += k;
    }
    xSemaphoreGive(s_ear);
    return got == n ? rms(pcm, n) : -1;
}

int sound_record(int16_t *pcm, int max, bool (*keep_going)(void), bool fresh)
{
    if (!s_mic) return 0;
    int16_t st[CHUNK * 2];
    int n = 0, skip = fresh ? 0 : 5;                       // drop 100 ms of stale audio
    s_level = 0;
    xSemaphoreTake(s_ear, portMAX_DELAY);
    while (n + CHUNK <= max && keep_going()) {
        if (esp_codec_dev_read(s_mic, st, sizeof(st)) != ESP_CODEC_DEV_OK) break;
        if (skip) { skip--; continue; }
        for (int i = 0; i < CHUNK; i++) pcm[n + i] = st[2 * i];
        s_level = rms(pcm + n, CHUNK);
        face_level(loudness(pcm + n, CHUNK, 6000));
        n += CHUNK;
    }
    xSemaphoreGive(s_ear);
    return n;
}

static void play_samples(const int16_t *m, int n)
{
    static int64_t s_deaf_until;
    int16_t st[CHUNK * 2];
    if (esp_timer_get_time() < s_deaf_until) return;
    while (n > 0) {
        int k = n < CHUNK ? n : CHUNK;
        for (int i = 0; i < k; i++) st[2 * i] = st[2 * i + 1] = m[i];
        face_level(loudness(m, k, 9000));
        if (esp_codec_dev_write(s_spk, st, k * 4) != ESP_CODEC_DEV_OK) {   // each failure waits; don't do that for every block
            ESP_LOGE(TAG, "speaker not taking sound");
            s_deaf_until = esp_timer_get_time() + 3000000;
            return;
        }
        m += k;
        n -= k;
    }
}

void sound_play(const uint8_t *d, size_t len)  // network chunks can split a sample
{
    if (!s_spk) return;
    xSemaphoreTakeRecursive(s_play, portMAX_DELAY);
    int16_t tmp[256];
    if (s_has_odd && len) {
        tmp[0] = (int16_t)(s_odd | (d[0] << 8));
        play_samples(tmp, 1);
        d++;
        len--;
        s_has_odd = false;
    }
    while (len >= 2) {
        size_t k = len / 2 > 256 ? 256 : len / 2;
        memcpy(tmp, d, k * 2);
        play_samples(tmp, k);
        d += k * 2;
        len -= k * 2;
    }
    if (len) { s_odd = d[0]; s_has_odd = true; }
    xSemaphoreGiveRecursive(s_play);
}

void sound_play_end(void)
{
    static const int16_t quiet[CHUNK];
    if (!s_spk) return;
    s_has_odd = false;
    for (int i = 0; i < 6; i++) play_samples(quiet, CHUNK);
}

void sound_tone(int hz, int ms)
{
    if (!s_spk) return;
    xSemaphoreTakeRecursive(s_play, portMAX_DELAY);
    int16_t b[160];
    int total = RATE * ms / 1000;
    for (int n = 0; n < total; n += 160) {
        for (int i = 0; i < 160; i++) b[i] = ((n + i) * hz * 2 / RATE) & 1 ? 3500 : -3500;  // square wave, of course
        play_samples(b, 160);
    }
    xSemaphoreGiveRecursive(s_play);
}
