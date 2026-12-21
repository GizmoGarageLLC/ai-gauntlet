// Claude Messages API over raw HTTPS (no official C SDK exists for ESP-IDF).
//
// Request:  POST https://api.anthropic.com/v1/messages
//   model claude-opus-5-5, adaptive thinking (default), effort "low" for snappy voice replies,
//   server-side refusal fallbacks enabled ("fallbacks": "default" + beta header).
// History:  the assistant's full `content` array is stored and replayed unchanged (thinking
//   blocks must be passed back as-is). When the history gets long we start a fresh
//   conversation instead of trimming the middle, so the history is never edited.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "claude.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "mbedtls/base64.h"
#include "net.h"
#include "secrets.h"

static const char *TAG = "claude";

#define CLAUDE_URL       "https://api.anthropic.com/v1/messages"
#define API_VERSION      "2026-10-21"
#define FALLBACK_BETA    "server-side-fallback-2026-07-01"
#define MAX_TURNS        12      // user+assistant pairs before auto "new conversation"
#define MAX_TOKENS       2048

static const char *SYSTEM_PROMPT =
    "You are the AI built into a wearable gauntlet worn on the user's forearm. "
    "Your replies are spoken aloud through a small speaker and shown on a 1.75 inch round screen, "
    "so answer in plain conversational sentences: no markdown, no lists, no emoji, no code blocks. "
    "Keep answers to one to three short sentences unless the user asks for more detail.";

static cJSON *s_messages;   // conversation history (array)
static int s_turns;

void claude_init(void)
{
    s_messages = cJSON_CreateArray();
    s_turns = 0;
}

void claude_reset(void)
{
    cJSON_Delete(s_messages);
    claude_init();
}

int claude_turns(void)
{
    return s_turns;
}

