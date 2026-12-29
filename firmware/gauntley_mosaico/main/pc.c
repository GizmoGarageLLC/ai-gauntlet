// Runs a command on whatever computer Gauntley is a keyboard for, and gets the output (or a screenshot) back.
// Nothing is installed there: he types one visible line into a terminal, and curl, which Windows, macOS and
// Linux come with, sends the result to him over Wi-Fi. He only listens while waiting for that one answer, the
// address holds a one-time token, and the line pins his key, so nobody on the network can read or fake it.
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_https_server.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "g.h"
#include "lauxlib.h"
#include "luahid.h"
#include "mbedtls/base64.h"
#include "mbedtls/pk.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"

#define BIG (900 * 1024)
static const char *TAG = "computer";
static uint8_t s_crt[700], s_key[300];
static int s_crt_n, s_key_n;
static char s_pin[48], s_url[20];
static httpd_handle_t s_web;
static uint8_t *s_buf;
static volatile size_t s_len;
static volatile int s_state;                     // 0 idle, 1 waiting, 2 receiving, 3 complete, 4 broken off

static esp_err_t identity(void)                  // a fresh key and certificate each time he starts
{
    if (s_crt_n) return ESP_OK;
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&a, 256);
    psa_set_key_algorithm(&a, PSA_ALG_ECDSA(PSA_ALG_ANY_HASH));
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_SIGN_MESSAGE | PSA_KEY_USAGE_EXPORT);
    psa_key_id_t id = 0;
    mbedtls_pk_context pk;
    mbedtls_x509write_cert w;
    mbedtls_pk_init(&pk);
    mbedtls_x509write_crt_init(&w);
    uint8_t spki[128], hash[32], serial[8];
    size_t n = 0;
    int kn = 0, cn = 0, pn = 0;
    esp_fill_random(serial, sizeof(serial));
    serial[0] = (serial[0] & 0x7F) | 1;
    bool ok = psa_crypto_init() == PSA_SUCCESS && psa_generate_key(&a, &id) == PSA_SUCCESS && !mbedtls_pk_copy_from_psa(id, &pk);
    if (ok) {
        mbedtls_x509write_crt_set_version(&w, MBEDTLS_X509_CRT_VERSION_3);
        mbedtls_x509write_crt_set_md_alg(&w, MBEDTLS_MD_SHA256);
        mbedtls_x509write_crt_set_subject_key(&w, &pk);
        mbedtls_x509write_crt_set_issuer_key(&w, &pk);
        ok = !mbedtls_x509write_crt_set_subject_name(&w, "CN=Gauntley") && !mbedtls_x509write_crt_set_issuer_name(&w, "CN=Gauntley") &&
             !mbedtls_x509write_crt_set_serial_raw(&w, serial, sizeof(serial)) &&
             !mbedtls_x509write_crt_set_validity(&w, "20250101000000", "20491231235959");
    }
    if (ok) {                                    // these write to the end of the buffer
        cn = mbedtls_x509write_crt_der(&w, s_crt, sizeof(s_crt));
        kn = mbedtls_pk_write_key_der(&pk, s_key, sizeof(s_key));
        pn = mbedtls_pk_write_pubkey_der(&pk, spki, sizeof(spki));
        ok = cn > 0 && kn > 0 && pn > 0 &&
             psa_hash_compute(PSA_ALG_SHA_256, spki + sizeof(spki) - pn, pn, hash, sizeof(hash), &n) == PSA_SUCCESS &&
             !mbedtls_base64_encode((uint8_t *)s_pin, sizeof(s_pin), &n, hash, sizeof(hash));
    }
    if (ok) {
        memmove(s_crt, s_crt + sizeof(s_crt) - cn, cn);
        memmove(s_key, s_key + sizeof(s_key) - kn, kn);
        s_key_n = kn;
        s_crt_n = cn;
    } else ESP_LOGE(TAG, "certificate failed (%d %d %d)", cn, kn, pn);
    mbedtls_x509write_crt_free(&w);
    mbedtls_pk_free(&pk);
    if (id) psa_destroy_key(id);
    return ok ? ESP_OK : ESP_FAIL;
}

static esp_err_t on_post(httpd_req_t *r)
{
    if (s_state != 1 || strcmp(r->uri, s_url)) { httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "no"); return ESP_FAIL; }
    if (r->content_len > BIG) { s_state = 4; httpd_resp_send_err(r, HTTPD_413_CONTENT_TOO_LARGE, "too big"); return ESP_FAIL; }
    s_state = 2;
    size_t n = 0;
    int idle = 0;
    while (n < r->content_len && s_state == 2) {
        int k = httpd_req_recv(r, (char *)s_buf + n, r->content_len - n > 8192 ? 8192 : r->content_len - n);
        if (k == HTTPD_SOCK_ERR_TIMEOUT && ++idle < 3) continue;
        if (k <= 0) { if (s_state == 2) s_state = 4; return ESP_FAIL; }
        n += k;
        s_len = n;
    }
    if (s_state != 2) return ESP_FAIL;
    httpd_resp_send(r, NULL, 0);
    s_state = 3;
    return ESP_OK;
}

