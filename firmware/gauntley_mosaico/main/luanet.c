// Lua network checks for IT work: ping, sweep of the local subnet, DNS, port, web, certificate, Wi-Fi survey.
// Every call returns within a few seconds and reports a failure as a value, not as a script error.
#include <errno.h>
#include <string.h>
#include <time.h>
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "g.h"
#include "lauxlib.h"
#include "luahid.h"
#include "lwip/icmp.h"
#include "lwip/inet_chksum.h"
#include "lwip/ip4.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"

static double ms_since(int64_t t) { return (esp_timer_get_time() - t) / 1000.0; }
static int clip(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static void online(lua_State *l) { script_pause(l, 0); if (!net_up()) luaL_error(l, "no Wi-Fi"); }
static int failed(lua_State *l, const char *why) { script_pause(l, 0); lua_pushnil(l); lua_pushstring(l, why); return 2; }
static void put_s(lua_State *l, const char *k, const char *v) { lua_pushstring(l, v); lua_setfield(l, -2, k); }
static void put_n(lua_State *l, const char *k, double v) { if (v == (int)v) lua_pushinteger(l, (int)v); else lua_pushnumber(l, v); lua_setfield(l, -2, k); }

static bool lookup(const char *host, struct in_addr *a)
{
    struct addrinfo hint = {.ai_family = AF_INET}, *r = NULL;
    if (getaddrinfo(host, NULL, &hint, &r) || !r) return false;
    *a = ((struct sockaddr_in *)r->ai_addr)->sin_addr;
    freeaddrinfo(r);
    return true;
}

static int l_dns(lua_State *l)                 // ip, ms  or  nil, reason
{
    online(l);
    struct in_addr a;
    int64_t t = esp_timer_get_time();
    if (!lookup(luaL_checkstring(l, 1), &a)) return failed(l, "name not found");
    script_pause(l, 0);
    lua_pushstring(l, inet_ntoa(a));
    lua_pushnumber(l, ms_since(t));
    return 2;
}

// ---------- ICMP
static bool echo(int s, uint32_t to, uint16_t id, uint16_t seq)
{
    struct { struct icmp_echo_hdr h; char d[32]; } p = {0};
    ICMPH_TYPE_SET(&p.h, ICMP_ECHO);
    p.h.id = id;
    p.h.seqno = htons(seq);
    memset(p.d, 'G', sizeof(p.d));
    p.h.chksum = inet_chksum(&p, sizeof(p));
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = to};
    return sendto(s, &p, sizeof(p), 0, (struct sockaddr *)&a, sizeof(a)) > 0;
}
static bool reply(int s, uint16_t id, int wait_ms, uint32_t *from, int *seq, int *ttl)
{
    uint8_t b[128];
    int64_t end = esp_timer_get_time() + wait_ms * 1000LL;
    while (true) {
        int left = (end - esp_timer_get_time()) / 1000;
        if (left <= 0) return false;
        struct timeval tv = {.tv_sec = left / 1000, .tv_usec = left % 1000 * 1000 + 1};
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        struct sockaddr_in a;
        socklen_t al = sizeof(a);
        int n = recvfrom(s, b, sizeof(b), 0, (struct sockaddr *)&a, &al);
        struct ip_hdr *ip = (struct ip_hdr *)b;
        if (n < 20 || n < IPH_HL_BYTES(ip) + (int)sizeof(struct icmp_echo_hdr)) continue;
        struct icmp_echo_hdr h;
        memcpy(&h, b + IPH_HL_BYTES(ip), sizeof(h));
        if (ICMPH_TYPE(&h) != ICMP_ER || h.id != id) continue;
        *from = a.sin_addr.s_addr;
        *seq = ntohs(h.seqno);
        *ttl = IPH_TTL(ip);
        return true;
    }
}

static int l_ping(lua_State *l)                // {ip,sent,received,min,avg,max,ttl}  or  nil, reason
{
    online(l);
    struct in_addr a;
    const char *host = luaL_checkstring(l, 1);
    int count = clip(luaL_optinteger(l, 2, 4), 1, 20), got = 0, ttl = 0;
    if (!lookup(host, &a)) return failed(l, "name not found");
    int s = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
    if (s < 0) return failed(l, "no socket");
    uint16_t id = esp_random();
    double lo = 1e9, hi = 0, sum = 0;
    for (int i = 0; i < count && !script_ending(); i++) {
        int64_t t = esp_timer_get_time();
        uint32_t from;
        int seq = -1;
        bool ok = echo(s, a.s_addr, id, i);
        while (ok && (ok = reply(s, id, 1000, &from, &seq, &ttl)) && seq != i) {}
        double ms = ms_since(t);
        if (ok) { got++; sum += ms; if (ms < lo) lo = ms; if (ms > hi) hi = ms; }
        script_nap(i + 1 < count ? 150 : 0);
    }
    close(s);
    script_pause(l, 0);
    lua_newtable(l);
    put_s(l, "ip", inet_ntoa(a));
    put_n(l, "sent", count);
    put_n(l, "received", got);
    if (got) { put_n(l, "min", lo); put_n(l, "avg", sum / got); put_n(l, "max", hi); put_n(l, "ttl", ttl); }
    return 1;
}

