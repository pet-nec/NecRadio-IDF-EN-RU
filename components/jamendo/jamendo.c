/* Jamendo: popular tracks by genre, search and local favourites, played as SRC_JAMENDO.
 *
 * API v3.0 (https://api.jamendo.com/v3.0, client_id = a free key from devportal.jamendo.com,
 * kept in NVS and set from the web page):
 *   GET /tracks/?order=popularity_week&tags=<tag>&limit=&offset=   (popular of the week)
 *   GET /tracks/?search=<q>&limit=&offset=
 *   GET /tracks/?id=<a>+<b>...                                       (favourites)
 *   GET /artists/locations/?location_country=<ISO 3166-1 alpha-3>       (country: the
 *       tracks have no country, their artists do; the popular-of-the-week list then
 *       asks for &artist_id=<a>+<b>... of those artists, the genre tag still applies)
 * Every answer: {"headers":{"status":"success"|"failed","code":n,"error_message":".."},
 * "results":[{id, name, artist_name, duration, audio, image, ...}]}. An error is still
 * HTTP 200 with status "failed" (code 5 = bad client_id).
 * "audio" is the MP3 stream (audioformat=mp32, VBR ~192 kbps) on storage.jamendo.com. */

#include "jamendo.h"

#include "app_cores.h"
#include "app_features.h"
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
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

static const char *TAG = "jamendo";

#define JA_API     "https://api.jamendo.com/v3.0"
#define JA_APP     "NecRadio"
#define JA_BUF_SZ  (192 * 1024) /* ~5 KB of JSON per track (the waveform is in it) */
#define JA_CID_LEN 40
/* a build-time key may be put here; the one saved from the web page wins */
#ifndef JA_CLIENT_ID
#define JA_CLIENT_ID ""
#endif
#define JA_QMAX    16
#define JA_FAV_MAX 48
#define JA_ID_LEN  16
#define JA_MAX_DUR (20 * 60)    /* longer = DJ sets / podcasts, skipped in trending */
#define JA_NVS     "jamendo"

typedef struct {
    char id[JA_ID_LEN];
    char title[96];
    char artist[64];
    char cover[200]; /* 200 px album art */
    char audio[256]; /* stream link from the API */
    int dur_s;
} ja_track_t;

typedef enum { M_TREND = 0, M_FAV, M_SEARCH } ja_mode_t;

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

typedef enum { JS_IDLE = 0, JS_LOADING, JS_ERROR } ja_state_t;

/* shown name and the Jamendo tag behind it ("" = all genres) */
static const char *const k_genres[] = {
    "", "Lounge", "Chillout", "Electronic", "Ambient", "Pop", "Rock", "Hip-Hop", "Jazz",
    "Classical", "Soundtrack", "Dance", "Metal", "Reggae", "Folk", "World",
};
static const char *const k_tags[] = {
    "", "lounge", "chillout", "electronic", "ambient", "pop", "rock", "hiphop", "jazz",
    "classical", "soundtrack", "dance", "metal", "reggae", "folk", "world",
};
#define JA_GENRES ((int)(sizeof(k_genres) / sizeof(k_genres[0])))
_Static_assert(sizeof(k_genres) == sizeof(k_tags), "one tag per genre");

/* artist location filter: code for the API, names for the screen / web ("" = any) */
typedef struct {
    const char *code, *ru, *en;
} ja_country_t;
static const ja_country_t k_countries[] = {
    {"", "Все страны", "All countries"},
    {"RUS", "Россия", "Russia"},
    {"UKR", "Украина", "Ukraine"},
    {"BLR", "Беларусь", "Belarus"},
    {"KAZ", "Казахстан", "Kazakhstan"},
    {"MDA", "Молдова", "Moldova"},
    {"USA", "США", "USA"},
    {"GBR", "Великобритания", "United Kingdom"},
    {"DEU", "Германия", "Germany"},
    {"FRA", "Франция", "France"},
    {"ITA", "Италия", "Italy"},
    {"ESP", "Испания", "Spain"},
    {"PRT", "Португалия", "Portugal"},
    {"NLD", "Нидерланды", "Netherlands"},
    {"POL", "Польша", "Poland"},
    {"SWE", "Швеция", "Sweden"},
    {"FIN", "Финляндия", "Finland"},
    {"GRC", "Греция", "Greece"},
    {"TUR", "Турция", "Turkey"},
    {"CAN", "Канада", "Canada"},
    {"MEX", "Мексика", "Mexico"},
    {"BRA", "Бразилия", "Brazil"},
    {"ARG", "Аргентина", "Argentina"},
    {"JPN", "Япония", "Japan"},
    {"IND", "Индия", "India"},
    {"AUS", "Австралия", "Australia"},
};
#define JA_COUNTRIES ((int)(sizeof(k_countries) / sizeof(k_countries[0])))
#define JA_ART_MAX 40 /* artists of a country asked for in one track list */

