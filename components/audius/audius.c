/* Audius: trending by genre, search and local favourites, played as SRC_AUDIUS.
 *
 * API (<host>/v1, no key, app_name only identifies the client):
 *   GET /tracks/trending?time=week&genre=<g>&limit=&offset=
 *   GET /tracks/search?query=<q>&limit=&offset=
 *   GET /tracks?id=<a>&id=<b>...                 (favourites)
 *   GET /tracks/<id>/stream?app_name=   -> 302 content node -> 307 storage, MP3 320 kbps,
 *                                          Range works (the player resumes cut tracks)
 * Gated (premium / follow-to-unlock) and unstreamable tracks are skipped.
 *
 * Hosts. The API is asked at the user's own address (NVS "audius_host", set on the web
 * page: a mirror / reverse proxy) or, when that is empty, at the last host that answered
 * (NVS "node"). When it stops answering, the others of s_nodes are probed one by one.
 * As of 2026-12 only Audius' own hosts serve /v1: the former discovery nodes became
 * validators, they answer /health_check with 200 but /v1 with 404. So the probe asks for
 * a real /v1 list and not for the health check.
 *
 * Audio. Every track in a list has a signed link and "mirrors", independent servers that
 * hold the same file; the signed path is valid on all of them. When the redirect of
 * /stream leads to a server that does not open, the player asks au_stream_pick() for the
 * next address and goes on from the same byte. */

#include "audius.h"

#include "app_cores.h"
#include "app_features.h"
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "logo.h"
#include "nr_flash.h"
#include "nr_lang.h"
#include "nr_svc.h"
#include "nvs.h"
#include "player.h"
#include "wifi_sta.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "audius";

#define AU_APP     "NecRadio"
#define AU_BUF_SZ  (224 * 1024) /* ~7 KB of JSON per track */
#define AU_QMAX    16
#define AU_FAV_MAX 48
#define AU_ID_LEN  16
#define AU_MAX_DUR (20 * 60)    /* longer = DJ sets / podcasts, skipped in trending */
#define AU_NVS     "audius"
#define AU_NODE_MAX   8
#define AU_HOST_LEN   64          /* "https://host" of a node or a mirror */
#define AU_CUSTOM_LEN 128
#define AU_MIRRORS    4           /* the track's own server + 3 mirrors */
#define AU_SIG_LEN    640         /* signed path of a track, ~490 bytes */
#define AU_PROBE_MS   3000
#define AU_CONNECT_MS 4000
#define AU_READ_MS    10000
#define AU_BAD_US     (10 * 60 * 1000000LL) /* a server that failed is asked last this long */

typedef struct {
    char id[AU_ID_LEN];
    char title[96];
    char artist[64];
    char cover[200]; /* 150x150 artwork */
    int dur_s;
    char sig[AU_SIG_LEN];                 /* "/tracks/cidstream/<cid>?signature=.." or "" */
    char hosts[AU_MIRRORS][AU_HOST_LEN];  /* servers that have the file */
} au_track_t;

typedef enum { M_TREND = 0, M_FAV, M_SEARCH } au_mode_t;

enum {
    C_WAVE = 1,
    C_FAV,
    C_SEARCH,
    C_PLAY,
    C_NEXT,
    C_PREV,
    C_EOF,
    C_RESTART,
    C_LIKE,
    C_AT = 100, /* + queue index */
};

typedef enum { AS_IDLE = 0, AS_LOADING, AS_ERROR } au_state_t;

static const char *const k_genres[] = {
    "", "Electronic", "Lo-Fi", "Hip-Hop/Rap", "Pop", "Rock", "Alternative", "Ambient", "House",
    "Techno", "Drum & Bass", "R&B/Soul", "Jazz", "Classical",
};
#define AU_GENRES ((int)(sizeof(k_genres) / sizeof(k_genres[0])))

static QueueHandle_t s_q;
static SemaphoreHandle_t s_mux;

EXT_RAM_BSS_ATTR static au_track_t s_queue[AU_QMAX];
static int s_qn;
static int s_qi = -1;
static au_mode_t s_mode;
static int s_offset;      /* page of s_queue in the trending / search / favourites list */
static int s_genre = 2;   /* Lo-Fi */
EXT_RAM_BSS_ATTR static char s_query[96];
EXT_RAM_BSS_ATTR static char s_favs[AU_FAV_MAX][AU_ID_LEN];
static int s_nfav;

EXT_RAM_BSS_ATTR static au_track_t s_cur;
static volatile uint32_t s_gen_play;
static volatile au_state_t s_state;
EXT_RAM_BSS_ATTR static char s_err[80];
static volatile int s_sfail;   /* refused links in a row */

/* API hosts: the built-in ones, then those the API itself lists (learn_nodes) */
EXT_RAM_BSS_ATTR static char s_nodes[AU_NODE_MAX][AU_HOST_LEN];
static const char *const k_nodes[] = {
    "https://api.audius.co",
    "https://discoveryprovider.audius.co",
    "https://discoveryprovider2.audius.co",
    "https://discoveryprovider3.audius.co",
};
EXT_RAM_BSS_ATTR static char s_node[AU_HOST_LEN];     /* the one in use */
EXT_RAM_BSS_ATTR static char s_custom[AU_CUSTOM_LEN]; /* the user's own, "" = automatic */
static bool s_node_ok;    /* s_node has answered since boot */
static bool s_learned;

/* addresses of the current track: 0 = API /stream, then its servers, then /stream of the other API hosts */
#define AU_CANDS (1 + AU_MIRRORS + AU_NODE_MAX)
static uint32_t s_tried;
static int s_cand = -1;
static struct {
    uint32_t key;
    int64_t until;
} s_bad[12];