static int l_sweep(lua_State *l)               // the /24 around his own address only
{
    online(l);
    esp_netif_ip_info_t me;
    if (esp_netif_get_ip_info(esp_netif_get_handle_from_ifkey("WIFI_STA_DEF"), &me) != ESP_OK) return failed(l, "no address");
    int s = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
    if (s < 0) return failed(l, "no socket");
    uint32_t net = ntohl(me.ip.addr) & 0xFFFFFF00, from;
    uint16_t id = esp_random();
    bool up[256] = {0};
    int seq, ttl;
    for (int i = 1; i < 255 && !script_ending(); i += 6) {      // small groups: the address table is short
        for (int k = i; k < i + 6 && k < 255; k++) echo(s, htonl(net | k), id, k);
        while (reply(s, id, 110, &from, &seq, &ttl)) if ((ntohl(from) & 0xFFFFFF00) == net) up[ntohl(from) & 255] = true;
        script_nap(1);
    }
    while (reply(s, id, 500, &from, &seq, &ttl)) if ((ntohl(from) & 0xFFFFFF00) == net) up[ntohl(from) & 255] = true;
    close(s);
    script_pause(l, 0);
    lua_newtable(l);
    for (int i = 1, n = 0; i < 255; i++) if (up[i]) {
        struct in_addr a = {.s_addr = htonl(net | i)};
        lua_pushstring(l, inet_ntoa(a));
        lua_rawseti(l, -2, ++n);
    }
    return 1;
}

static int l_port(lua_State *l)                // "open", ms  |  "closed"  |  "no answer"  |  nil, reason
{
    online(l);
    struct in_addr a;
    const char *host = luaL_checkstring(l, 1);
    int port = luaL_checkinteger(l, 2), wait = clip(luaL_optinteger(l, 3, 2000), 100, 3000);
    if (port < 1 || port > 65535) return luaL_error(l, "port 1 to 65535");
    if (!lookup(host, &a)) return failed(l, "name not found");
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return failed(l, "no socket");
    fcntl(s, F_SETFL, O_NONBLOCK);
    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr = a};
    int64_t t = esp_timer_get_time();
    int err = connect(s, (struct sockaddr *)&to, sizeof(to)) ? errno : 0;
    if (err == EINPROGRESS) {
        fd_set w;
        FD_ZERO(&w);
        FD_SET(s, &w);
        struct timeval tv = {.tv_sec = wait / 1000, .tv_usec = wait % 1000 * 1000};
        socklen_t n = sizeof(err);
        if (select(s + 1, NULL, &w, NULL, &tv) <= 0) err = ETIMEDOUT;
        else getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &n);
    }
    double ms = ms_since(t);
    close(s);
    script_pause(l, 0);
    lua_pushstring(l, !err ? "open" : err == ECONNREFUSED || err == ECONNRESET ? "closed" : "no answer");
    lua_pushnumber(l, ms);
    return 2;
}

static int l_web(lua_State *l)                 // {status,ms,type,body}  or  nil, reason
{
    online(l);
    const char *url = luaL_checkstring(l, 1);
    if (strncmp(url, "http://", 7) && strncmp(url, "https://", 8)) return luaL_error(l, "the address must start with http:// or https://");
    esp_http_client_config_t c = {.url = url, .timeout_ms = 6000, .crt_bundle_attach = esp_crt_bundle_attach,
                                  .user_agent = "netcheck", .buffer_size = 2048, .buffer_size_tx = 1024};
    esp_http_client_handle_t h = esp_http_client_init(&c);
    if (!h) return failed(l, "bad address");
    char *b = heap_caps_malloc(2048, MALLOC_CAP_SPIRAM), *type = NULL;
    int64_t t = esp_timer_get_time();
    esp_err_t e = b ? esp_http_client_open(h, 0) : ESP_ERR_NO_MEM;
    int st = 0, n = 0;
    double ms = 0;
    if (e == ESP_OK) {
        if (esp_http_client_fetch_headers(h) < 0) e = ESP_ERR_TIMEOUT;
        st = esp_http_client_get_status_code(h);
        ms = ms_since(t);
        n = st > 0 ? esp_http_client_read_response(h, b, 2047) : 0;
    }
    if (n < 0) n = 0;
    script_nap(0);
    if (st > 0) {
        esp_http_client_get_header(h, "Content-Type", &type);
        lua_newtable(l);
        put_n(l, "status", st);
        put_n(l, "ms", ms);
        lua_pushlstring(l, b, n);
        lua_setfield(l, -2, "body");
    }
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
    heap_caps_free(b);
    return st > 0 ? 1 : failed(l, esp_err_to_name(e));
}