static QueueHandle_t s_q;
static SemaphoreHandle_t s_mux;

EXT_RAM_BSS_ATTR static ja_track_t s_queue[JA_QMAX];
static int s_qn;
static int s_qi = -1;
static ja_mode_t s_mode;
static int s_offset;      /* page of s_queue in the trending / search / favourites list */
static int s_genre = 1;   /* Lounge */
static int s_country;     /* 0 = any */
EXT_RAM_BSS_ATTR static char s_art_ids[JA_ART_MAX * 12]; /* "a+b+c" of s_art_for */
static int s_art_for = -1;                               /* country of s_art_ids */
EXT_RAM_BSS_ATTR static char s_label[96];
static char s_cid[JA_CID_LEN];
EXT_RAM_BSS_ATTR static char s_query[96];
EXT_RAM_BSS_ATTR static char s_favs[JA_FAV_MAX][JA_ID_LEN];
static int s_nfav;

EXT_RAM_BSS_ATTR static ja_track_t s_cur;
static volatile uint32_t s_gen_play;
static volatile ja_state_t s_state;
EXT_RAM_BSS_ATTR static char s_err[80];
static volatile int s_sfail;   /* refused links in a row */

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
    s_state = JS_ERROR;
    unlock();
    ESP_LOGW(TAG, "%s", e);
}