static void lock(void) { xSemaphoreTake(s_mux, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mux); }

static void *ps_malloc(size_t n)
{
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(n);
}

/* ------------------------------------------------------------------ helpers */

static void set_err(const char *e)
{
    lock();
    strlcpy(s_err, e, sizeof(s_err));
    s_state = AS_ERROR;
    unlock();
    ESP_LOGW(TAG, "%s", e);
}

static void set_state(au_state_t st)
{
    lock();
    s_state = st;
    if (st != AS_ERROR) {
        s_err[0] = 0;
    }
    unlock();
}

static void jstr(const cJSON *o, const char *key, char *out, size_t n)
{
    out[0] = 0;
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (cJSON_IsString(v) && v->valuestring) {
        strlcpy(out, v->valuestring, n);
    } else if (cJSON_IsNumber(v)) {
        snprintf(out, n, "%.0f", v->valuedouble);
    }
}

static void url_enc(const char *in, char *out, size_t n)
{
    static const char hx[] = "0123456789ABCDEF";
    size_t o = 0;
    for (; *in && o + 4 < n; in++) {
        unsigned char ch = (unsigned char)*in;
        if (isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == '~') {
            out[o++] = (char)ch;
        } else {
            out[o++] = '%';
            out[o++] = hx[ch >> 4];
            out[o++] = hx[ch & 15];
        }
    }
    out[o] = 0;
}

static bool owns(void)
{
    return s_gen_play != 0 && player_gen() == s_gen_play && player_source() == SRC_AUDIUS;
}

static void take_source(void)
{
    if (!nr_svc_on(SRC_AUDIUS)) {
        return; /* nothing starts: the play call is refused as well */
    }
    if (player_source() != SRC_AUDIUS) {
        player_exclusive_source(SRC_AUDIUS);
        player_set_source(SRC_AUDIUS);
    }
}

