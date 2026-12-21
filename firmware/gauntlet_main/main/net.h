#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "app.h"

esp_err_t net_wifi_start(void);
bool net_wifi_wait(int timeout_ms);
bool net_wifi_connected(void);

typedef struct {
    const char *name;
    const char *value;
} http_header_t;

// POST `body` to `url`; the whole response body is collected into `out` (PSRAM).
// Returns the HTTP status code, or -1 on transport error.
int net_https_post(const char *url, const http_header_t *headers, int n_headers,
                   const void *body, size_t body_len, psbuf_t *out, int timeout_ms);

// Callback-based streaming variant: `on_data` is called for each received chunk.
// Return false from on_data to abort. Returns HTTP status, or -1.
typedef bool (*net_chunk_cb_t)(const uint8_t *data, size_t len, void *ctx);
int net_https_post_stream(const char *url, const http_header_t *headers, int n_headers,
                          const void *body, size_t body_len, net_chunk_cb_t on_data,
                          void *ctx, int timeout_ms);