// Reads the certificate whether or not it is trusted, and says so. Nothing is sent over this connection.
static int bio_out(void *c, const unsigned char *b, size_t n) { int r = send(*(int *)c, b, n, 0); return r < 0 ? MBEDTLS_ERR_SSL_INTERNAL_ERROR : r; }
static int bio_in(void *c, unsigned char *b, size_t n) { int r = recv(*(int *)c, b, n, 0); return r < 0 ? MBEDTLS_ERR_SSL_TIMEOUT : r; }
typedef struct { mbedtls_ssl_context ssl; mbedtls_ssl_config conf; int fd; char why[64]; } tls_t;

// The root bundle's own check (esp_crt_bundle.c). It clears the flags of a trusted certificate and would end the
// handshake for any other; here the flags are kept instead, so a bad certificate can still be read and described.
int esp_crt_verify_callback(void *buf, mbedtls_x509_crt *const crt, const int depth, uint32_t *const flags);
static int judge(void *c, mbedtls_x509_crt *crt, int depth, uint32_t *flags)
{
    if (esp_crt_verify_callback(c, crt, depth, flags)) *flags |= MBEDTLS_X509_BADCERT_NOT_TRUSTED;
    return 0;
}

static const char *shake(tls_t *t, const char *host, struct in_addr a, int port)
{
    struct timeval tv = {.tv_sec = 3};
    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr = a};
    mbedtls_ssl_init(&t->ssl);
    mbedtls_ssl_config_init(&t->conf);
    t->fd = socket(AF_INET, SOCK_STREAM, 0);
    if (t->fd < 0) return "no socket";
    setsockopt(t->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(t->fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (connect(t->fd, (struct sockaddr *)&to, sizeof(to))) return "can't connect to that port";
    if (mbedtls_ssl_config_defaults(&t->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) ||
        esp_crt_bundle_attach(&t->conf) != ESP_OK) return "TLS setup failed";
    mbedtls_ssl_conf_verify(&t->conf, judge, NULL);
    mbedtls_ssl_conf_authmode(&t->conf, MBEDTLS_SSL_VERIFY_OPTIONAL);
    if (mbedtls_ssl_setup(&t->ssl, &t->conf) || mbedtls_ssl_set_hostname(&t->ssl, host)) return "TLS setup failed";
    mbedtls_ssl_set_bio(&t->ssl, &t->fd, bio_out, bio_in, NULL);
    int64_t t0 = esp_timer_get_time();
    int rc;
    do rc = mbedtls_ssl_handshake(&t->ssl);
    while ((rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) && ms_since(t0) < 5000);
    if (!rc) return NULL;
    if (rc == MBEDTLS_ERR_SSL_TIMEOUT) return "the server stopped answering during the TLS handshake";
    snprintf(t->why, sizeof(t->why), "TLS handshake failed (-0x%04x)", (unsigned)-rc);
    return t->why;
}
static void hang_up(tls_t *t)
{
    mbedtls_ssl_free(&t->ssl);
    mbedtls_ssl_config_free(&t->conf);
    if (t->fd >= 0) close(t->fd);
    script_nap(0);
}

static int l_cert(lua_State *l)                // {days,expires,subject,issuer,trusted,problem}  or  nil, reason
{
    online(l);
    const char *host = luaL_checkstring(l, 1);
    int port = luaL_optinteger(l, 2, 443), days = 0;
    struct in_addr a;
    if (!lookup(host, &a)) return failed(l, "name not found");
    tls_t *t = heap_caps_calloc(1, sizeof(tls_t), MALLOC_CAP_SPIRAM);
    if (!t) return failed(l, "out of memory");
    uint32_t bad = 0;
    const char *why = shake(t, host, a, port);
    const mbedtls_x509_crt *crt = why ? NULL : mbedtls_ssl_get_peer_cert(&t->ssl);
    bool got = crt;
    if (got) {
        char b[200];
        bad = mbedtls_ssl_get_verify_result(&t->ssl);
        const mbedtls_x509_time *v = &crt->valid_to;
        struct tm m = {.tm_year = v->year - 1900, .tm_mon = v->mon - 1, .tm_mday = v->day, .tm_hour = v->hour};
        double left = difftime(mktime(&m), time(NULL));
        days = left < 0 ? (int)(left / 86400) - 1 : (int)(left / 86400);
        lua_newtable(l);
        put_n(l, "days", days);
        snprintf(b, sizeof(b), "%04d-%02d-%02d", v->year, v->mon, v->day);
        put_s(l, "expires", b);
        if (mbedtls_x509_dn_gets(b, sizeof(b), &crt->subject) > 0) put_s(l, "subject", b);
        if (mbedtls_x509_dn_gets(b, sizeof(b), &crt->issuer) > 0) put_s(l, "issuer", b);
    } else if (!why) why = "no certificate received";
    hang_up(t);
    if (got) {
        const char *no = days < 0 ? "expired" : bad & MBEDTLS_X509_BADCERT_CN_MISMATCH ? "issued for another name" :
                         bad & MBEDTLS_X509_BADCERT_FUTURE ? "not valid yet" :
                         bad & MBEDTLS_X509_BADCERT_NOT_TRUSTED ? "issuer not publicly trusted, or self-signed" :
                         bad ? "failed verification" : NULL;
        lua_pushboolean(l, !no);
        lua_setfield(l, -2, "trusted");
        if (no) put_s(l, "problem", no);
    }
    int n = got ? 1 : failed(l, why);           // why may point into t
    heap_caps_free(t);
    return n;
}

static int l_info(lua_State *l)
{
    lua_newtable(l);
    esp_netif_t *n = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t i;
    esp_netif_dns_info_t d;
    wifi_ap_record_t ap;
    uint8_t m[6];
    char b[24];
    if (n && net_up() && esp_netif_get_ip_info(n, &i) == ESP_OK) {
        esp_ip4addr_ntoa(&i.ip, b, sizeof(b)); put_s(l, "ip", b);
        esp_ip4addr_ntoa(&i.netmask, b, sizeof(b)); put_s(l, "mask", b);
        esp_ip4addr_ntoa(&i.gw, b, sizeof(b)); put_s(l, "gateway", b);
        if (esp_netif_get_dns_info(n, ESP_NETIF_DNS_MAIN, &d) == ESP_OK) { esp_ip4addr_ntoa(&d.ip.u_addr.ip4, b, sizeof(b)); put_s(l, "dns", b); }
    }
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        put_s(l, "ssid", (char *)ap.ssid);
        put_n(l, "rssi", ap.rssi);
        put_n(l, "channel", ap.primary);
        snprintf(b, sizeof(b), MACSTR, MAC2STR(ap.bssid)); put_s(l, "bssid", b);
    }
    if (esp_read_mac(m, ESP_MAC_WIFI_STA) == ESP_OK) { snprintf(b, sizeof(b), MACSTR, MAC2STR(m)); put_s(l, "mac", b); }
    return 1;
}