/* right after boot (autoplay / resume) Wi-Fi may still be connecting: wait a while */
static bool ready_for_net(void)
{
    if (!wifi_sta_ready()) {
        set_state(AS_LOADING);
        for (int i = 0; i < 50 && !wifi_sta_ready() && player_source() == SRC_AUDIUS; i++) {
            vTaskDelay(pdMS_TO_TICKS(500));
        }
    }
    if (!wifi_sta_ready()) {
        set_err(TR("Нет Wi-Fi", "No Wi-Fi"));
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------ NVS */

static int fav_find(const char *id)
{
    for (int i = 0; i < s_nfav; i++) {
        if (!strcmp(s_favs[i], id)) {
            return i;
        }
    }
    return -1;
}

static void prefs_load(void)
{
    nvs_handle_t h;
    if (nvs_open(AU_NVS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    uint8_t g = 0;
    if (nvs_get_u8(h, "genre", &g) == ESP_OK && g < AU_GENRES) {
        s_genre = g;
    }
    size_t n = sizeof(s_custom);
    if (nvs_get_str(h, "audius_host", s_custom, &n) != ESP_OK) {
        s_custom[0] = 0;
    }
    n = sizeof(s_node);
    if (nvs_get_str(h, "node", s_node, &n) != ESP_OK || strncmp(s_node, "https://", 8) != 0) {
        s_node[0] = 0;
    }
    n = 0;
    if (nvs_get_str(h, "fav", NULL, &n) == ESP_OK && n > 1) {
        char *buf = ps_malloc(n);
        if (buf && nvs_get_str(h, "fav", buf, &n) == ESP_OK) {
            char *save = NULL;
            for (char *t = strtok_r(buf, ",", &save); t && s_nfav < AU_FAV_MAX; t = strtok_r(NULL, ",", &save)) {
                if (t[0] && strlen(t) < AU_ID_LEN && fav_find(t) < 0) {
                    strlcpy(s_favs[s_nfav++], t, AU_ID_LEN);
                }
            }
        }
        free(buf);
    }
    nvs_close(h);
}

static void prefs_write(void *unused)
{
    (void)unused;
    nvs_handle_t h;
    if (nvs_open(AU_NVS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_u8(h, "genre", (uint8_t)s_genre);
    char host[AU_CUSTOM_LEN];
    lock();
    strlcpy(host, s_custom, sizeof(host));
    unlock();
    if (host[0]) {
        nvs_set_str(h, "audius_host", host);
    } else {
        nvs_erase_key(h, "audius_host");
    }
    lock();
    strlcpy(host, s_node, sizeof(host));
    unlock();
    if (host[0]) {
        nvs_set_str(h, "node", host);
    }
    char *buf = ps_malloc(AU_FAV_MAX * AU_ID_LEN + 1);
    if (buf) {
        buf[0] = 0;
        lock();
        for (int i = 0; i < s_nfav; i++) {
            if (i) {
                strcat(buf, ",");
            }
            strcat(buf, s_favs[i]);
        }
        unlock();
        if (buf[0]) {
            nvs_set_str(h, "fav", buf);
        } else {
            nvs_erase_key(h, "fav");
        }
        free(buf);
    }
    nvs_commit(h);
    nvs_close(h);
}

/* the audius task stack is in PSRAM: flash writes go through an internal-RAM task */
static void prefs_save(void)
{
    nr_flash_call(prefs_write, NULL);
}

/* ------------------------------------------------------------------ HTTP */

/* One request, up to 3 redirects. buf = NULL: HEAD, only the status. Returns the HTTP
 * status, -1 = no answer or an answer cut short (a filtered connection often stops after
 * the first ~16 KB). The client is freed on every path. */
static int http_once(const char *url, char *buf, int connect_ms)
{
    esp_http_client_config_t cfg = {
        .url = url,
        .method = buf ? HTTP_METHOD_GET : HTTP_METHOD_HEAD,
        .timeout_ms = connect_ms,
        .buffer_size = 4096,
        .buffer_size_tx = 1536,
        .user_agent = AU_APP,
        .keep_alive_enable = false,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        return -1;
    }
    esp_http_client_set_header(c, "Accept", "application/json");
    int status = -1;
    for (int hop = 0; hop < 4; hop++) {
        status = -1;
        esp_http_client_set_timeout_ms(c, connect_ms);
        esp_err_t err = esp_http_client_open(c, 0);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "%.60s: %s", url, esp_err_to_name(err));
            break;
        }
        if (buf) {
            esp_http_client_set_timeout_ms(c, AU_READ_MS); /* connected: the list itself may take longer */
        }
        (void)esp_http_client_fetch_headers(c);
        status = esp_http_client_get_status_code(c);
        if (status <= 0) {
            ESP_LOGW(TAG, "%.60s: no answer", url);
            status = -1;
            break;
        }
        if (status != 301 && status != 302 && status != 303 && status != 307 && status != 308) {
            break;
        }
        err = esp_http_client_set_redirection(c);
        esp_http_client_close(c);
        if (err != ESP_OK) {
            break;
        }
    }
    if (buf && status > 0) {
        int n = 0;
        while (n < AU_BUF_SZ - 1) {
            int r = esp_http_client_read(c, buf + n, AU_BUF_SZ - 1 - n);
            if (r <= 0) {
                break;
            }
            n += r;
        }
        buf[n] = 0;
        if (n >= AU_BUF_SZ - 1) {
            ESP_LOGW(TAG, "answer cut at %d bytes", n);
        } else if (status == 200 && !esp_http_client_is_complete_data_received(c) &&
                   (esp_http_client_is_chunked_response(c) || esp_http_client_get_content_length(c) > 0)) {
            ESP_LOGW(TAG, "%.60s: connection lost after %d bytes", url, n);
            status = -1;
        }
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return status;
}

/* ------------------------------------------------------------------ API hosts */

/* address the API is asked at now; true = set by the user */
static bool api_base(char *out, size_t n)
{
    lock();
    bool custom = s_custom[0] != 0;
    strlcpy(out, custom ? s_custom : s_node[0] ? s_node : s_nodes[0], n);
    unlock();
    return custom;
}

static void node_add(const char *host)
{
    size_t len = strlen(host);
    while (len && host[len - 1] == '/') {
        len--;
    }
    if (strncmp(host, "https://", 8) != 0 || len <= 8 || len >= AU_HOST_LEN) {
        return;
    }
    lock();
    for (int i = 0; i < AU_NODE_MAX; i++) {
        if (!s_nodes[i][0]) {
            memcpy(s_nodes[i], host, len);
            s_nodes[i][len] = 0;
            break;
        }
        if (strlen(s_nodes[i]) == len && !strncmp(s_nodes[i], host, len)) {
            break;
        }
    }
    unlock();
}

static void node_use(const char *node)
{
    lock();
    bool changed = strcmp(s_node, node) != 0;
    strlcpy(s_node, node, sizeof(s_node));
    s_node_ok = true;
    unlock();
    if (changed) {
        ESP_LOGI(TAG, "API host %s", node);
        prefs_save();
    }
}

/* the API root lists the hosts that serve it: {"data":["https://..",..]} */
static void learn_nodes(void)
{
    char url[AU_HOST_LEN + 4];
    lock();
    bool go = !s_learned && s_node_ok && !s_custom[0];
    snprintf(url, sizeof(url), "%s/", s_node);
    unlock();
    if (!go) {
        return;
    }
    s_learned = true;
    char *buf = heap_caps_malloc(AU_BUF_SZ, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        return;
    }
    if (http_once(url, buf, AU_PROBE_MS) == 200) {
        cJSON *root = cJSON_Parse(buf);
        const cJSON *it;
        cJSON_ArrayForEach(it, cJSON_GetObjectItemCaseSensitive(root, "data"))
        {
            if (cJSON_IsString(it) && it->valuestring) {
                node_add(it->valuestring);
            }
        }
        cJSON_Delete(root);
    }
    free(buf);
}

/* does the host serve the API? Headers only, short timeout */
static bool node_probe(const char *node)
{
    char url[AU_HOST_LEN + 64];
    snprintf(url, sizeof(url), "%s/v1/tracks/trending?limit=1&app_name=" AU_APP, node);
    int st = http_once(url, NULL, AU_PROBE_MS);
    ESP_LOGI(TAG, "probe %s: %d", node, st);
    return st == 200;
}

/* an answer another host would not improve */
static bool answer_final(int st)
{
    return st == 200 || st == 400;
}

static int api_get_at(const char *base, const char *path, char *url, size_t n, char *buf)
{
    snprintf(url, n, "%s/v1%s", base, path);
    return http_once(url, buf, AU_CONNECT_MS);
}

/* GET <host>/v1<path> into a fresh PSRAM buffer (caller frees). The user's host alone, or
 * the current one and, when it fails, the first of the others that answers: that one is
 * kept (NVS). Returns the HTTP status, -1 = no answer. */
static int api_get(const char *path, char **out)
{
    const size_t url_n = 1024 + AU_CUSTOM_LEN;
    *out = NULL;
    char *buf = heap_caps_malloc(AU_BUF_SZ, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    char *url = heap_caps_malloc(url_n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf || !url) {
        free(buf);
        free(url);
        return -1;
    }
    buf[0] = 0;
    char base[AU_CUSTOM_LEN];
    bool custom = api_base(base, sizeof(base));
    int st = api_get_at(base, path, url, url_n, buf);
    if (!custom && answer_final(st)) {
        node_use(base);
    }
    if (!custom && !answer_final(st)) {
        for (int i = 0; i < AU_NODE_MAX && wifi_sta_ready() && player_source() == SRC_AUDIUS; i++) {
            char node[AU_HOST_LEN];
            lock();
            strlcpy(node, s_nodes[i], sizeof(node));
            unlock();
            if (!node[0] || !strcmp(node, base) || !node_probe(node)) {
                continue;
            }
            int r = api_get_at(node, path, url, url_n, buf);
            if (answer_final(r)) {
                node_use(node);
                st = r;
                break;
            }
        }
    }
    if (!answer_final(st) && player_source() == SRC_AUDIUS) {
        /* a short fault of the link, or the same answer again for the error text */
        vTaskDelay(pdMS_TO_TICKS(1500));
        st = api_get_at(base, path, url, url_n, buf);
    }
    free(url);
    *out = buf;
    return st;
}

/* The user's API address: "" = automatic. "host", "host/path", a trailing "/" or "/v1"
 * are accepted, https:// is added. false = not an address */
bool au_set_host(const char *in)
{
    char v[AU_CUSTOM_LEN + 8];
    while (in && *in == ' ') {
        in++;
    }
    size_t len = in ? strlen(in) : 0;
    while (len && in[len - 1] == ' ') {
        len--;
    }
    if (len >= AU_CUSTOM_LEN) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)in[i];
        if (ch <= ' ' || ch >= 0x7f || strchr("\"'<>\\?#`{}|^", ch)) {
            return false;
        }
    }
    v[0] = 0;
    if (len) {
        bool http = !strncasecmp(in, "http://", 7);
        bool https = !strncasecmp(in, "https://", 8);
        size_t skip = http ? 7 : https ? 8 : 0;
        snprintf(v, sizeof(v), "%s%.*s", http ? "http://" : "https://", (int)(len - skip), in + skip);
        const size_t root = http ? 7 : 8;
        size_t n = strlen(v);
        while (n > root && v[n - 1] == '/') {
            v[--n] = 0;
        }
        if (n > root + 3 && !strcmp(v + n - 3, "/v1")) {
            n -= 3;
            v[n] = 0;
        }
        while (n > root && v[n - 1] == '/') {
            v[--n] = 0;
        }
        if (n <= root || n >= AU_CUSTOM_LEN || v[root] == '/' || v[root] == ':' || strstr(v + root, "://")) {
            return false;
        }
    }
    lock();
    strlcpy(s_custom, v, sizeof(s_custom));
    memset(s_bad, 0, sizeof(s_bad));
    unlock();
    s_sfail = 0;
    prefs_save();
    if (s_state == AS_ERROR) {
        set_state(AS_IDLE);
    }
    ESP_LOGI(TAG, "own API address: %s", v[0] ? v : "none, automatic");
    return true;
}

/* ------------------------------------------------------------------ stream address */

/* address number i of the current track (lock held); key = its server in s_bad */
static bool cand_get(int i, char *out, size_t n, uint32_t *key)
{
    const char *base = s_custom[0] ? s_custom : s_node[0] ? s_node : s_nodes[0];
    const char *host = NULL;
    const bool api = i == 0 || i > AU_MIRRORS;
    if (i == 0) {
        host = base;
    } else if (i <= AU_MIRRORS) {
        host = s_cur.sig[0] ? s_cur.hosts[i - 1] : "";
    } else {
        host = s_nodes[i - 1 - AU_MIRRORS];
        if (s_custom[0] || !strcmp(host, base)) {
            return false; /* the user's address replaces the API hosts */
        }
    }
    if (!host[0]) {
        return false;
    }
    int len = api ? snprintf(out, n, "%s/v1/tracks/%s/stream?app_name=" AU_APP, host, s_cur.id)
                  : snprintf(out, n, "%s%s", host, s_cur.sig);
    uint32_t h = api ? 5381u : 5387u; /* a host may be both: its API and its files fail apart */
    for (const char *p = host; *p; p++) {
        h = h * 33u + (unsigned char)*p;
    }
    *key = h;
    return len > 0 && (size_t)len < n;
}

static int bad_find(uint32_t key)
{
    for (int i = 0; i < (int)(sizeof(s_bad) / sizeof(s_bad[0])); i++) {
        if (s_bad[i].key == key && s_bad[i].until > esp_timer_get_time()) {
            return i;
        }
    }
    return -1;
}

static void bad_add(uint32_t key)
{
    int at = 0;
    for (int i = 0; i < (int)(sizeof(s_bad) / sizeof(s_bad[0])); i++) {
        if (s_bad[i].key == key) {
            at = i;
            break;
        }
        if (s_bad[i].until < s_bad[at].until) {
            at = i;
        }
    }
    s_bad[at].key = key;
    s_bad[at].until = esp_timer_get_time() + AU_BAD_US;
}

/* is track_url (what play_current() gave the player) the current track? (lock held) */
static bool is_cur(const char *track_url)
{
    char part[AU_ID_LEN + 24];
    snprintf(part, sizeof(part), "/v1/tracks/%s/stream", s_cur.id);
    return s_cur.id[0] && track_url && strstr(track_url, part) != NULL;
}

int au_stream_pick(const char *track_url, bool failed, char *out, size_t n)
{
    if (!s_mux) {
        return -1;
    }
    lock();
    if (!is_cur(track_url)) {
        unlock();
        return -1;
    }
    uint32_t key = 0;
    if (!failed) {
        s_tried = 0;
    } else if (s_cand >= 0 && cand_get(s_cand, out, n, &key)) {
        bad_add(key);
    }
    /* servers that failed lately only when nothing else is left */
    int pick = -1;
    for (int pass = 0; pass < 2 && pick < 0; pass++) {
        for (int i = 0; i < AU_CANDS; i++) {
            if (!(s_tried & (1u << i)) && cand_get(i, out, n, &key) && (pass || bad_find(key) < 0)) {
                pick = i;
                break;
            }
        }
    }
    if (pick >= 0) {
        s_tried |= 1u << pick;
    }
    s_cand = pick;
    unlock();
    if (pick >= 0 && failed) {
        ESP_LOGW(TAG, "stream: next address %d: %.60s", pick, out);
    }
    return pick >= 0 ? 1 : 0;
}

void au_stream_ok(const char *track_url)
{
    if (!s_mux) {
        return;
    }
    lock();
    if (is_cur(track_url) && s_cand >= 0) {
        s_tried = 1u << s_cand;
    }
    unlock();
}

/* ------------------------------------------------------------------ queue */

static bool track_usable(const cJSON *tr, bool trending)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(tr, "is_streamable");
    if (cJSON_IsFalse(v)) {
        return false;
    }
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(tr, "is_stream_gated"))) {
        return false;
    }
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(tr, "is_delete"))) {
        return false;
    }
    const cJSON *sc = cJSON_GetObjectItemCaseSensitive(tr, "stream_conditions");
    if (sc && !cJSON_IsNull(sc)) {
        return false;
    }
    const cJSON *acc = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(tr, "access"), "stream");
    if (cJSON_IsFalse(acc)) {
        return false;
    }
    const cJSON *d = cJSON_GetObjectItemCaseSensitive(tr, "duration");
    if (trending && cJSON_IsNumber(d) && d->valuedouble > AU_MAX_DUR) {
        return false;
    }
    return true;
}