void pc_close(void)
{
    s_state = 0;
    if (s_web) httpd_ssl_stop(s_web);            // waits until a transfer in progress has noticed s_state
    s_web = NULL;
    heap_caps_free(s_buf);
    s_buf = NULL;
}

static const char *open_door(void)
{
    pc_close();
    if (!net_up()) return "I have no Wi-Fi, so nothing can be sent back";
    if (identity() != ESP_OK) return "could not make a certificate";
    s_buf = heap_caps_malloc(BIG + 1, MALLOC_CAP_SPIRAM);
    if (!s_buf) return "out of memory";
    snprintf(s_url, sizeof(s_url), "/%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
    httpd_ssl_config_t c = HTTPD_SSL_CONFIG_DEFAULT();
    c.servercert = s_crt;
    c.servercert_len = s_crt_n;
    c.prvtkey_pem = s_key;
    c.prvtkey_len = s_key_n;
    c.httpd.max_open_sockets = 2;
    c.httpd.lru_purge_enable = true;
    c.httpd.uri_match_fn = httpd_uri_match_wildcard;
    c.httpd.core_id = 0;
    static const httpd_uri_t u = {.uri = "/*", .method = HTTP_POST, .handler = on_post};
    s_len = 0;
    if (httpd_ssl_start(&s_web, &c) != ESP_OK) { s_web = NULL; pc_close(); return "could not start receiving"; }
    httpd_register_uri_handler(s_web, &u);
    s_state = 1;
    return NULL;
}

enum { WINDOWS, MAC, LINUX };
static int os(void) { return !strcmp(g_set.os, "mac") ? MAC : !strcmp(g_set.os, "linux") ? LINUX : WINDOWS; }

static void terminal(lua_State *l)               // opens a new one
{
    if (os() == WINDOWS) {
        luahid_press(l, "win+r");
        script_pause(l, 700);
        luahid_type(l, "powershell -NoP -NoL\n");
        script_pause(l, 2500);
    } else if (os() == MAC) {
        luahid_press(l, "cmd+space");
        script_pause(l, 700);
        luahid_type(l, "Terminal");
        script_pause(l, 600);
        luahid_press(l, "enter");
        script_pause(l, 2000);
        luahid_press(l, "cmd+n");
        script_pause(l, 1200);
    } else {
        luahid_press(l, "ctrl+alt+t");
        script_pause(l, 2000);
    }
}

static void add(buf_t *b, const char *s) { buf_add(b, s, strlen(s)); }
static void add_curl(buf_t *b, const char *exe, const char *what)
{
    char t[240];
    snprintf(t, sizeof(t), "%s -sk -m 60 --pinnedpubkey 'sha256//%s' --data-binary %s https://%s%s", exe, s_pin, what, net_ip(), s_url);
    add(b, t);
}
static void add_quoted(buf_t *b, const char *cmd, const char *quote)   // inside '...'
{
    for (const char *p = cmd; *p; p++) {
        if (*p == '\'') add(b, quote);
        else if (*p != '\r') buf_add(b, *p == '\n' ? ";" : p, 1);
    }
}

static const char *finish(lua_State *l, buf_t *line, int seconds, bool shot)
{
    lua_pushlstring(l, (char *)line->p, line->len);                // Lua frees it even if the script is stopped
    buf_free(line);
    luahid_type(l, lua_tostring(l, -1));
    lua_pop(l, 1);
    luahid_press(l, "enter");
    if (shot && os() == WINDOWS) {                                 // get his own window out of the picture
        script_pause(l, 300);
        luahid_press(l, "alt+space");
        script_pause(l, 200);
        luahid_press(l, "n");
    }
    for (int64_t t = esp_timer_get_time(); s_state < 3; script_pause(l, 50)) {
        if (s_state == 1 && esp_timer_get_time() - t > seconds * 1000000LL) {
            return "nothing came back in time; the command may still be running, the typing may have gone to another window, "
                   "or that computer can't reach my Wi-Fi address. Look with camera.ask instead";
        }
        if (esp_timer_get_time() - t > (seconds + 60) * 1000000LL) return "sending back took too long";
    }
    return s_state == 3 ? NULL : "the transfer broke off";
}

static int fail(lua_State *l, const char *why) { pc_close(); lua_pushnil(l); lua_pushstring(l, why); return 2; }

static int l_run(lua_State *l)                   // computer.run(command, seconds, 'here')
{
    const char *cmd = luaL_checkstring(l, 1), *why;
    int sec = luaL_optinteger(l, 2, 20);
    bool here = !strcmp(luaL_optstring(l, 3, ""), "here");
    luaL_argcheck(l, strlen(cmd) <= 1500, 1, "command longer than 1500 characters");
    if (!hid_usb_ready() && !hid_bt_ready()) return luaL_error(l, "no computer is connected (%s)", hid_describe());
    if ((why = open_door())) return fail(l, why);
    if (!here) terminal(l);
    buf_t b = {0};
    if (os() == WINDOWS) {                       // iex, so even a mistyped command reports its error
        add(&b, "$(try{iex '");
        add_quoted(&b, cmd, "''");
        add(&b, "' 2>&1|Out-String -W 160}catch{\"$_\"})|");
        add_curl(&b, "curl.exe", "'@-'");
    } else {
        add(&b, "{ eval '");
        add_quoted(&b, cmd, "'\\''");
        add(&b, "'; } 2>&1|");
        add_curl(&b, "curl", "@-");
    }
    if (!here) add(&b, ";exit");
    why = finish(l, &b, sec < 3 ? 3 : sec > 180 ? 180 : sec, false);
    if (why) return fail(l, why);
    size_t n = s_len;
    while (n && (s_buf[n - 1] == ' ' || s_buf[n - 1] == '\r' || s_buf[n - 1] == '\n')) n--;
    enum { HEAD = 9000, TAIL = 4000 };           // long output: the beginning and the end
    luaL_Buffer o;
    luaL_buffinit(l, &o);
    for (size_t i = 0; i < n; i++) {
        if (n > HEAD + TAIL && i == HEAD) { luaL_addstring(&o, "\n[... middle left out ...]\n"); i = n - TAIL; }
        if (s_buf[i] != '\r' && s_buf[i]) luaL_addchar(&o, s_buf[i]);
    }
    if (!n) luaL_addstring(&o, "(no output)");
    luaL_pushresult(&o);
    pc_close();
    return 1;
}

static int l_shot(lua_State *l)                  // computer.screenshot(question): the picture goes to his agent
{
    const char *q = luaL_optstring(l, 1, NULL), *why;
    if (!hid_usb_ready() && !hid_bt_ready()) return luaL_error(l, "no computer is connected (%s)", hid_describe());
    if (q) script_ration(l);
    if ((why = open_door())) return fail(l, why);
    terminal(l);
    buf_t b = {0};
    if (os() == WINDOWS) {
        add(&b, "(Add-Type '[DllImport(\"user32.dll\")]public static extern bool SetProcessDPIAware();' -Name U -PassThru)::SetProcessDPIAware()|Out-Null;"
                "sleep 2;Add-Type -A System.Windows.Forms,System.Drawing;$s=[Windows.Forms.Screen]::PrimaryScreen.Bounds;"
                "$i=New-Object Drawing.Bitmap $s.Width,$s.Height;[Drawing.Graphics]::FromImage($i).CopyFromScreen($s.Location,[Drawing.Point]::Empty,$s.Size);"
                "$k=[Math]::Min(1,1600/$s.Width);$f=\"$env:TEMP\\gauntley.jpg\";"
                "(New-Object Drawing.Bitmap $i,([int]($s.Width*$k)),([int]($s.Height*$k))).Save($f,[Drawing.Imaging.ImageFormat]::Jpeg);");
        add_curl(&b, "curl.exe", "\"@$f\"");
        add(&b, ";del $f;exit");
    } else {
        add(&b, os() == MAC ? "f=/tmp/gauntley.jpg;screencapture -x -m -t jpg $f;sips -Z 1600 $f >/dev/null;" :
                "f=/tmp/gauntley.jpg;grim -t jpeg $f||scrot -o $f||import -window root $f||gnome-screenshot -f $f;");
        add_curl(&b, "curl", "@$f");
        add(&b, ";rm -f $f;exit");
    }
    why = finish(l, &b, 25, true);
    if (why) return fail(l, why);
    size_t n = s_len;
    bool jpg = n > 1000 && s_buf[0] == 0xFF && s_buf[1] == 0xD8, png = n > 1000 && !memcmp(s_buf, "\x89PNG", 4);
    if (!jpg && !png) return fail(l, "what came back was not a picture; the computer may not allow screenshots");
    if (q) {
        uint8_t *img = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
        if (!img) return fail(l, "out of memory");
        memcpy(img, s_buf, n);
        brain_ask_screen(q, img, n);
    }
    pc_close();
    lua_pushinteger(l, n);
    return 1;
}

static int l_os(lua_State *l)
{
    static const char *const O[] = {"windows", "mac", "linux", NULL};
    if (!lua_isnoneornil(l, 1)) settings_put("os", O[luaL_checkoption(l, 1, NULL, O)]);
    lua_pushstring(l, g_set.os);
    return 1;
}

void luapc_open(lua_State *l)
{
    static const luaL_Reg C[] = {{"run", l_run}, {"screenshot", l_shot}, {"os", l_os}, {0}};
    lua_getglobal(l, "computer");
    luaL_setfuncs(l, C, 0);
    lua_pop(l, 1);
}
