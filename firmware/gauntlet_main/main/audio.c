// Microphone capture (ES7210 dual mic) and speaker playback (ES8311 + NS4150B amp)
// through the Waveshare BSP's esp_codec_dev handles.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "audio.h"
#include "bsp/esp-bsp.h"
#include "esp_codec_dev.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "audio";

static esp_codec_dev_handle_t s_spk;
static esp_codec_dev_handle_t s_mic;
static int16_t *s_rec;                 // mono capture buffer (PSRAM)
static size_t s_rec_samples;
static const size_t s_rec_max = AUDIO_RATE * AUDIO_MAX_SECONDS;
static volatile bool s_recording;
static SemaphoreHandle_t s_rec_done;
static uint8_t s_carry;                // odd byte carried between playback chunks
static bool s_has_carry;

#define CH 2   // the codecs run 2-channel; we down/up-mix to mono

esp_err_t audio_init(void)
{
    s_spk = bsp_audio_codec_speaker_init();
    s_mic = bsp_audio_codec_microphone_init();
    if (!s_spk || !s_mic) {
        ESP_LOGE(TAG, "codec init failed");
        return ESP_FAIL;
    }
    esp_codec_dev_sample_info_t fs = {
        .sample_rate = AUDIO_RATE,
        .channel = CH,
        .bits_per_sample = 16,
    };
    ESP_ERROR_CHECK(esp_codec_dev_open(s_spk, &fs));
    ESP_ERROR_CHECK(esp_codec_dev_open(s_mic, &fs));
    esp_codec_dev_set_in_gain(s_mic, 30.0f);
    esp_codec_dev_set_out_vol(s_spk, 75);

    s_rec = heap_caps_malloc(s_rec_max * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_rec_done = xSemaphoreCreateBinary();
    return s_rec ? ESP_OK : ESP_ERR_NO_MEM;
}

static void record_task(void *arg)
{
    const size_t frames = 512;
    int16_t *chunk = heap_caps_malloc(frames * CH * sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    while (s_recording && s_rec_samples < s_rec_max) {
        if (esp_codec_dev_read(s_mic, chunk, frames * CH * sizeof(int16_t)) != ESP_CODEC_DEV_OK) {
            break;
        }
        for (size_t i = 0; i < frames && s_rec_samples < s_rec_max; i++) {
            // average the two microphones
            int32_t m = ((int32_t)chunk[i * CH] + chunk[i * CH + 1]) / 2;
            s_rec[s_rec_samples++] = (int16_t)m;
        }
    }
    free(chunk);
    xSemaphoreGive(s_rec_done);
    vTaskDelete(NULL);
}

void audio_record_start(void)
{
    if (s_recording) {
        return;
    }
    s_rec_samples = 0;
    s_recording = true;
    xTaskCreatePinnedToCore(record_task, "rec", 4096, NULL, 6, NULL, 1);
}

const int16_t *audio_record_stop(size_t *samples)
{
    if (s_recording) {
        s_recording = false;
        xSemaphoreTake(s_rec_done, pdMS_TO_TICKS(1000));
    }
    *samples = s_rec_samples;
    return s_rec;
}

static void put_le32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void put_le16(uint8_t *p, uint16_t v) { p[0] = v; p[1] = v >> 8; }

uint8_t *audio_make_wav(const int16_t *pcm, size_t samples, size_t *out_len)
{
    size_t data_len = samples * 2;
    uint8_t *w = heap_caps_malloc(44 + data_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!w) {
        return NULL;
    }
    memcpy(w, "RIFF", 4);
    put_le32(w + 4, 36 + data_len);
    memcpy(w + 8, "WAVEfmt ", 8);
    put_le32(w + 16, 16);
    put_le16(w + 20, 1);              // PCM
    put_le16(w + 22, 1);              // mono
    put_le32(w + 24, AUDIO_RATE);
    put_le32(w + 28, AUDIO_RATE * 2);
    put_le16(w + 32, 2);
    put_le16(w + 34, 16);
    memcpy(w + 36, "data", 4);
    put_le32(w + 40, data_len);
    memcpy(w + 44, pcm, data_len);
    *out_len = 44 + data_len;
    return w;
}

void audio_play_begin(void)
{
    s_has_carry = false;
}

static void play_mono_samples(const int16_t *mono, size_t n)
{
    int16_t st[256 * CH];
    while (n > 0) {
        size_t k = n > 256 ? 256 : n;
        for (size_t i = 0; i < k; i++) {
            st[i * CH] = mono[i];
            st[i * CH + 1] = mono[i];
        }
        esp_codec_dev_write(s_spk, st, k * CH * sizeof(int16_t));
        mono += k;
        n -= k;
    }
}

void audio_play_pcm_bytes(const uint8_t *data, size_t len)
{
    if (len == 0) {
        return;
    }
    if (s_has_carry) {
        uint8_t two[2] = {s_carry, data[0]};
        int16_t s;
        memcpy(&s, two, 2);
        play_mono_samples(&s, 1);
        data++;
        len--;
        s_has_carry = false;
    }
    size_t n = len / 2;
    // data may be unaligned; copy through a small aligned buffer
    int16_t tmp[512];
    size_t off = 0;
    while (off < n) {
        size_t k = (n - off) > 512 ? 512 : (n - off);
        memcpy(tmp, data + off * 2, k * 2);
        play_mono_samples(tmp, k);
        off += k;
    }
    if (len & 1) {
        s_carry = data[len - 1];
        s_has_carry = true;
    }
}

void audio_play_end(void)
{
    // flush the DMA with a little silence so the last syllable is not clipped
    int16_t z[256] = {0};
    for (int i = 0; i < 8; i++) {
        play_mono_samples(z, 256);
    }
}

void audio_beep(int freq_hz, int ms)
{
    size_t n = (size_t)AUDIO_RATE * ms / 1000;
    int16_t buf[256];
    size_t done = 0;
    while (done < n) {
        size_t k = (n - done) > 256 ? 256 : (n - done);
        for (size_t i = 0; i < k; i++) {
            buf[i] = (int16_t)(6000 * sinf(2.0f * (float)M_PI * freq_hz * (float)(done + i) / AUDIO_RATE));
        }
        play_mono_samples(buf, k);
        done += k;
    }
}