/* "stream":{"url":"https://<server>/tracks/cidstream/..","mirrors":["https://..",..]} */
static void stream_parse(const cJSON *st, au_track_t *t)
{
    t->sig[0] = 0;
    const cJSON *u = cJSON_GetObjectItemCaseSensitive(st, "url");
    if (!cJSON_IsString(u) || !u->valuestring || strncmp(u->valuestring, "https://", 8) != 0) {
        return;
    }
    const char *path = strchr(u->valuestring + 8, '/');
    size_t hl = path ? (size_t)(path - u->valuestring) : 0;
    if (!hl || hl >= AU_HOST_LEN || strlen(path) >= sizeof(t->sig)) {
        return; /* a cut signature is useless */
    }
    strlcpy(t->sig, path, sizeof(t->sig));
    memcpy(t->hosts[0], u->valuestring, hl);
    t->hosts[0][hl] = 0;
    int k = 1;
    const cJSON *m;
    cJSON_ArrayForEach(m, cJSON_GetObjectItemCaseSensitive(st, "mirrors"))
    {
        if (k >= AU_MIRRORS) {
            break;
        }
        if (cJSON_IsString(m) && m->valuestring && !strncmp(m->valuestring, "https://", 8) &&
            strlen(m->valuestring) < AU_HOST_LEN) {
            strlcpy(t->hosts[k++], m->valuestring, AU_HOST_LEN);
        }
    }
}