static int l_wifi(lua_State *l)                // list of {ssid,bssid,rssi,channel,security}, strongest first
{
    static const char *const S[] = {"open", "WEP", "WPA", "WPA2", "WPA/WPA2", "WPA2-Enterprise", "WPA3", "WPA2/WPA3"};
    script_pause(l, 0);
    wifi_scan_config_t c = {.show_hidden = true, .scan_time.active = {.min = 60, .max = 120}};
    if (esp_wifi_scan_start(&c, true) != ESP_OK) return failed(l, "Wi-Fi is busy, try again");
    uint16_t n = 40;
    wifi_ap_record_t *r = heap_caps_calloc(n, sizeof(*r), MALLOC_CAP_SPIRAM);
    if (!r || esp_wifi_scan_get_ap_records(&n, r) != ESP_OK) n = 0;
    script_nap(0);
    lua_createtable(l, n, 0);
    for (int i = 0; i < n; i++) {
        char b[20];
        lua_createtable(l, 0, 5);
        put_s(l, "ssid", (char *)r[i].ssid);
        snprintf(b, sizeof(b), MACSTR, MAC2STR(r[i].bssid));
        put_s(l, "bssid", b);
        put_n(l, "rssi", r[i].rssi);
        put_n(l, "channel", r[i].primary);
        put_s(l, "security", r[i].authmode < 8 ? S[r[i].authmode] : "other");
        lua_rawseti(l, -2, i + 1);
    }
    heap_caps_free(r);
    return 1;
}

void luanet_open(lua_State *l)
{
    static const luaL_Reg N[] = {{"ping", l_ping}, {"sweep", l_sweep}, {"dns", l_dns}, {"port", l_port}, {"web", l_web},
        {"cert", l_cert}, {"info", l_info}, {"wifi", l_wifi}, {0}};
    luaL_newlib(l, N);
    lua_setglobal(l, "net");
}