static void set_state(ja_state_t st)
{
    lock();
    s_state = st;
    if (st != JS_ERROR) {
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
    return s_gen_play != 0 && player_gen() == s_gen_play && player_source() == SRC_JAMENDO;
}

static void take_source(void)
{
    if (!nr_svc_on(SRC_JAMENDO)) {
        return; /* nothing starts: the play call is refused as well */
    }
    if (player_source() != SRC_JAMENDO) {
        player_exclusive_source(SRC_JAMENDO);
        player_set_source(SRC_JAMENDO);
    }
}

/* right after boot (autoplay / resume) Wi-Fi may still be connecting: wait a while */
static bool ready_for_net(void)
{
    if (!wifi_sta_ready()) {
        set_state(JS_LOADING);
        for (int i = 0; i < 50 && !wifi_sta_ready() && player_source() == SRC_JAMENDO; i++) {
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
    if (nvs_open(JA_NVS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    uint8_t g = 0;
    if (nvs_get_u8(h, "genre", &g) == ESP_OK && g < JA_GENRES) {
        s_genre = g;
    }
    if (nvs_get_u8(h, "country", &g) == ESP_OK && g < JA_COUNTRIES) {
        s_country = g;
    }
    size_t cn = sizeof(s_cid);
    if (nvs_get_str(h, "cid", s_cid, &cn) != ESP_OK) {
        s_cid[0] = 0;
    }
    size_t n = 0;
    if (nvs_get_str(h, "fav", NULL, &n) == ESP_OK && n > 1) {
        char *buf = ps_malloc(n);
        if (buf && nvs_get_str(h, "fav", buf, &n) == ESP_OK) {
            char *save = NULL;
            for (char *t = strtok_r(buf, ",", &save); t && s_nfav < JA_FAV_MAX; t = strtok_r(NULL, ",", &save)) {
                if (t[0] && strlen(t) < JA_ID_LEN && fav_find(t) < 0) {
                    strlcpy(s_favs[s_nfav++], t, JA_ID_LEN);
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
    if (nvs_open(JA_NVS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_u8(h, "genre", (uint8_t)s_genre);
    nvs_set_u8(h, "country", (uint8_t)s_country);
    lock();
    char cid[JA_CID_LEN];
    strlcpy(cid, s_cid, sizeof(cid));
    unlock();
    if (cid[0]) {
        nvs_set_str(h, "cid", cid);
    } else {
        nvs_erase_key(h, "cid");
    }
    char *buf = ps_malloc(JA_FAV_MAX * JA_ID_LEN + 1);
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

/* the jamendo task stack is in PSRAM: flash writes go through an internal-RAM task */
static void prefs_save(void)
{
    nr_flash_call(prefs_write, NULL);
}

/* ------------------------------------------------------------------ HTTP */

/* GET into a fresh PSRAM buffer (caller frees). Returns the HTTP status, -1 = no answer. */
static int http_get(const char *url, char **out)
{
    *out = NULL;
    char *buf = heap_caps_malloc(JA_BUF_SZ, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        return -1;
    }
    int status = -1;
    for (int attempt = 0; attempt < 2 && status < 0; attempt++) {
        esp_http_client_config_t cfg = {
            .url = url,
            .timeout_ms = 15000,
            .buffer_size = 4096,
            .buffer_size_tx = 1536,
            .user_agent = JA_APP,
            .keep_alive_enable = false,
            .crt_bundle_attach = esp_crt_bundle_attach,
        };
        esp_http_client_handle_t c = esp_http_client_init(&cfg);
        if (!c) {
            break;
        }
        esp_http_client_set_header(c, "Accept", "application/json");
        esp_err_t err = esp_http_client_open(c, 0);
        if (err == ESP_OK && esp_http_client_fetch_headers(c) < 0 && esp_http_client_get_status_code(c) <= 0) {
            err = ESP_FAIL;
        }
        if (err == ESP_OK) {
            status = esp_http_client_get_status_code(c);
            int n = 0;
            while (n < JA_BUF_SZ - 1) {
                int r = esp_http_client_read(c, buf + n, JA_BUF_SZ - 1 - n);
                if (r <= 0) {
                    break;
                }
                n += r;
            }
            buf[n] = 0;
            if (n >= JA_BUF_SZ - 1) {
                ESP_LOGW(TAG, "answer cut at %d bytes", n);
            }
        } else {
            ESP_LOGW(TAG, "GET: %s", esp_err_to_name(err));
        }
        esp_http_client_close(c);
        esp_http_client_cleanup(c);
        if (status < 0) {
            vTaskDelay(pdMS_TO_TICKS(1500));
        }
    }
    *out = buf;
    return status;
}

/* ------------------------------------------------------------------ queue */

static bool track_usable(const cJSON *tr, bool trending)
{
    const cJSON *a = cJSON_GetObjectItemCaseSensitive(tr, "audio");
    if (!cJSON_IsString(a) || !a->valuestring || strncmp(a->valuestring, "http", 4) != 0) {
        return false;
    }
    const cJSON *d = cJSON_GetObjectItemCaseSensitive(tr, "duration");
    if (trending && cJSON_IsNumber(d) && d->valuedouble > JA_MAX_DUR) {
        return false;
    }
    return true;
}

/* client_id for a request: the saved one, else the build-time one */
static void cur_cid(char *out, size_t n)
{
    lock();
    strlcpy(out, s_cid[0] ? s_cid : JA_CLIENT_ID, n);
    unlock();
}

/* true = the API answered "success"; otherwise the error is shown */
static bool api_ok(const cJSON *root)
{
    const cJSON *hd = cJSON_GetObjectItemCaseSensitive(root, "headers");
    const cJSON *hs = cJSON_GetObjectItemCaseSensitive(hd, "status");
    if (!cJSON_IsString(hs) || !hs->valuestring || strcmp(hs->valuestring, "success") == 0) {
        return true;
    }
    const cJSON *hc = cJSON_GetObjectItemCaseSensitive(hd, "code");
    int code = cJSON_IsNumber(hc) ? (int)hc->valuedouble : -1;
    char em[120];
    jstr(hd, "error_message", em, sizeof(em));
    ESP_LOGW(TAG, "API error %d: %s", code, em);
    if (code == 5) {
        set_err(TR("Неверный client_id Jamendo", "Wrong Jamendo client_id"));
    } else {
        char m[80];
        snprintf(m, sizeof(m), TR("Ошибка Jamendo %d", "Jamendo error %d"), code);
        set_err(m);
    }
    return false;
}

static void http_err(int st)
{
    if (st < 0) {
        set_err(TR("Нет связи с Jamendo", "No connection to Jamendo"));
    } else {
        char m[80];
        snprintf(m, sizeof(m), TR("Jamendo недоступен (HTTP %d)", "Jamendo unavailable (HTTP %d)"), st);
        set_err(m);
    }
}

/* the popular artists of the chosen country into s_art_ids (once per country);
 * false = error or no artist there (the message is set) */
static bool load_country_artists(const char *cid)
{
    int cn = s_country;
    if (cn <= 0 || cn >= JA_COUNTRIES || s_art_for == cn) {
        return true;
    }
    char url[256];
    cJSON *root = NULL;
    /* "order" is tried first; an API that refuses it gets the plain request */
    for (int pass = 0; pass < 2 && !root; pass++) {
        snprintf(url, sizeof(url), JA_API "/artists/locations/?client_id=%s&format=json&limit=%d&location_country=%s%s",
                 cid, JA_ART_MAX, k_countries[cn].code, pass == 0 ? "&order=popularity_total" : "");
        char *body = NULL;
        int st = http_get(url, &body);
        if (st != 200) {
            ESP_LOGW(TAG, "artists: HTTP %d", st);
            free(body);
            http_err(st);
            return false;
        }
        root = cJSON_Parse(body);
        free(body);
        if (!root) {
            set_err(TR("Неверный ответ Jamendo", "Bad answer from Jamendo"));
            return false;
        }
        const cJSON *hs = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root, "headers"), "status");
        if (pass == 0 && cJSON_IsString(hs) && hs->valuestring && strcmp(hs->valuestring, "success") != 0) {
            cJSON_Delete(root);
            root = NULL;
        }
    }
    if (!api_ok(root)) {
        cJSON_Delete(root);
        return false;
    }
    char ids[sizeof(s_art_ids)];
    size_t o = 0;
    int k = 0;
    const cJSON *it;
    cJSON_ArrayForEach(it, cJSON_GetObjectItemCaseSensitive(root, "results"))
    {
        char id[16];
        jstr(it, "id", id, sizeof(id));
        if (!id[0] || o + strlen(id) + 2 >= sizeof(ids)) {
            continue;
        }
        o += (size_t)snprintf(ids + o, sizeof(ids) - o, "%s%s", k ? "+" : "", id);
        k++;
    }
    cJSON_Delete(root);
    ESP_LOGI(TAG, "%d artists from %s", k, k_countries[cn].code);
    if (k == 0) {
        set_err(TR("Нет музыкантов из этой страны", "No artists from this country"));
        return false;
    }
    lock();
    strlcpy(s_art_ids, ids, sizeof(s_art_ids));
    s_art_for = cn;
    unlock();
    return true;
}

/* one page of the current list into s_queue; 0 tracks = end of the list, -1 = error */
static int fetch_page(int offset)
{
    char cid[JA_CID_LEN];
    cur_cid(cid, sizeof(cid));
    if (!cid[0]) {
        set_err(TR("Нужен client_id Jamendo (веб-страница)", "Jamendo client_id needed (web page)"));
        return -1;
    }
    ja_mode_t mode = s_mode;
    if (mode == M_TREND && !load_country_artists(cid)) {
        return -1;
    }
    char *url = heap_caps_malloc(1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!url) {
        return -1;
    }
    int len = snprintf(url, 1024,
                       JA_API "/tracks/?client_id=%s&format=json&limit=%d&offset=%d&audioformat=mp32&imagesize=200",
                       cid, JA_QMAX, offset);
    if (mode == M_TREND) {
        len += snprintf(url + len, 1024 - len, "&order=popularity_week");
        if (s_genre > 0) {
            len += snprintf(url + len, 1024 - len, "&tags=%s", k_tags[s_genre]);
        }
        if (s_country > 0) {
            lock();
            len += snprintf(url + len, 1024 - len, "&artist_id=%s", s_art_ids);
            unlock();
        }
    } else if (mode == M_SEARCH) {
        char q[300];
        lock();
        url_enc(s_query, q, sizeof(q));
        unlock();
        len += snprintf(url + len, 1024 - len, "&search=%s&order=relevance", q);
    } else {
        /* favourites: page by page of the local list; ids joined by '+' (a space) */
        len = snprintf(url, 1024, JA_API "/tracks/?client_id=%s&format=json&limit=%d&audioformat=mp32&imagesize=200&id=",
                       cid, JA_QMAX);
        int k = 0;
        lock();
        for (int i = offset; i < s_nfav && k < JA_QMAX && len < 1000 - JA_ID_LEN; i++, k++) {
            len += snprintf(url + len, 1024 - len, "%s%s", k ? "+" : "", s_favs[i]);
        }
        unlock();
        if (k == 0) {
            free(url);
            return 0;
        }
    }
    char *body = NULL;
    int st = http_get(url, &body);
    free(url);
    if (st != 200) {
        ESP_LOGW(TAG, "list: HTTP %d", st);
        free(body);
        http_err(st);
        return -1;
    }
    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!root) {
        set_err(TR("Неверный ответ Jamendo", "Bad answer from Jamendo"));
        return -1;
    }
    /* errors come as HTTP 200 with headers.status = "failed" */
    if (!api_ok(root)) {
        cJSON_Delete(root);
        return -1;
    }
    ja_track_t *tmp = heap_caps_calloc(JA_QMAX, sizeof(ja_track_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!tmp) {
        cJSON_Delete(root);
        return -1;
    }
    int n = 0;
    const cJSON *it;
    cJSON_ArrayForEach(it, cJSON_GetObjectItemCaseSensitive(root, "results"))
    {
        if (n >= JA_QMAX) {
            break;
        }
        if (!track_usable(it, mode == M_TREND)) {
            continue;
        }
        ja_track_t *t = &tmp[n];
        jstr(it, "id", t->id, sizeof(t->id));
        if (!t->id[0]) {
            continue;
        }
        jstr(it, "name", t->title, sizeof(t->title));
        jstr(it, "artist_name", t->artist, sizeof(t->artist));
        jstr(it, "image", t->cover, sizeof(t->cover));
        if (!t->cover[0]) {
            jstr(it, "album_image", t->cover, sizeof(t->cover));
        }
        jstr(it, "audio", t->audio, sizeof(t->audio));
        const cJSON *d = cJSON_GetObjectItemCaseSensitive(it, "duration");
        t->dur_s = cJSON_IsNumber(d) ? (int)d->valuedouble : 0;
        n++;
    }
    cJSON_Delete(root);
    if (mode == M_TREND) {
        for (int i = n - 1; i > 0; i--) { /* a fresh order every time */
            int j = (int)(esp_random() % (uint32_t)(i + 1));
            ja_track_t x = tmp[i];
            tmp[i] = tmp[j];
            tmp[j] = x;
        }
    }
    if (n > 0) {
        lock();
        memcpy(s_queue, tmp, sizeof(ja_track_t) * n);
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
                                : s_country > 0      ? TR("Нет треков: смените жанр или страну",
                                                          "No tracks: change the genre or the country")
                                                     : TR("Список пуст", "The list is empty"));
    }
    return r > 0;
}

/* next page; past the end starts the list again */
static bool load_next_page(void)
{
    int off = s_offset + JA_QMAX;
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
        off = (s_mode == M_TREND && tries == 0) ? off + JA_QMAX : 0; /* a page may be all gated */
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
    if (player_source() != SRC_JAMENDO) {
        set_state(JS_IDLE); /* switched to something else meanwhile */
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
    char url[256];
    if (s_cur.audio[0]) {
        strlcpy(url, s_cur.audio, sizeof(url));
    } else {
        snprintf(url, sizeof(url), "https://prod-1.storage.jamendo.com/?trackid=%s&format=mp32", s_cur.id);
    }
    s_gen_play = player_play_jamendo(url, s_cur.title, s_cur.artist);
    set_state(JS_IDLE);
    ESP_LOGI(TAG, "play %s - %s (%s)", s_cur.artist, s_cur.title, s_cur.id);
}

static void start_list(ja_mode_t mode)
{
    if (!ready_for_net()) {
        return;
    }
    set_state(JS_LOADING);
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
        set_state(JS_LOADING);
        if (!load_next_page()) {
            if (s_state == JS_LOADING) {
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
        memmove(s_favs[i], s_favs[i + 1], (size_t)(s_nfav - i - 1) * JA_ID_LEN);
        s_nfav--;
    } else {
        if (s_nfav >= JA_FAV_MAX) { /* full: the oldest goes */
            memmove(s_favs[0], s_favs[1], (size_t)(JA_FAV_MAX - 1) * JA_ID_LEN);
            s_nfav--;
        }
        strlcpy(s_favs[s_nfav++], s_cur.id, JA_ID_LEN);
    }
    unlock();
    ESP_LOGI(TAG, "%s %s (%d favourites)", i >= 0 ? "unlike" : "like", s_cur.id, s_nfav);
    prefs_save();
}

static void ja_task(void *arg)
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
            if (cmd >= C_AT && cmd < C_AT + JA_QMAX && cmd - C_AT < s_qn && ready_for_net()) {
                lock();
                s_qi = cmd - C_AT;
                unlock();
                play_current();
            }
            break;
        }
    }
}

static void post(int cmd)
{
    if (s_q) {
        xQueueSend(s_q, &cmd, 0);
    }
}

/* ------------------------------------------------------------------ public */

esp_err_t ja_start(void)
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
    prefs_load();
    ESP_LOGI(TAG, "genre %s, %d favourites, client_id %s", k_genres[s_genre][0] ? k_genres[s_genre] : "all", s_nfav,
             ja_has_client_id() ? "set" : "missing");
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(ja_task, "jamendo", 10240, NULL, NR_PRIO_NET, NULL, NR_CORE_NET,
                                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void ja_wave(void)
{
    take_source();
    post(C_WAVE);
}

void ja_set_genre(int idx)
{
    if (idx < 0 || idx >= JA_GENRES) {
        return;
    }
    s_genre = idx;
    prefs_save();
    ja_wave();
}

void ja_set_country(int idx)
{
    if (idx < 0 || idx >= JA_COUNTRIES) {
        return;
    }
    s_country = idx;
    prefs_save();
    ja_wave();
}

int ja_country_count(void)
{
    return JA_COUNTRIES;
}

int ja_country(void)
{
    return s_country;
}

const char *ja_country_name(int idx)
{
    if (idx < 0 || idx >= JA_COUNTRIES) {
        return "";
    }
    return TR(k_countries[idx].ru, k_countries[idx].en);
}

void ja_genre_next(void)
{
    /* first press while another source plays: trending of the saved genre;
     * then genre after genre, after the last one the favourites (if any) */
    if (player_source() != SRC_JAMENDO || s_mode == M_SEARCH) {
        ja_wave();
        return;
    }
    if (s_mode == M_FAV) {
        ja_set_genre(0);
        return;
    }
    if (s_genre == JA_GENRES - 1 && s_nfav > 0) {
        ja_favs();
        return;
    }
    ja_set_genre((s_genre + 1) % JA_GENRES);
}

void ja_favs(void)
{
    take_source();
    post(C_FAV);
}

void ja_search(const char *query)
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

void ja_play_at(int idx)
{
    if (idx < 0 || idx >= JA_QMAX) {
        return;
    }
    take_source();
    post(C_AT + idx);
}

void ja_pp(void)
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

void ja_stop(void)
{
    if (owns() || player_source() == SRC_JAMENDO) {
        player_stop();
    }
    s_gen_play = 0;
    if (s_state == JS_LOADING) {
        set_state(JS_IDLE);
    }
}

void ja_next(void)
{
    s_sfail = 0;
    take_source();
    post(C_NEXT);
}

void ja_prev(void)
{
    s_sfail = 0;
    take_source();
    post(C_PREV);
}

void ja_restart(void)
{
    take_source();
    post(C_RESTART);
}

void ja_like(void)
{
    post(C_LIKE);
}

void ja_power(bool on)
{
    if (on) {
        take_source();
        post(C_PLAY);
    } else {
        ja_stop();
    }
}

bool ja_set_client_id(const char *id)
{
    char v[JA_CID_LEN];
    size_t o = 0;
    for (; id && *id && o + 1 < sizeof(v); id++) {
        unsigned char ch = (unsigned char)*id;
        if (isalnum(ch)) { /* Jamendo keys are hex; spaces from a paste are dropped */
            v[o++] = (char)ch;
        } else if (ch > ' ') {
            return false;
        }
    }
    v[o] = 0;
    lock();
    strlcpy(s_cid, v, sizeof(s_cid));
    unlock();
    prefs_save();
    set_state(JS_IDLE);
    ESP_LOGI(TAG, "client_id %s", v[0] ? "saved" : "cleared");
    return true;
}

bool ja_has_client_id(void)
{
    return s_cid[0] || JA_CLIENT_ID[0];
}

int ja_genre_count(void)
{
    return JA_GENRES;
}

int ja_genre(void)
{
    return s_genre;
}

const char *ja_genre_name(int idx)
{
    if (idx < 0 || idx >= JA_GENRES) {
        return "";
    }
    return idx == 0 ? TR("Все жанры", "All genres") : k_genres[idx];
}

const char *ja_mode_label(void)
{
    if (s_mode == M_FAV) {
        return TR("Избранное", "Favourites");
    }
    if (s_mode == M_SEARCH) {
        return TR("Поиск", "Search");
    }
    if (s_country <= 0) {
        return ja_genre_name(s_genre);
    }
    snprintf(s_label, sizeof(s_label), "%s, %s", ja_genre_name(s_genre), ja_country_name(s_country));
    return s_label;
}

void ja_track_eof(void)
{
    s_sfail = 0;
    post(C_EOF);
}

/* the stream link was refused (4xx): next track; stop after a run of refusals */
void ja_stream_failed(int code)
{
    ESP_LOGW(TAG, "track refused: HTTP %d", code);
    if (++s_sfail >= 5) {
        s_sfail = 0;
        set_err(TR("Треки не открываются", "Tracks do not open"));
        return;
    }
    post(C_NEXT);
}

bool ja_playing(void)
{
    return owns() && player_is_playing();
}

bool ja_liked(void)
{
    bool r;
    lock();
    r = s_cur.id[0] && fav_find(s_cur.id) >= 0;
    unlock();
    return r;
}

const char *ja_status_text(void)
{
    if (s_state == JS_LOADING) {
        return TR("Загрузка...", "Loading...");
    }
    if (s_state == JS_ERROR && s_err[0]) {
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

void ja_status_json(char *buf, size_t n)
{
    if (!buf || n < 256) {
        return;
    }
    const char *state = "stopped";
    if (s_state == JS_LOADING) {
        state = "loading";
    } else if (s_state == JS_ERROR) {
        state = "error";
    } else if (owns()) {
        state = player_is_paused() ? "paused" : (player_is_playing() ? "playing" : "stopped");
    }
    int pos = 0, dur = 0, pm = -1;
    if (owns()) {
        (void)player_track_pos(&pos, &dur, &pm);
    }
    bool liked = ja_liked();
    ja_track_t *cur = heap_caps_malloc(sizeof(ja_track_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!cur) {
        snprintf(buf, n, "{}");
        return;
    }
    lock();
    *cur = s_cur;
    unlock();
    char cover[200];
    strlcpy(cover, cur->cover, sizeof(cover));
    char *sz = strstr(cover, "width=200");
    if (sz) {
        memcpy(sz, "width=500", 9); /* the web page shows a bigger one */
    }
    if (dur <= 0) {
        dur = cur->dur_s * 1000;
    }
    const char *modes[] = {"trend", "fav", "search"};
    size_t len = (size_t)snprintf(buf, n, "{\"state\":\"%s\",\"source\":%s,\"mode\":\"%s\",\"genre\":%d,\"favs\":%d,\"status\":",
                                  state, player_source() == SRC_JAMENDO ? "true" : "false", modes[s_mode], s_genre,
                                  s_nfav);
    len = put_json_str(buf, len, n, ja_status_text());
    PUT(",\"title\":");
    len = put_json_str(buf, len, n, cur->title);
    PUT(",\"artist\":");
    len = put_json_str(buf, len, n, cur->artist);
    PUT(",\"cover\":");
    len = put_json_str(buf, len, n, cover);
    PUT(",\"id\":");
    len = put_json_str(buf, len, n, cur->id);
    free(cur);
    PUT(",\"liked\":%s,\"pos\":%d,\"dur\":%d,\"vol\":%d,\"genres\":[", liked ? "true" : "false", pos, dur,
        player_volume());
    for (int i = 0; i < JA_GENRES; i++) {
        PUT(i ? "," : "");
        len = put_json_str(buf, len, n, ja_genre_name(i));
    }
    PUT("],\"country\":%d,\"countries\":[", s_country);
    for (int i = 0; i < JA_COUNTRIES; i++) {
        PUT(i ? "," : "");
        len = put_json_str(buf, len, n, ja_country_name(i));
    }
    PUT("],\"cid\":%s,\"qi\":%d,\"queue\":[", ja_has_client_id() ? "true" : "false",
        player_source() == SRC_JAMENDO ? s_qi : -1);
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