/* one page of the current list into s_queue; 0 tracks = end of the list, -1 = error */
static int fetch_page(int offset)
{
    char *url = heap_caps_malloc(1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!url) {
        return -1;
    }
    au_mode_t mode = s_mode;
    if (mode == M_TREND) {
        char g[48] = "";
        if (s_genre > 0) {
            char e[40];
            url_enc(k_genres[s_genre], e, sizeof(e));
            snprintf(g, sizeof(g), "&genre=%s", e);
        }
        snprintf(url, 1024, "/tracks/trending?time=week&limit=%d&offset=%d%s&app_name=" AU_APP, AU_QMAX,
                 offset, g);
    } else if (mode == M_SEARCH) {
        char q[300];
        lock();
        url_enc(s_query, q, sizeof(q));
        unlock();
        snprintf(url, 1024, "/tracks/search?query=%s&limit=%d&offset=%d&app_name=" AU_APP, q, AU_QMAX,
                 offset);
    } else {
        int len = snprintf(url, 1024, "/tracks?app_name=" AU_APP);
        int k = 0;
        lock();
        for (int i = offset; i < s_nfav && k < AU_QMAX && len < 1000 - AU_ID_LEN; i++, k++) {
            len += snprintf(url + len, 1024 - len, "&id=%s", s_favs[i]);
        }
        unlock();
        if (k == 0) {
            free(url);
            return 0;
        }
    }
    char *body = NULL;
    int st = api_get(url, &body);
    free(url);
    if (st != 200) {
        ESP_LOGW(TAG, "list: HTTP %d", st);
        if (st < 0) {
            free(body);
            set_err(TR("Нет связи с Audius", "No connection to Audius"));
            return -1;
        }
        /* the code (and Cloudflare's "error code: 1009" = country blocked) tells a
         * regional block from a server fault, so users can report it */
        int cf = 0;
        const char *ec = body ? strstr(body, "error code: ") : NULL;
        if (ec) {
            cf = atoi(ec + 12);
            ESP_LOGW(TAG, "Cloudflare error %d", cf);
        }
        free(body);
        char m[80];
        if (cf == 1009) {
            snprintf(m, sizeof(m), TR("Audius закрыт для вашей страны", "Audius is blocked in your country"));
        } else if (cf > 0) {
            snprintf(m, sizeof(m), TR("Audius недоступен (HTTP %d/%d)", "Audius unavailable (HTTP %d/%d)"), st, cf);
        } else {
            snprintf(m, sizeof(m), TR("Audius недоступен (HTTP %d)", "Audius unavailable (HTTP %d)"), st);
        }
        set_err(m);
        return -1;
    }
    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!root) {
        set_err(TR("Неверный ответ Audius", "Bad answer from Audius"));
        return -1;
    }
    au_track_t *tmp = heap_caps_calloc(AU_QMAX, sizeof(au_track_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!tmp) {
        cJSON_Delete(root);
        return -1;
    }
    int n = 0;
    const cJSON *it;
    cJSON_ArrayForEach(it, cJSON_GetObjectItemCaseSensitive(root, "data"))
    {
        if (n >= AU_QMAX) {
            break;
        }
        if (!track_usable(it, mode == M_TREND)) {
            continue;
        }
        au_track_t *t = &tmp[n];
        jstr(it, "id", t->id, sizeof(t->id));
        if (!t->id[0]) {
            continue;
        }
        jstr(it, "title", t->title, sizeof(t->title));
        jstr(cJSON_GetObjectItemCaseSensitive(it, "user"), "name", t->artist, sizeof(t->artist));
        jstr(cJSON_GetObjectItemCaseSensitive(it, "artwork"), "150x150", t->cover, sizeof(t->cover));
        const cJSON *d = cJSON_GetObjectItemCaseSensitive(it, "duration");
        t->dur_s = cJSON_IsNumber(d) ? (int)d->valuedouble : 0;
        stream_parse(cJSON_GetObjectItemCaseSensitive(it, "stream"), t);
        n++;
    }
    cJSON_Delete(root);
    if (mode == M_TREND) {
        for (int i = n - 1; i > 0; i--) { /* a fresh order every time */
            int j = (int)(esp_random() % (uint32_t)(i + 1));
            au_track_t x = tmp[i];
            tmp[i] = tmp[j];
            tmp[j] = x;
        }
    }
    if (n > 0) {
        lock();
        memcpy(s_queue, tmp, sizeof(au_track_t) * n);
        s_qn = n;
        s_qi = 0;
        s_offset = offset;
        unlock();
    }
    free(tmp);
    ESP_LOGI(TAG, "list mode %d offset %d: %d tracks", (int)mode, offset, n);
    return n;
}

