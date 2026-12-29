// Gauntley's identity: a P-256 key made on the device at first start. The private half never
// leaves it; n8n holds the public half and checks a short-lived ES256 token on every request.
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "g.h"
#include "mbedtls/base64.h"
#include "nvs.h"
#include "psa/crypto.h"

static const char *TAG = "jwt";
static psa_key_id_t s_key;
static SemaphoreHandle_t s_lock;

static void attributes(psa_key_attributes_t *a)
{
    psa_set_key_type(a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(a, 256);
    psa_set_key_algorithm(a, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    psa_set_key_usage_flags(a, PSA_KEY_USAGE_SIGN_MESSAGE | PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_EXPORT);
}

esp_err_t jwt_start(bool new_key)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_lock || psa_crypto_init() != PSA_SUCCESS) return ESP_FAIL;
    nvs_handle_t h;
    esp_err_t e = nvs_open("gauntley", NVS_READWRITE, &h);
    if (e != ESP_OK) return e;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    attributes(&a);
    uint8_t d[32];
    size_t n = sizeof(d);
    psa_key_id_t k = 0;
    if (!new_key && nvs_get_blob(h, "jwt_key", d, &n) == ESP_OK) {
        e = n == 32 && psa_import_key(&a, d, n, &k) == PSA_SUCCESS ? ESP_OK : ESP_ERR_INVALID_STATE;
    } else {
        e = psa_generate_key(&a, &k) == PSA_SUCCESS && psa_export_key(k, d, sizeof(d), &n) == PSA_SUCCESS && n == 32
            ? nvs_set_blob(h, "jwt_key", d, n) : ESP_FAIL;
        if (e == ESP_OK) e = nvs_commit(h);
        if (e == ESP_OK) ESP_LOGI(TAG, "made a new identity key");
    }
    memset(d, 0, sizeof(d));
    if (e == ESP_OK) {
        if (s_key) psa_destroy_key(s_key);
        s_key = k;
    }
    xSemaphoreGive(s_lock);
    nvs_close(h);
    return e;
}

static size_t b64url(const void *in, size_t n, char *out, size_t cap)
{
    size_t w = 0;
    if (mbedtls_base64_encode((uint8_t *)out, cap, &w, in, n)) return 0;
    while (w && out[w - 1] == '=') w--;
    for (size_t i = 0; i < w; i++) out[i] = out[i] == '+' ? '-' : out[i] == '/' ? '_' : out[i];
    out[w] = 0;
    return w;
}

// "Bearer <token>", good for two minutes. Waits a little after a restart for the time. False if the clock isn't set yet or signing fails.
bool jwt_bearer(char *out, size_t cap)
{
    time_t now = time(NULL);
    for (int i = 0; i < 60 && now < 1700000000; i++, now = time(NULL)) vTaskDelay(pdMS_TO_TICKS(200));
    if (!s_key || cap < 400 || now < 1700000000) return false;
    char claims[128];
    int c = snprintf(claims, sizeof(claims), "{\"iss\":\"gauntley\",\"aud\":\"gauntley-agent\",\"iat\":%lld,\"exp\":%lld}",
                     (long long)now, (long long)now + 120);
    static const char head[] = "{\"alg\":\"ES256\",\"typ\":\"JWT\"}";
    strcpy(out, "Bearer ");
    char *t = out + 7;
    size_t left = cap - 7, n = b64url(head, sizeof(head) - 1, t, left);
    t[n++] = '.';
    n += b64url(claims, c, t + n, left - n);
    uint8_t sig[64];
    size_t sl = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    psa_status_t st = psa_sign_message(s_key, PSA_ALG_ECDSA(PSA_ALG_SHA_256), (uint8_t *)t, n, sig, sizeof(sig), &sl);
    xSemaphoreGive(s_lock);
    if (st != PSA_SUCCESS || sl != 64) {
        ESP_LOGE(TAG, "signing failed (%d)", (int)st);
        return false;
    }
    t[n++] = '.';
    return b64url(sig, 64, t + n, left - n) > 0;
}

void jwt_print_public(void)
{
    static const uint8_t spki[26] = {0x30, 0x59, 0x30, 0x13, 0x06, 0x07, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x02, 0x01,
                                     0x06, 0x08, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07, 0x03, 0x42, 0x00};
    uint8_t der[26 + 65];
    char b[160];
    size_t n = 0, w = 0;
    memcpy(der, spki, 26);
    if (!s_key || psa_export_public_key(s_key, der + 26, 65, &n) != PSA_SUCCESS || n != 65 ||
        mbedtls_base64_encode((uint8_t *)b, sizeof(b), &w, der, sizeof(der))) {
        printf("ERR no key\n");
        return;
    }
    printf("-----BEGIN PUBLIC KEY-----\n%.64s\n%s\n-----END PUBLIC KEY-----\nOK pubkey\n", b, b + 64);
}
