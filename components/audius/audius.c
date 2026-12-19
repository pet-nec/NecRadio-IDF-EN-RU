/* Audius: trending by genre, search and local favourites, played as SRC_AUDIUS.
 *
 * API (https://api.audius.co/v1, no key, app_name only identifies the client):
 *   GET /tracks/trending?time=week&genre=<g>&limit=&offset=
 *   GET /tracks/search?query=<q>&limit=&offset=
 *   GET /tracks?id=<a>&id=<b>...                 (favourites)
 *   GET /tracks/<id>/stream?app_name=   -> 302 content node -> 307 storage, MP3 320 kbps,
 *                                          Range works (the player resumes cut tracks)
 * Gated (premium / follow-to-unlock) and unstreamable tracks are skipped. */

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
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "logo.h"
#include "nr_flash.h"
#include "nr_lang.h"
#include "nvs.h"
#include "player.h"
#include "wifi_sta.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "audius";

#define AU_API     "https://api.audius.co/v1"
#define AU_APP     "NecRadio"
#define AU_BUF_SZ  (224 * 1024) /* ~7 KB of JSON per track */
#define AU_QMAX    16
#define AU_FAV_MAX 48
#define AU_ID_LEN  16
#define AU_MAX_DUR (20 * 60)    /* longer = DJ sets / podcasts, skipped in trending */
#define AU_NVS     "audius"

typedef struct {
    char id[AU_ID_LEN];
    char title[96];
    char artist[64];
    char cover[200]; /* 150x150 artwork */
    int dur_s;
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
    size_t n = 0;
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

/* GET into a fresh PSRAM buffer (caller frees). Returns the HTTP status, -1 = no answer. */
static int http_get(const char *url, char **out)
{
    *out = NULL;
    char *buf = heap_caps_malloc(AU_BUF_SZ, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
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
            .user_agent = AU_APP,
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
        snprintf(url, 1024, AU_API "/tracks/trending?time=week&limit=%d&offset=%d%s&app_name=" AU_APP, AU_QMAX,
                 offset, g);
    } else if (mode == M_SEARCH) {
        char q[300];
        lock();
        url_enc(s_query, q, sizeof(q));
        unlock();
        snprintf(url, 1024, AU_API "/tracks/search?query=%s&limit=%d&offset=%d&app_name=" AU_APP, q, AU_QMAX,
                 offset);
    } else {
        int len = snprintf(url, 1024, AU_API "/tracks?app_name=" AU_APP);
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
    int st = http_get(url, &body);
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
    char url[160];
    snprintf(url, sizeof(url), AU_API "/tracks/%s/stream?app_name=" AU_APP, s_cur.id);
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

/* the stream link was refused (4xx): next track; stop after a run of refusals */
void au_stream_failed(int code)
{
    ESP_LOGW(TAG, "track refused: HTTP %d", code);
    if (++s_sfail >= 5) {
        s_sfail = 0;
        set_err(TR("Треки не открываются", "Tracks do not open"));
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