/* first page of the list; false = nothing to play */
static bool load_first(void)
{
    int r = fetch_page(0);
    if (r == 0) {
        set_err(s_mode == M_FAV ? TR("Избранное пусто", "No favourites yet")
                                : s_mode == M_SEARCH ? TR("Ничего не найдено", "Nothing found")
                                                     : TR("Список пуст", "The list is empty"));
    }
    return r > 0;
}

/* next page; past the end starts the list again */
static bool load_next_page(void)
{
    int off = s_offset + AU_QMAX;
    for (int tries = 0; tries < 3; tries++) {
        int r = fetch_page(off);
        if (r > 0) {
            return true;
        }
        if (r < 0) {
            return false;
        }
        if (off == 0) {
            break;
        }
        off = (s_mode == M_TREND && tries == 0) ? off + AU_QMAX : 0; /* a page may be all gated */
    }
    if (s_mode != M_TREND) {
        return load_first();
    }
    return false;
}

/* ------------------------------------------------------------------ play */

static void play_current(void)
{
    if (s_qi < 0 || s_qi >= s_qn) {
        return;
    }
    if (player_source() != SRC_AUDIUS) {
        set_state(AS_IDLE); /* switched to something else meanwhile */
        return;
    }
    lock();
    s_cur = s_queue[s_qi];
    unlock();
    if (s_cur.cover[0]) {
        logo_cover_request(s_cur.cover);
    } else {
        logo_cover_clear();
    }
    /* names the track for the player, which asks au_stream_pick() for the address to open */
    char base[AU_CUSTOM_LEN];
    char url[AU_CUSTOM_LEN + 80];
    api_base(base, sizeof(base));
    snprintf(url, sizeof(url), "%s/v1/tracks/%s/stream?app_name=" AU_APP, base, s_cur.id);
    s_gen_play = player_play_audius(url, s_cur.title, s_cur.artist);
    set_state(AS_IDLE);
    ESP_LOGI(TAG, "play %s - %s (%s)", s_cur.artist, s_cur.title, s_cur.id);
}

static void start_list(au_mode_t mode)
{
    if (!ready_for_net()) {
        return;
    }
    set_state(AS_LOADING);
    lock();
    s_mode = mode;
    unlock();
    if (load_first()) {
        play_current();
    }
}

static void do_next(void)
{
    if (!ready_for_net()) {
        return;
    }
    if (s_qn <= 0) {
        start_list(s_mode);
        return;
    }
    if (s_qi + 1 >= s_qn) {
        set_state(AS_LOADING);
        if (!load_next_page()) {
            if (s_state == AS_LOADING) {
                set_err(TR("Не удалось получить список", "Could not get the list"));
            }
            return;
        }
    } else {
        lock();
        s_qi++;
        unlock();
    }
    play_current();
}

static void do_prev(void)
{
    if (!ready_for_net()) {
        return;
    }
    int pos = 0, dur = 0, pm = -1;
    bool early = !owns() || !player_track_pos(&pos, &dur, &pm) || pos < 4000;
    if (early && s_qi > 0) {
        lock();
        s_qi--;
        unlock();
    }
    play_current();
}