static cJSON *make_user_content(const char *text, const uint8_t *jpeg, size_t jpeg_len)
{
    cJSON *content = cJSON_CreateArray();
    if (jpeg && jpeg_len) {
        size_t b64_len = 0;
        mbedtls_base64_encode(NULL, 0, &b64_len, jpeg, jpeg_len);
        unsigned char *b64 = heap_caps_malloc(b64_len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (b64 && mbedtls_base64_encode(b64, b64_len + 1, &b64_len, jpeg, jpeg_len) == 0) {
            b64[b64_len] = 0;
            cJSON *img = cJSON_CreateObject();
            cJSON_AddStringToObject(img, "type", "image");
            cJSON *src = cJSON_AddObjectToObject(img, "source");
            cJSON_AddStringToObject(src, "type", "base64");
            cJSON_AddStringToObject(src, "media_type", "image/jpeg");
            cJSON_AddStringToObject(src, "data", (const char *)b64);
            cJSON_AddItemToArray(content, img);   // image before text
        }
        heap_caps_free(b64);
    }
    cJSON *t = cJSON_CreateObject();
    cJSON_AddStringToObject(t, "type", "text");
    cJSON_AddStringToObject(t, "text", (text && text[0]) ? text : "What am I looking at?");
    cJSON_AddItemToArray(content, t);
    return content;
}

char *claude_ask(const char *user_text, const uint8_t *jpeg, size_t jpeg_len, const char **err)
{
    if (err) {
        *err = NULL;
    }
    if (s_turns >= MAX_TURNS) {
        ESP_LOGI(TAG, "history full - starting a new conversation");
        claude_reset();
    }

    // append the user turn
    cJSON *umsg = cJSON_CreateObject();
    cJSON_AddStringToObject(umsg, "role", "user");
    cJSON_AddItemToObject(umsg, "content", make_user_content(user_text, jpeg, jpeg_len));
    cJSON_AddItemToArray(s_messages, umsg);

    // build the request (messages array is referenced, not copied)
    cJSON *req = cJSON_CreateObject();
    cJSON_AddStringToObject(req, "model", CLAUDE_MODEL);
    cJSON_AddNumberToObject(req, "max_tokens", MAX_TOKENS);
    cJSON_AddStringToObject(req, "system", SYSTEM_PROMPT);
    cJSON *oc = cJSON_AddObjectToObject(req, "output_config");
    cJSON_AddStringToObject(oc, "effort", "low");
    cJSON_AddStringToObject(req, "fallbacks", "default");
    cJSON_AddItemReferenceToObject(req, "messages", s_messages);
    char *body = cJSON_PrintUnformatted(req);
    cJSON_Delete(req);   // deletes only the reference, not s_messages
    if (!body) {
        if (err) *err = "out of memory";
        goto fail_pop;
    }

    http_header_t hdr[] = {
        {"x-api-key", ANTHROPIC_API_KEY},
        {"anthropic-version", API_VERSION},
        {"anthropic-beta", FALLBACK_BETA},
        {"content-type", "application/json"},
    };
    psbuf_t resp = {0};
    int status = net_https_post(CLAUDE_URL, hdr, 4, body, strlen(body), &resp, 90000);
    free(body);

    cJSON *j = resp.data ? cJSON_Parse((const char *)resp.data) : NULL;
    if (status != 200 || !j) {
        cJSON *e = j ? cJSON_GetObjectItem(cJSON_GetObjectItem(j, "error"), "message") : NULL;
        ESP_LOGE(TAG, "HTTP %d: %s", status, cJSON_IsString(e) ? e->valuestring : (resp.data ? (char *)resp.data : "(no body)"));
        if (err) {
            *err = status == 401 ? "bad Anthropic API key" : status == 429 ? "rate limited" :
                   status == 529 ? "Claude overloaded" : status < 0 ? "network error" : "Claude API error";
        }
        cJSON_Delete(j);
        psbuf_free(&resp);
        goto fail_pop;
    }
    psbuf_free(&resp);

    cJSON *stop = cJSON_GetObjectItem(j, "stop_reason");
    if (cJSON_IsString(stop) && strcmp(stop->valuestring, "refusal") == 0) {
        if (err) *err = "Claude declined that request";
        cJSON_Delete(j);
        goto fail_pop;
    }

    // gather the text blocks
    cJSON *content = cJSON_GetObjectItem(j, "content");
    size_t total = 1;
    cJSON *blk;
    cJSON_ArrayForEach(blk, content) {
        cJSON *ty = cJSON_GetObjectItem(blk, "type");
        cJSON *tx = cJSON_GetObjectItem(blk, "text");
        if (cJSON_IsString(ty) && strcmp(ty->valuestring, "text") == 0 && cJSON_IsString(tx)) {
            total += strlen(tx->valuestring) + 1;
        }
    }
    char *reply = malloc(total);
    reply[0] = 0;
    cJSON_ArrayForEach(blk, content) {
        cJSON *ty = cJSON_GetObjectItem(blk, "type");
        cJSON *tx = cJSON_GetObjectItem(blk, "text");
        if (cJSON_IsString(ty) && strcmp(ty->valuestring, "text") == 0 && cJSON_IsString(tx)) {
            if (reply[0]) strcat(reply, " ");
            strcat(reply, tx->valuestring);
        }
    }

    // store the assistant turn exactly as returned (thinking/fallback blocks included)
    cJSON *amsg = cJSON_CreateObject();
    cJSON_AddStringToObject(amsg, "role", "assistant");
    cJSON_AddItemToObject(amsg, "content", cJSON_DetachItemFromObject(j, "content"));
    cJSON_AddItemToArray(s_messages, amsg);
    s_turns++;
    cJSON_Delete(j);

    if (cJSON_IsString(stop) && strcmp(stop->valuestring, "max_tokens") == 0) {
        ESP_LOGW(TAG, "reply truncated at max_tokens");
    }
    return reply;

fail_pop:
    // remove the unanswered user turn so the history stays user/assistant alternating
    cJSON_DeleteItemFromArray(s_messages, cJSON_GetArraySize(s_messages) - 1);
    return NULL;
}
