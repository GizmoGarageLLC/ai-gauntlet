// ElevenLabs: Scribe speech-to-text and streaming text-to-speech (pcm_16000, no decoder needed).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "audio.h"
#include "cJSON.h"
#include "elevenlabs.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "net.h"
#include "secrets.h"

static const char *TAG = "eleven";

#define STT_URL "https://api.elevenlabs.io/v1/speech-to-text"
#define TTS_URL_FMT "https://api.elevenlabs.io/v1/text-to-speech/%s/stream?output_format=pcm_16000"

char *eleven_transcribe(const int16_t *pcm, size_t samples)
{
    if (samples < AUDIO_RATE / 4) {  // < 250 ms: nothing said
        return NULL;
    }
    size_t wav_len = 0;
    uint8_t *wav = audio_make_wav(pcm, samples, &wav_len);
    if (!wav) {
        return NULL;
    }

    static const char *B = "----gauntletBoundary7MA4YWxk";
    char head[512];
    int hl = snprintf(head, sizeof(head),
                      "--%s\r\nContent-Disposition: form-data; name=\"model_id\"\r\n\r\n%s\r\n"
                      "--%s\r\nContent-Disposition: form-data; name=\"tag_audio_events\"\r\n\r\nfalse\r\n"
                      "--%s\r\nContent-Disposition: form-data; name=\"file\"; filename=\"speech.wav\"\r\n"
                      "Content-Type: audio/wav\r\n\r\n",
                      B, ELEVENLABS_STT_MODEL, B, B);
    char tail[64];
    int tl = snprintf(tail, sizeof(tail), "\r\n--%s--\r\n", B);

    psbuf_t body = {0};
    bool ok = psbuf_append(&body, head, hl) && psbuf_append(&body, wav, wav_len) && psbuf_append(&body, tail, tl);
    heap_caps_free(wav);
    if (!ok) {
        psbuf_free(&body);
        return NULL;
    }

    char ctype[96];
    snprintf(ctype, sizeof(ctype), "multipart/form-data; boundary=%s", B);
    http_header_t hdr[] = {
        {"xi-api-key", ELEVENLABS_API_KEY},
        {"Content-Type", ctype},
    };
    psbuf_t resp = {0};
    int status = net_https_post(STT_URL, hdr, 2, body.data, body.len, &resp, 30000);
    psbuf_free(&body);

    char *text = NULL;
    if (status == 200 && resp.data) {
        cJSON *j = cJSON_Parse((const char *)resp.data);
        cJSON *t = cJSON_GetObjectItem(j, "text");
        if (cJSON_IsString(t) && t->valuestring[0]) {
            text = strdup(t->valuestring);
        }
        cJSON_Delete(j);
    } else {
        ESP_LOGE(TAG, "STT HTTP %d: %.200s", status, resp.data ? (char *)resp.data : "");
    }
    psbuf_free(&resp);
    return text;
}

static bool tts_chunk(const uint8_t *data, size_t len, void *ctx)
{
    int *status = (int *)ctx;
    (void)status;
    audio_play_pcm_bytes(data, len);
    return true;
}

bool eleven_speak(const char *text)
{
    if (!text || !text[0]) {
        return false;
    }
    char url[160];
    snprintf(url, sizeof(url), TTS_URL_FMT, ELEVENLABS_VOICE_ID);

    cJSON *req = cJSON_CreateObject();
    cJSON_AddStringToObject(req, "text", text);
    cJSON_AddStringToObject(req, "model_id", ELEVENLABS_TTS_MODEL);
    char *body = cJSON_PrintUnformatted(req);
    cJSON_Delete(req);

    http_header_t hdr[] = {
        {"xi-api-key", ELEVENLABS_API_KEY},
        {"Content-Type", "application/json"},
        {"Accept", "audio/pcm"},
    };
    int dummy = 0;
    audio_play_begin();
    int status = net_https_post_stream(url, hdr, 3, body, strlen(body), tts_chunk, &dummy, 30000);
    audio_play_end();
    free(body);
    if (status != 200) {
        ESP_LOGE(TAG, "TTS HTTP %d", status);
        return false;
    }
    return true;
}