static void do_like(void)
{
    if (!s_cur.id[0]) {
        return;
    }
    lock();
    int i = fav_find(s_cur.id);
    if (i >= 0) {
        memmove(s_favs[i], s_favs[i + 1], (size_t)(s_nfav - i - 1) * AU_ID_LEN);
        s_nfav--;
    } else {
        if (s_nfav >= AU_FAV_MAX) { /* full: the oldest goes */
            memmove(s_favs[0], s_favs[1], (size_t)(AU_FAV_MAX - 1) * AU_ID_LEN);
            s_nfav--;
        }
        strlcpy(s_favs[s_nfav++], s_cur.id, AU_ID_LEN);
    }
    unlock();
    ESP_LOGI(TAG, "%s %s (%d favourites)", i >= 0 ? "unlike" : "like", s_cur.id, s_nfav);
    prefs_save();
}

static void au_task(void *arg)
{
    (void)arg;
    for (;;) {
        int cmd = 0;
        if (xQueueReceive(s_q, &cmd, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        switch (cmd) {
        case C_WAVE:
            start_list(M_TREND);
            break;
        case C_FAV:
            start_list(M_FAV);
            break;
        case C_SEARCH:
            start_list(M_SEARCH);
            break;
        case C_PLAY:
            if (s_qi >= 0 && s_qi < s_qn && ready_for_net()) {
                play_current();
            } else {
                start_list(s_mode);
            }
            break;
        case C_NEXT:
        case C_EOF:
            do_next();
            break;
        case C_PREV:
            do_prev();
            break;
        case C_RESTART:
            if (s_qi >= 0 && s_qi < s_qn && ready_for_net()) {
                play_current();
            }
            break;
        case C_LIKE:
            do_like();
            break;
        default:
            if (cmd >= C_AT && cmd < C_AT + AU_QMAX && cmd - C_AT < s_qn && ready_for_net()) {
                lock();
                s_qi = cmd - C_AT;
                unlock();
                play_current();
            }
            break;
        }
        learn_nodes(); /* once, after the music has started */
    }
}

static void post(int cmd)
{
    if (s_q) {
        xQueueSend(s_q, &cmd, 0);
    }
}

/* ------------------------------------------------------------------ public */

esp_err_t au_start(void)
{
    if (s_q) {
        return ESP_OK;
    }
    cJSON_Hooks hooks = {.malloc_fn = ps_malloc, .free_fn = free};
    cJSON_InitHooks(&hooks);
    s_mux = xSemaphoreCreateMutex();
    s_q = xQueueCreate(8, sizeof(int));
    if (!s_mux || !s_q) {
        return ESP_ERR_NO_MEM;
    }
    for (size_t i = 0; i < sizeof(k_nodes) / sizeof(k_nodes[0]); i++) {
        node_add(k_nodes[i]);
    }
    prefs_load();
    ESP_LOGI(TAG, "genre %s, %d favourites", k_genres[s_genre][0] ? k_genres[s_genre] : "all", s_nfav);
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(au_task, "audius", 10240, NULL, NR_PRIO_NET, NULL, NR_CORE_NET,
                                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void au_wave(void)
{
    take_source();
    post(C_WAVE);
}

void au_set_genre(int idx)
{
    if (idx < 0 || idx >= AU_GENRES) {
        return;
    }
    s_genre = idx;
    prefs_save();
    au_wave();
}

void au_genre_next(void)
{
    /* first press while another source plays: trending of the saved genre;
     * then genre after genre, after the last one the favourites (if any) */
    if (player_source() != SRC_AUDIUS || s_mode == M_SEARCH) {
        au_wave();
        return;
    }
    if (s_mode == M_FAV) {
        au_set_genre(0);
        return;
    }
    if (s_genre == AU_GENRES - 1 && s_nfav > 0) {
        au_favs();
        return;
    }
    au_set_genre((s_genre + 1) % AU_GENRES);
}

void au_favs(void)
{
    take_source();
    post(C_FAV);
}

void au_search(const char *query)
{
    if (!query) {
        return;
    }
    while (*query == ' ') {
        query++;
    }
    if (!query[0]) {
        return;
    }
    lock();
    strlcpy(s_query, query, sizeof(s_query));
    unlock();
    take_source();
    post(C_SEARCH);
}

void au_play_at(int idx)
{
    if (idx < 0 || idx >= AU_QMAX) {
        return;
    }
    take_source();
    post(C_AT + idx);
}

void au_pp(void)
{
    if (owns() && player_is_paused()) {
        player_resume();
        return;
    }
    if (owns() && player_is_playing()) {
        player_pause();
        return;
    }
    take_source();
    post(C_PLAY);
}

void au_stop(void)
{
    if (owns() || player_source() == SRC_AUDIUS) {
        player_stop();
    }
    s_gen_play = 0;
    if (s_state == AS_LOADING) {
        set_state(AS_IDLE);
    }
}

void au_next(void)
{
    s_sfail = 0;
    take_source();
    post(C_NEXT);
}

void au_prev(void)
{
    s_sfail = 0;
    take_source();
    post(C_PREV);
}

void au_restart(void)
{
    take_source();
    post(C_RESTART);
}

void au_like(void)
{
    post(C_LIKE);
}

void au_power(bool on)
{
    if (on) {
        take_source();
        post(C_PLAY);
    } else {
        au_stop();
    }
}

int au_genre_count(void)
{
    return AU_GENRES;
}

int au_genre(void)
{
    return s_genre;
}

const char *au_genre_name(int idx)
{
    if (idx < 0 || idx >= AU_GENRES) {
        return "";
    }
    return idx == 0 ? TR("Все жанры", "All genres") : k_genres[idx];
}

const char *au_mode_label(void)
{
    if (s_mode == M_FAV) {
        return TR("Избранное", "Favourites");
    }
    if (s_mode == M_SEARCH) {
        return TR("Поиск", "Search");
    }
    return au_genre_name(s_genre);
}

void au_track_eof(void)
{
    s_sfail = 0;
    post(C_EOF);
}

/* no address of the track opened (code: last HTTP answer, 0 = no connection): next track;
 * stop after a run of refusals, sooner when nothing answers (each try takes seconds) */
void au_stream_failed(int code)
{
    ESP_LOGW(TAG, "track refused: HTTP %d", code);
    s_sfail += code > 0 ? 1 : 2;
    if (s_sfail >= 5) {
        s_sfail = 0;
        set_err(code > 0 ? TR("Треки не открываются", "Tracks do not open")
                         : TR("Нет связи с серверами Audius", "Audius servers do not answer"));
        return;
    }
    post(C_NEXT);
}

bool au_playing(void)
{
    return owns() && player_is_playing();
}

bool au_liked(void)
{
    bool r;
    lock();
    r = s_cur.id[0] && fav_find(s_cur.id) >= 0;
    unlock();
    return r;
}

const char *au_status_text(void)
{
    if (s_state == AS_LOADING) {
        return TR("Загрузка...", "Loading...");
    }
    if (s_state == AS_ERROR && s_err[0]) {
        return s_err;
    }
    if (owns()) {
        if (player_is_paused()) {
            return TR("Пауза", "Paused");
        }
        if (player_is_playing()) {
            return TR("Играет", "Playing");
        }
    }
    return TR("Остановлено", "Stopped");
}

static size_t put_json_str(char *buf, size_t len, size_t cap, const char *s)
{
    if (len + 2 >= cap) {
        return len;
    }
    buf[len++] = '"';
    for (; s && *s && len + 7 < cap; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch == '"' || ch == '\\') {
            buf[len++] = '\\';
            buf[len++] = (char)ch;
        } else if (ch < 0x20) {
            len += (size_t)snprintf(buf + len, cap - len, "\\u%04x", ch);
        } else {
            buf[len++] = (char)ch;
        }
    }
    buf[len++] = '"';
    buf[len] = 0;
    return len;
}

#define PUT(...)                                                        \
    do {                                                                \
        if (len < n) {                                                  \
            len += (size_t)snprintf(buf + len, n - len, __VA_ARGS__);   \
        }                                                               \
    } while (0)

void au_status_json(char *buf, size_t n)
{
    if (!buf || n < 256) {
        return;
    }
    const char *state = "stopped";
    if (s_state == AS_LOADING) {
        state = "loading";
    } else if (s_state == AS_ERROR) {
        state = "error";
    } else if (owns()) {
        state = player_is_paused() ? "paused" : (player_is_playing() ? "playing" : "stopped");
    }
    int pos = 0, dur = 0, pm = -1;
    if (owns()) {
        (void)player_track_pos(&pos, &dur, &pm);
    }
    bool liked = au_liked();
    au_track_t *cur = heap_caps_malloc(sizeof(au_track_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!cur) {
        snprintf(buf, n, "{}");
        return;
    }
    lock();
    *cur = s_cur;
    unlock();
    char cover[200];
    strlcpy(cover, cur->cover, sizeof(cover));
    char *sz = strstr(cover, "150x150");
    if (sz) {
        memcpy(sz, "480x480", 7); /* the web page shows a bigger one */
    }
    if (dur <= 0) {
        dur = cur->dur_s * 1000;
    }
    const char *modes[] = {"trend", "fav", "search"};
    size_t len = (size_t)snprintf(buf, n, "{\"state\":\"%s\",\"source\":%s,\"mode\":\"%s\",\"genre\":%d,\"favs\":%d,\"status\":",
                                  state, player_source() == SRC_AUDIUS ? "true" : "false", modes[s_mode], s_genre,
                                  s_nfav);
    len = put_json_str(buf, len, n, au_status_text());
    PUT(",\"title\":");
    len = put_json_str(buf, len, n, cur->title);
    PUT(",\"artist\":");
    len = put_json_str(buf, len, n, cur->artist);
    PUT(",\"cover\":");
    len = put_json_str(buf, len, n, cover);
    PUT(",\"id\":");
    len = put_json_str(buf, len, n, cur->id);
    free(cur);
    char host[AU_CUSTOM_LEN];
    bool custom = api_base(host, sizeof(host));
    PUT(",\"custom\":%s,\"host\":", custom ? "true" : "false");
    len = put_json_str(buf, len, n, host);
    PUT(",\"liked\":%s,\"pos\":%d,\"dur\":%d,\"vol\":%d,\"genres\":[", liked ? "true" : "false", pos, dur,
        player_volume());
    for (int i = 0; i < AU_GENRES; i++) {
        PUT(i ? "," : "");
        len = put_json_str(buf, len, n, au_genre_name(i));
    }
    PUT("],\"qi\":%d,\"queue\":[", player_source() == SRC_AUDIUS ? s_qi : -1);
    lock();
    for (int i = 0; i < s_qn && len + 400 < n; i++) {
        PUT(i ? ",[" : "[");
        len = put_json_str(buf, len, n, s_queue[i].artist);
        PUT(",");
        len = put_json_str(buf, len, n, s_queue[i].title);
        PUT(",%d]", s_queue[i].dur_s);
    }
    unlock();
    PUT("]}");
}
