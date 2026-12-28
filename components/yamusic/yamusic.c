/* Yandex Music: account link (OAuth device code), My Wave, direct MP3 links, likes and
 * wave feedback, played as the SRC_YANDEX source.
 *
 * API (api.music.yandex.net, "Authorization: OAuth <token>"):
 *   GET  /account/status                                  -> result.account.uid
 *   GET  /rotor/station/user:onyourwave/tracks?settings2=true[&queue=<last id>]
 *   POST /rotor/station/user:onyourwave/feedback?batch-id=  (radioStarted, trackStarted,
 *        trackFinished, skip)
 *   GET  /tracks/<id>/download-info -> downloadInfoUrl -> XML host/path/ts/s
 *        direct link https://<host>/get-mp3/<md5(salt + path[1:] + s)>/<ts><path>
 *   POST /users/<uid>/likes/tracks/add-multiple | remove   (track-ids=<id>)
 * OAuth (oauth.yandex.ru): POST /device/code, then POST /token (grant_type=device_code).
 * Needs a Yandex Music subscription: without one only 30 s previews are offered. */

#include "yamusic.h"

#include "app_cores.h"
#include "app_features.h"
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_rom_md5.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "logo.h"
#include "mbedtls/base64.h"
#include "mbedtls/md.h"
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
#include <time.h>

static const char *TAG = "yamusic";

#define YA_API       "https://api.music.yandex.net"
#define YA_OAUTH     "https://oauth.yandex.ru"
#define YA_CLIENT_ID "23cabbbdc6cd418abb4b39c32c41195d"
#define YA_CLIENT_SC "53bc75238f0c4d08a118e51fe9203300"
#define YA_SALT      "XGRlBW9FXlekgbPrRHuSiA"
#define YA_STATION   "user:onyourwave"
#define YA_FROM      "radio-mobile-user-onyourwave-default"
#define YA_BUF_SZ    (192 * 1024)
#define YA_QMAX      12  /* tracks taken from one answer */
#define YA_LMAX      50  /* track list: played ones (for "previous") and the next ones */
#define YA_NVS       "yamusic"

typedef struct {
    char id[24];
    char album[24];
    char title[96];
    char artist[96];
    char cover[160]; /* avatars.yandex.net/...%% */
    char batch[80];  /* wave batch it came with, for the feedback */
    int dur_ms;
    bool liked;
} ya_track_t;

enum {
    C_WAVE = 1,
    C_PLAY,
    C_NEXT,
    C_PREV,
    C_EOF,
    C_RESTART,
    C_LIKE,
    C_LOGIN,
    C_LOGOUT,
    C_CHECK,
    C_AT = 100, /* + index in the track list */
};

typedef enum { YS_IDLE = 0, YS_LOADING, YS_ERROR } ya_state_t;

static QueueHandle_t s_q;
static SemaphoreHandle_t s_mux;
static char *s_buf; /* HTTP answers, PSRAM */

/* account */
static char s_token[96];
static char s_uid[24];
static volatile bool s_login_active;
static char s_login_code[24];
EXT_RAM_BSS_ATTR static char s_login_url[64];
EXT_RAM_BSS_ATTR static char s_device_code[160];
static int64_t s_login_dead_us;
static int64_t s_login_next_us;
static int s_login_int_s = 5;

/* wave */
/* The track list. Only the yamusic task changes it, under s_mux (the UI / web read it) */
EXT_RAM_BSS_ATTR static ya_track_t s_queue[YA_LMAX];
EXT_RAM_BSS_ATTR static ya_track_t s_new[YA_QMAX]; /* an answer being parsed */
static volatile int s_qn;
static volatile int s_qi = -1;
EXT_RAM_BSS_ATTR static char s_batch[80];
static bool s_radio_started;

/* what plays (read by the UI / web under s_mux) */
EXT_RAM_BSS_ATTR static ya_track_t s_cur;
static volatile uint32_t s_gen_play; /* player_gen() of our track, 0 = none */
static volatile ya_state_t s_state;
EXT_RAM_BSS_ATTR static char s_err[80];
EXT_RAM_BSS_ATTR static char s_status_buf[64];

static void lock(void) { xSemaphoreTake(s_mux, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mux); }

/* ------------------------------------------------------------------ cJSON in PSRAM */

static void *ps_malloc(size_t n)
{
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(n);
}

/* ------------------------------------------------------------------ HTTP */

/* Returns the HTTP status (-1 transport error). out gets the body, NUL-terminated. */
#define YA_CLIENT_ANDROID "YandexMusicAndroid/24023621"
/* get-file-info signatures are checked together with this client name */
#define YA_CLIENT_DESKTOP "YandexMusicDesktopAppWindows/5.95.0"
#define YA_FILE_KEY "kzqU4XhfCaY6B6JTHODeq5"

static int http_req(const char *url, const char *ctype, const char *body, bool auth, char *out, int cap,
                    const char *xclient)
{
    out[0] = 0;
    int status = -1;
    for (int attempt = 0; attempt < (body ? 1 : 2); attempt++) {
        esp_http_client_config_t cfg = {
            .url = url,
            .method = body ? HTTP_METHOD_POST : HTTP_METHOD_GET,
            .timeout_ms = 15000,
            .buffer_size = 4096,
            .buffer_size_tx = 2048, /* download-info URLs are ~1 KB */
            .user_agent = "Yandex-Music-API",
            .keep_alive_enable = false,
            .crt_bundle_attach = esp_crt_bundle_attach,
        };
        esp_http_client_handle_t c = esp_http_client_init(&cfg);
        if (!c) {
            return -1;
        }
        if (auth && s_token[0]) {
            char hdr[112];
            snprintf(hdr, sizeof(hdr), "OAuth %s", s_token);
            esp_http_client_set_header(c, "Authorization", hdr);
            memset(hdr, 0, sizeof(hdr));
        }
        esp_http_client_set_header(c, "X-Yandex-Music-Client", xclient ? xclient : YA_CLIENT_ANDROID);
        esp_http_client_set_header(c, "Accept-Language", g_kit.lang_en ? "en" : "ru");
        if (body) {
            esp_http_client_set_header(c, "Content-Type", ctype ? ctype : "application/json");
        }
        int blen = body ? (int)strlen(body) : 0;
        esp_err_t err = esp_http_client_open(c, blen);
        if (err == ESP_OK && blen > 0 && esp_http_client_write(c, body, blen) != blen) {
            err = ESP_FAIL;
        }
        if (err == ESP_OK && esp_http_client_fetch_headers(c) < 0 && esp_http_client_get_status_code(c) <= 0) {
            err = ESP_FAIL;
        }
        if (err == ESP_OK) {
            status = esp_http_client_get_status_code(c);
            int n = 0;
            while (n < cap - 1) {
                int r = esp_http_client_read(c, out + n, cap - 1 - n);
                if (r <= 0) {
                    break;
                }
                n += r;
            }
            out[n] = 0;
            if (n >= cap - 1) {
                ESP_LOGW(TAG, "answer cut at %d bytes", n);
            }
        } else {
            ESP_LOGW(TAG, "HTTP %s: %s", body ? "POST" : "GET", esp_err_to_name(err));
        }
        esp_http_client_close(c);
        esp_http_client_cleanup(c);
        if (status > 0) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(1500));
    }
    return status;
}

static int http_do(const char *url, const char *ctype, const char *body, bool auth, char *out, int cap)
{
    return http_req(url, ctype, body, auth, out, cap, NULL);
}

static int api_get(const char *path)
{
    char url[320];
    snprintf(url, sizeof(url), YA_API "%s", path);
    return http_do(url, NULL, NULL, true, s_buf, YA_BUF_SZ);
}

static int api_post(const char *path, const char *ctype, const char *body)
{
    char url[320];
    snprintf(url, sizeof(url), YA_API "%s", path);
    return http_do(url, ctype, body, true, s_buf, YA_BUF_SZ);
}

/* ------------------------------------------------------------------ helpers */

static void set_err(const char *e)
{
    lock();
    strlcpy(s_err, e, sizeof(s_err));
    s_state = YS_ERROR;
    unlock();
    ESP_LOGW(TAG, "%s", e);
}

static void set_state(ya_state_t st)
{
    lock();
    s_state = st;
    if (st != YS_ERROR) {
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

static bool owns(void)
{
    return s_gen_play != 0 && player_gen() == s_gen_play && player_source() == SRC_YANDEX;
}

static void take_source(void)
{
    if (!nr_svc_on(SRC_YANDEX)) {
        return; /* nothing starts: the play call is refused as well */
    }
    if (player_source() != SRC_YANDEX) {
        player_exclusive_source(SRC_YANDEX);
        player_set_source(SRC_YANDEX);
    }
}

static void iso_now(char *out, size_t n)
{
    time_t t = time(NULL);
    struct tm tm;
    gmtime_r(&t, &tm);
    strftime(out, n, "%Y-%m-%dT%H:%M:%S.000Z", &tm);
}

static int played_seconds(void)
{
    int pos = 0, dur = 0, pm = -1;
    if (owns() && player_track_pos(&pos, &dur, &pm)) {
        return pos / 1000;
    }
    return 0;
}

/* ------------------------------------------------------------------ NVS */

static void token_load(void)
{
    nvs_handle_t h;
    if (nvs_open(YA_NVS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    size_t n = sizeof(s_token);
    if (nvs_get_str(h, "tok", s_token, &n) != ESP_OK) {
        s_token[0] = 0;
    }
    n = sizeof(s_uid);
    if (nvs_get_str(h, "uid", s_uid, &n) != ESP_OK) {
        s_uid[0] = 0;
    }
    nvs_close(h);
}

static void token_write(void)
{
    nvs_handle_t h;
    if (nvs_open(YA_NVS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    if (s_token[0]) {
        nvs_set_str(h, "tok", s_token);
    } else {
        nvs_erase_key(h, "tok");
    }
    if (s_uid[0]) {
        nvs_set_str(h, "uid", s_uid);
    } else {
        nvs_erase_key(h, "uid");
    }
    nvs_commit(h);
    nvs_close(h);
}

/* The yamusic task stack lives in PSRAM, and flash writes with such a stack
   abort (cache is off during the write). Do the NVS write in a short task
   with an internal-RAM stack and wait for it. */
static void token_write_cb(void *unused)
{
    (void)unused;
    token_write();
}

static void token_save(void)
{
    nr_flash_call(token_write_cb, NULL);
}

/* ------------------------------------------------------------------ account */

/* uid for likes; false = token refused (401/403) */
static bool account_check(void)
{
    int st = api_get("/account/status");
    if (st == 401 || st == 403) {
        return false;
    }
    if (st != 200) {
        return true; /* network: keep the token */
    }
    cJSON *root = cJSON_Parse(s_buf);
    const cJSON *acc = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root, "result"), "account");
    char uid[24];
    jstr(acc, "uid", uid, sizeof(uid));
    cJSON_Delete(root);
    if (uid[0]) {
        lock();
        strlcpy(s_uid, uid, sizeof(s_uid));
        unlock();
        token_save();
        ESP_LOGI(TAG, "account uid %s", uid);
    }
    return true;
}

static void login_begin(void)
{
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    char body[200];
    snprintf(body, sizeof(body), "client_id=" YA_CLIENT_ID "&device_id=necradio%02x%02x%02x%02x%02x%02x"
             "&device_name=NecRadio", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    int st = http_do(YA_OAUTH "/device/code", "application/x-www-form-urlencoded", body, false, s_buf, YA_BUF_SZ);
    if (st != 200) {
        set_err(TR("Вход: Яндекс не выдал код", "Sign-in: no code from Yandex"));
        return;
    }
    cJSON *root = cJSON_Parse(s_buf);
    char code[24], url[64], dev[160], tmp[16];
    jstr(root, "user_code", code, sizeof(code));
    jstr(root, "verification_url", url, sizeof(url));
    jstr(root, "device_code", dev, sizeof(dev));
    jstr(root, "interval", tmp, sizeof(tmp));
    int interval = atoi(tmp);
    jstr(root, "expires_in", tmp, sizeof(tmp));
    int life = atoi(tmp);
    cJSON_Delete(root);
    if (!code[0] || !dev[0]) {
        set_err(TR("Вход: неверный ответ", "Sign-in: bad answer"));
        return;
    }
    lock();
    strlcpy(s_login_code, code, sizeof(s_login_code));
    strlcpy(s_login_url, url[0] ? url : "https://ya.ru/device", sizeof(s_login_url));
    strlcpy(s_device_code, dev, sizeof(s_device_code));
    s_login_int_s = interval >= 2 && interval <= 30 ? interval : 5;
    s_login_dead_us = esp_timer_get_time() + (int64_t)(life > 60 ? life : 300) * 1000000LL;
    s_login_next_us = esp_timer_get_time() + (int64_t)s_login_int_s * 1000000LL;
    s_login_active = true;
    s_err[0] = 0;
    s_state = YS_IDLE;
    unlock();
    ESP_LOGI(TAG, "sign-in: open %s and enter %s", s_login_url, s_login_code);
}

static void login_end(void)
{
    lock();
    s_login_active = false;
    s_login_code[0] = 0;
    s_login_url[0] = 0;
    memset(s_device_code, 0, sizeof(s_device_code));
    unlock();
}

static void login_poll(void)
{
    if (esp_timer_get_time() > s_login_dead_us) {
        login_end();
        set_err(TR("Время входа истекло", "Sign-in code expired"));
        return;
    }
    char body[320];
    snprintf(body, sizeof(body), "grant_type=device_code&code=%s&client_id=" YA_CLIENT_ID
             "&client_secret=" YA_CLIENT_SC, s_device_code);
    int st = http_do(YA_OAUTH "/token", "application/x-www-form-urlencoded", body, false, s_buf, YA_BUF_SZ);
    memset(body, 0, sizeof(body));
    cJSON *root = cJSON_Parse(s_buf);
    char tok[96], err[40];
    jstr(root, "access_token", tok, sizeof(tok));
    jstr(root, "error", err, sizeof(err));
    cJSON_Delete(root);
    memset(s_buf, 0, 256);
    if (st == 200 && tok[0]) {
        lock();
        strlcpy(s_token, tok, sizeof(s_token));
        s_uid[0] = 0;
        unlock();
        memset(tok, 0, sizeof(tok));
        login_end();
        token_save();
        account_check();
        set_state(YS_IDLE);
        ESP_LOGI(TAG, "account linked");
        return;
    }
    if (!strcmp(err, "authorization_pending") || st < 0) {
        s_login_next_us = esp_timer_get_time() + (int64_t)s_login_int_s * 1000000LL;
        return;
    }
    if (!strcmp(err, "slow_down")) {
        s_login_int_s += 5;
        s_login_next_us = esp_timer_get_time() + (int64_t)s_login_int_s * 1000000LL;
        return;
    }
    login_end();
    set_err(TR("Вход отклонён", "Sign-in refused"));
    ESP_LOGW(TAG, "token: HTTP %d %s", st, err);
}

/* ------------------------------------------------------------------ wave */

static void feedback(const char *type, const ya_track_t *t, int played_s)
{
    char path[160];
    const char *batch = t && t->batch[0] ? t->batch : s_batch;
    if (batch[0]) {
        snprintf(path, sizeof(path), "/rotor/station/" YA_STATION "/feedback?batch-id=%s", batch);
    } else {
        snprintf(path, sizeof(path), "/rotor/station/" YA_STATION "/feedback");
    }
    char ts[32];
    iso_now(ts, sizeof(ts));
    char body[256];
    int n = snprintf(body, sizeof(body), "{\"type\":\"%s\",\"timestamp\":\"%s\"", type, ts);
    if (t && t->id[0]) {
        n += snprintf(body + n, sizeof(body) - n, ",\"trackId\":\"%s%s%s\"", t->id, t->album[0] ? ":" : "", t->album);
    }
    if (played_s > 0) {
        n += snprintf(body + n, sizeof(body) - n, ",\"totalPlayedSeconds\":%d", played_s);
    }
    if (!strcmp(type, "radioStarted")) {
        n += snprintf(body + n, sizeof(body) - n, ",\"from\":\"" YA_FROM "\"");
    }
    snprintf(body + n, sizeof(body) - n, "}");
    int st = api_post(path, "application/json", body);
    if (st != 200) {
        ESP_LOGW(TAG, "feedback %s: HTTP %d", type, st);
    }
}

/* Adds s_new[0..n) to the list and makes the first of them current. restart = the wave
 * begins anew: what was not played yet goes away, the played tracks stay. */
static void list_append(int n, bool restart)
{
    lock();
    int keep = s_qn;
    if (restart) {
        keep = s_qi >= 0 && s_qi < s_qn ? s_qi + 1 : 0;
        if (keep > 0 && !strcmp(s_queue[keep - 1].id, s_new[0].id)) {
            keep--;
        }
    }
    int drop = keep + n - YA_LMAX;
    if (drop > 0) {
        memmove(s_queue, s_queue + drop, (size_t)(keep - drop) * sizeof(s_queue[0]));
        keep -= drop;
    }
    memcpy(s_queue + keep, s_new, (size_t)n * sizeof(s_queue[0]));
    s_qn = keep + n;
    s_qi = keep;
    unlock();
}

static bool fetch_tracks(const char *after_id)
{
    char path[160];
    if (after_id && after_id[0]) {
        snprintf(path, sizeof(path), "/rotor/station/" YA_STATION "/tracks?settings2=true&queue=%s", after_id);
    } else {
        snprintf(path, sizeof(path), "/rotor/station/" YA_STATION "/tracks?settings2=true");
    }
    int st = api_get(path);
    if (st == 401 || st == 403) {
        set_err(TR("Нужно войти заново", "Sign in again"));
        return false;
    }
    if (st != 200) {
        set_err(st < 0 ? TR("Нет связи с Яндексом", "No connection to Yandex") : TR("Волна недоступна", "Wave unavailable"));
        return false;
    }
    cJSON *root = cJSON_Parse(s_buf);
    const cJSON *res = cJSON_GetObjectItemCaseSensitive(root, "result");
    const cJSON *seq = cJSON_GetObjectItemCaseSensitive(res, "sequence");
    int n = 0;
    const cJSON *it;
    cJSON_ArrayForEach(it, seq)
    {
        if (n >= YA_QMAX) {
            break;
        }
        const cJSON *tr = cJSON_GetObjectItemCaseSensitive(it, "track");
        if (!tr) {
            continue;
        }
        ya_track_t *t = &s_new[n];
        memset(t, 0, sizeof(*t));
        jstr(tr, "id", t->id, sizeof(t->id));
        if (!t->id[0]) {
            continue;
        }
        jstr(tr, "title", t->title, sizeof(t->title));
        jstr(tr, "coverUri", t->cover, sizeof(t->cover));
        char dur[16];
        jstr(tr, "durationMs", dur, sizeof(dur));
        t->dur_ms = atoi(dur);
        const cJSON *ar;
        cJSON_ArrayForEach(ar, cJSON_GetObjectItemCaseSensitive(tr, "artists"))
        {
            char name[64];
            jstr(ar, "name", name, sizeof(name));
            if (name[0]) {
                if (t->artist[0]) {
                    strlcat(t->artist, ", ", sizeof(t->artist));
                }
                strlcat(t->artist, name, sizeof(t->artist));
            }
        }
        const cJSON *albums = cJSON_GetObjectItemCaseSensitive(tr, "albums");
        if (cJSON_GetArraySize(albums) > 0) {
            jstr(cJSON_GetArrayItem(albums, 0), "id", t->album, sizeof(t->album));
        }
        t->liked = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(it, "liked"));
        n++;
    }
    char batch[80];
    jstr(res, "batchId", batch, sizeof(batch));
    cJSON_Delete(root);
    if (n == 0) {
        set_err(TR("Волна пуста", "Wave is empty"));
        return false;
    }
    if (batch[0]) {
        strlcpy(s_batch, batch, sizeof(s_batch));
    }
    for (int i = 0; i < n; i++) {
        strlcpy(s_new[i].batch, s_batch, sizeof(s_new[i].batch));
    }
    list_append(n, !after_id || !after_id[0]);
    ESP_LOGI(TAG, "wave: +%d tracks, list %d, batch %s", n, s_qn, s_batch);
    return true;
}

static bool xml_tag(const char *xml, const char *tag, char *out, size_t n)
{
    char open[24], close[24];
    snprintf(open, sizeof(open), "<%s>", tag);
    snprintf(close, sizeof(close), "</%s>", tag);
    const char *a = strstr(xml, open);
    const char *b = a ? strstr(a, close) : NULL;
    out[0] = 0;
    if (!a || !b) {
        return false;
    }
    a += strlen(open);
    size_t len = (size_t)(b - a) < n - 1 ? (size_t)(b - a) : n - 1;
    memcpy(out, a, len);
    out[len] = 0;
    return len > 0;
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

/* New API: /get-file-info, HMAC-signed, answers with a direct link.
   ESP_ERR_NOT_SUPPORTED = previews only (no subscription). */
static esp_err_t resolve_file_info(const ya_track_t *t, char *url, size_t n)
{
    time_t ts = time(NULL);
    if (ts < 1600000000) {
        return ESP_FAIL; /* clock not set: the signature would be refused */
    }
    const char *quality = "nq", *codecs = "mp3", *transport = "raw";
    char msg[96];
    snprintf(msg, sizeof(msg), "%lld%s%s%s%s", (long long)ts, t->id, quality, codecs, transport);
    uint8_t mac[32];
    if (mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), (const uint8_t *)YA_FILE_KEY,
                        strlen(YA_FILE_KEY), (const uint8_t *)msg, strlen(msg), mac) != 0) {
        return ESP_FAIL;
    }
    char b64[48];
    size_t blen = 0;
    if (mbedtls_base64_encode((uint8_t *)b64, sizeof(b64), &blen, mac, sizeof(mac)) != 0 || blen == 0) {
        return ESP_FAIL;
    }
    b64[blen - 1] = 0; /* the apps drop the last character (the '=' pad) */
    char sign[80];
    url_enc(b64, sign, sizeof(sign));
    char req[320];
    snprintf(req, sizeof(req),
             YA_API "/get-file-info?ts=%lld&trackId=%s&quality=%s&codecs=%s&transports=%s&sign=%s",
             (long long)ts, t->id, quality, codecs, transport, sign);
    int st = http_req(req, NULL, NULL, true, s_buf, YA_BUF_SZ, YA_CLIENT_DESKTOP);
    if (st == 401 || st == 403) {
        ESP_LOGW(TAG, "file-info %s: HTTP %d %.160s", t->id, st, s_buf);
        return ESP_ERR_INVALID_STATE;
    }
    if (st != 200) {
        ESP_LOGW(TAG, "file-info %s: HTTP %d %.160s", t->id, st, s_buf);
        return ESP_FAIL;
    }
    cJSON *root = cJSON_Parse(s_buf);
    const cJSON *di = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root, "result"), "downloadInfo");
    char codec[16], tr[16], br[8];
    jstr(di, "codec", codec, sizeof(codec));
    jstr(di, "transport", tr, sizeof(tr));
    jstr(di, "bitrate", br, sizeof(br));
    jstr(di, "url", url, n);
    bool preview = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(di, "preview"));
    cJSON_Delete(root);
    if (!url[0] || strcmp(codec, "mp3") != 0 || strcmp(tr, "raw") != 0) {
        ESP_LOGW(TAG, "file-info %s: unusable (%s/%s) %.160s", t->id, codec, tr, s_buf);
        url[0] = 0;
        return ESP_FAIL;
    }
    if (preview) {
        url[0] = 0;
        return ESP_ERR_NOT_SUPPORTED;
    }
    ESP_LOGI(TAG, "track %s: mp3 %s kbps (file-info)", t->id, br);
    return ESP_OK;
}

/* direct MP3 link of a track; ESP_ERR_NOT_SUPPORTED = previews only (no subscription) */
static esp_err_t resolve(const ya_track_t *t, char *url, size_t n)
{
    esp_err_t fe = resolve_file_info(t, url, n);
    if (fe == ESP_OK || fe == ESP_ERR_INVALID_STATE) {
        return fe;
    }

    char path[64];
    snprintf(path, sizeof(path), "/tracks/%s/download-info", t->id);
    int st = api_get(path);
    if (st == 401 || st == 403) {
        return ESP_ERR_INVALID_STATE;
    }
    if (st != 200) {
        return ESP_FAIL;
    }
    cJSON *root = cJSON_Parse(s_buf);
    const cJSON *it;
    int best = -1;
    bool preview_only = false;
    char *info = heap_caps_malloc(1536, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!info) {
        cJSON_Delete(root);
        return ESP_ERR_NO_MEM;
    }
    info[0] = 0;
    cJSON_ArrayForEach(it, cJSON_GetObjectItemCaseSensitive(root, "result"))
    {
        char codec[8], br[8];
        jstr(it, "codec", codec, sizeof(codec));
        jstr(it, "bitrateInKbps", br, sizeof(br));
        bool preview = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(it, "preview"));
        if (strcmp(codec, "mp3") != 0) {
            continue;
        }
        if (preview) {
            preview_only = best < 0;
            continue;
        }
        int b = atoi(br);
        if (b > best) {
            best = b;
            jstr(it, "downloadInfoUrl", info, 1536);
            preview_only = false;
        }
    }
    cJSON_Delete(root);
    if (best < 0 || !info[0]) {
        free(info);
        return preview_only ? ESP_ERR_NOT_SUPPORTED : ESP_FAIL;
    }
    st = http_do(info, NULL, NULL, false, s_buf, YA_BUF_SZ);
    free(info);
    if (st != 200) {
        return ESP_FAIL;
    }
    char host[96], p[256], ts[48], s[64];
    if (!xml_tag(s_buf, "host", host, sizeof(host)) || !xml_tag(s_buf, "path", p, sizeof(p)) ||
        !xml_tag(s_buf, "ts", ts, sizeof(ts)) || !xml_tag(s_buf, "s", s, sizeof(s))) {
        ESP_LOGW(TAG, "download-info XML: %.200s", s_buf);
        return ESP_FAIL;
    }
    md5_context_t md;
    uint8_t dig[16];
    esp_rom_md5_init(&md);
    esp_rom_md5_update(&md, YA_SALT, strlen(YA_SALT));
    esp_rom_md5_update(&md, p + 1, strlen(p + 1));
    esp_rom_md5_update(&md, s, strlen(s));
    esp_rom_md5_final(dig, &md);
    char hex[33];
    for (int i = 0; i < 16; i++) {
        snprintf(hex + i * 2, 3, "%02x", dig[i]);
    }
    snprintf(url, n, "https://%s/get-mp3/%s/%s%s", host, hex, ts, p);
    ESP_LOGI(TAG, "track %s: mp3 %d kbps", t->id, best);
    return ESP_OK;
}

/* back: a track that gives no link is passed over towards the start of the list */
static void play_current(bool back)
{
    char *url = heap_caps_malloc(512, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!url) {
        return;
    }
    for (int tries = 0; tries < 4 && s_qi >= 0 && s_qi < s_qn; tries++) {
        ya_track_t *t = &s_queue[s_qi];
        set_state(YS_LOADING);
        lock();
        s_cur = *t;
        unlock();
        if (t->cover[0]) {
            char cu[200];
            snprintf(cu, sizeof(cu), "https://%s", t->cover);
            logo_cover_request(cu);
        }
        esp_err_t err = resolve(t, url, 512);
        if (err == ESP_OK) {
            if (player_source() != SRC_YANDEX) {
                set_state(YS_IDLE); /* the radio was switched to something else meanwhile */
                free(url);
                return;
            }
            s_gen_play = player_play_yandex(url, t->title, t->artist);
            set_state(YS_IDLE);
            ESP_LOGI(TAG, "play %s - %s", t->artist, t->title);
            feedback("trackStarted", t, 0);
            free(url);
            return;
        }
        if (err == ESP_ERR_NOT_SUPPORTED) {
            set_err(TR("Нет подписки Плюс: только отрывки", "No Plus subscription: previews only"));
            break;
        }
        if (err == ESP_ERR_INVALID_STATE) {
            set_err(TR("Нужно войти заново", "Sign in again"));
            break;
        }
        ESP_LOGW(TAG, "track %s: no link, %s", t->id, back && s_qi > 0 ? "previous" : "next");
        if (back && s_qi > 0) {
            s_qi = s_qi - 1;
            continue;
        }
        back = false;
        s_qi = s_qi + 1;
        if (s_qi >= s_qn) {
            char last[24];
            strlcpy(last, t->id, sizeof(last));
            if (!fetch_tracks(last)) {
                break;
            }
        }
    }
    if (s_state == YS_LOADING) {
        set_err(TR("Не удалось получить трек", "Could not get the track"));
    }
    free(url);
}

static bool ready_for_net(void)
{
    if (!s_token[0]) {
        set_err(TR("Войдите: веб → Яндекс", "Sign in: web → Yandex"));
        return false;
    }
    if (!wifi_sta_ready()) {
        set_err(TR("Нет Wi-Fi", "No Wi-Fi"));
        return false;
    }
    return true;
}

static void do_wave(void)
{
    if (!ready_for_net()) {
        return;
    }
    set_state(YS_LOADING);
    if (!s_uid[0]) {
        account_check();
    }
    s_batch[0] = 0;
    if (!fetch_tracks(NULL)) {
        return;
    }
    if (!s_radio_started) {
        feedback("radioStarted", NULL, 0);
        s_radio_started = true;
    }
    play_current(false);
}

static void do_next(bool finished)
{
    if (!ready_for_net()) {
        return;
    }
    if (s_qi >= 0 && s_qi < s_qn) {
        ya_track_t *t = &s_queue[s_qi];
        if (finished) {
            feedback("trackFinished", t, t->dur_ms / 1000);
        } else {
            feedback("skip", t, played_seconds());
        }
    }
    if (s_qn <= 0) {
        do_wave();
        return;
    }
    char last[24];
    strlcpy(last, s_queue[s_qi >= 0 && s_qi < s_qn ? s_qi : s_qn - 1].id, sizeof(last));
    if (s_qi + 1 >= s_qn) {
        set_state(YS_LOADING);
        if (!fetch_tracks(last)) {
            return; /* the current track stays, NEXT tries again */
        }
    } else {
        s_qi = s_qi + 1;
    }
    play_current(false);
}

/* no "skip" feedback here: going back is not a dislike */
static void do_prev(void)
{
    if (s_qn <= 0 || s_qi < 0 || !ready_for_net()) {
        return;
    }
    if (s_qi > 0) {
        s_qi = s_qi - 1;
    }
    play_current(true); /* the first track of the list: from its start */
}

static void do_at(int idx)
{
    if (idx < 0 || idx >= s_qn || !ready_for_net()) {
        return;
    }
    s_qi = idx;
    play_current(false);
}

static void do_like(void)
{
    if (!ready_for_net() || !s_cur.id[0]) {
        return;
    }
    if (!s_uid[0]) {
        account_check();
    }
    if (!s_uid[0]) {
        set_err(TR("Лайк: нет данных аккаунта", "Like: no account data"));
        return;
    }
    bool remove = s_cur.liked;
    char path[96], body[64];
    snprintf(path, sizeof(path), "/users/%s/likes/tracks/%s", s_uid, remove ? "remove" : "add-multiple");
    snprintf(body, sizeof(body), "track-ids=%s%s%s", s_cur.id, s_cur.album[0] ? ":" : "", s_cur.album);
    int st = api_post(path, "application/x-www-form-urlencoded", body);
    if (st == 200) {
        lock();
        s_cur.liked = !remove;
        if (s_qi >= 0 && s_qi < s_qn && !strcmp(s_queue[s_qi].id, s_cur.id)) {
            s_queue[s_qi].liked = s_cur.liked;
        }
        unlock();
        ESP_LOGI(TAG, "%s %s", remove ? "unlike" : "like", s_cur.id);
    } else {
        ESP_LOGW(TAG, "like: HTTP %d", st);
    }
}

static void ya_task(void *arg)
{
    (void)arg;
    for (;;) {
        TickType_t wait = portMAX_DELAY;
        if (s_login_active) {
            int64_t dt = s_login_next_us - esp_timer_get_time();
            wait = dt <= 0 ? 0 : pdMS_TO_TICKS(dt / 1000 + 1);
        }
        int cmd = 0;
        if (xQueueReceive(s_q, &cmd, wait) != pdTRUE) {
            if (s_login_active && esp_timer_get_time() >= s_login_next_us) {
                login_poll();
            }
            continue;
        }
        switch (cmd) {
        case C_WAVE:
            do_wave();
            break;
        case C_PLAY:
            if (s_qi >= 0 && s_qi < s_qn && ready_for_net()) {
                play_current(false);
            } else {
                do_wave();
            }
            break;
        case C_NEXT:
            do_next(false);
            break;
        case C_PREV:
            do_prev();
            break;
        case C_EOF:
            do_next(true);
            break;
        case C_RESTART:
            if (s_qi >= 0 && s_qi < s_qn && ready_for_net()) {
                play_current(false);
            }
            break;
        case C_LIKE:
            do_like();
            break;
        case C_LOGIN:
            if (wifi_sta_ready()) {
                login_begin();
            } else {
                set_err(TR("Нет Wi-Fi", "No Wi-Fi"));
            }
            break;
        case C_LOGOUT:
            login_end();
            lock();
            memset(s_token, 0, sizeof(s_token));
            s_uid[0] = 0;
            unlock();
            token_save();
            lock();
            s_qn = 0;
            s_qi = -1;
            unlock();
            s_radio_started = false;
            set_state(YS_IDLE);
            ESP_LOGI(TAG, "account unlinked");
            break;
        case C_CHECK:
            if (wifi_sta_ready() && !account_check()) {
                set_err(TR("Токен не принят", "Token refused"));
            }
            break;
        default:
            if (cmd >= C_AT) {
                do_at(cmd - C_AT);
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

esp_err_t ya_start(void)
{
    if (s_q) {
        return ESP_OK;
    }
    cJSON_Hooks hooks = {.malloc_fn = ps_malloc, .free_fn = free};
    cJSON_InitHooks(&hooks);
    s_mux = xSemaphoreCreateMutex();
    s_q = xQueueCreate(8, sizeof(int));
    s_buf = heap_caps_malloc(YA_BUF_SZ, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_mux || !s_q || !s_buf) {
        return ESP_ERR_NO_MEM;
    }
    token_load();
    ESP_LOGI(TAG, "account %s", s_token[0] ? "linked" : "not linked");
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(ya_task, "yamusic", 12288, NULL, NR_PRIO_NET, NULL,
                                                    NR_CORE_NET, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void ya_wave(void)
{
    take_source();
    post(C_WAVE);
}

void ya_pp(void)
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

void ya_stop(void)
{
    if (owns() || player_source() == SRC_YANDEX) {
        player_stop();
    }
    s_gen_play = 0;
    if (s_state == YS_LOADING) {
        set_state(YS_IDLE);
    }
}

void ya_next(void)
{
    take_source();
    post(C_NEXT);
}

static volatile int s_sfail;

void ya_prev(void)
{
    s_sfail = 0;
    take_source();
    post(C_PREV);
}

void ya_play_at(int idx)
{
    if (idx < 0 || idx >= s_qn) {
        return;
    }
    s_sfail = 0;
    take_source();
    post(C_AT + idx);
}

int ya_list_count(void)
{
    return s_qn;
}

int ya_list_index(void)
{
    return player_source() == SRC_YANDEX ? s_qi : -1;
}

void ya_list_row(int idx, char *out, size_t n)
{
    out[0] = 0;
    if (!s_mux) {
        return;
    }
    lock();
    if (idx >= 0 && idx < s_qn) {
        const ya_track_t *t = &s_queue[idx];
        snprintf(out, n, "%s%s%s", t->artist, t->artist[0] ? " - " : "", t->title);
    }
    unlock();
}

void ya_restart(void)
{
    take_source();
    post(C_RESTART);
}

void ya_like(void)
{
    post(C_LIKE);
}

void ya_power(bool on)
{
    if (on) {
        take_source();
        post(C_PLAY);
    } else {
        ya_stop();
    }
}

void ya_login_start(void)
{
    post(C_LOGIN);
}

void ya_login_cancel(void)
{
    login_end();
}

void ya_logout(void)
{
    if (player_source() == SRC_YANDEX) {
        ya_stop();
    }
    post(C_LOGOUT);
}

bool ya_set_token(const char *token)
{
    if (!token) {
        return false;
    }
    while (*token == ' ') {
        token++;
    }
    size_t n = strlen(token);
    while (n && (token[n - 1] == ' ' || token[n - 1] == '\r' || token[n - 1] == '\n')) {
        n--;
    }
    if (n < 20 || n >= sizeof(s_token)) {
        return false;
    }
    lock();
    memcpy(s_token, token, n);
    s_token[n] = 0;
    s_uid[0] = 0;
    s_err[0] = 0;
    s_state = YS_IDLE;
    unlock();
    token_save();
    post(C_CHECK);
    return true;
}

bool ya_linked(void)
{
    return s_token[0] != 0;
}

void ya_track_eof(void)
{
    s_sfail = 0;
    post(C_EOF);
}

/* the player got a 4xx for the track link: fetch a fresh link once, then skip */
void ya_stream_failed(int code)
{
    ESP_LOGW(TAG, "track link refused: HTTP %d", code);
    if (++s_sfail <= 1) {
        post(C_RESTART);
    } else {
        s_sfail = 0;
        post(C_NEXT);
    }
}

bool ya_playing(void)
{
    return owns() && player_is_playing();
}

bool ya_liked(void)
{
    return s_cur.liked;
}

const char *ya_status_text(void)
{
    if (s_login_active) {
        snprintf(s_status_buf, sizeof(s_status_buf), TR("Код входа: %s", "Sign-in code: %s"), s_login_code);
        return s_status_buf;
    }
    if (s_state == YS_LOADING) {
        return TR("Загрузка...", "Loading...");
    }
    if (s_state == YS_ERROR && s_err[0]) {
        return s_err;
    }
    if (!s_token[0]) {
        return TR("Войдите: веб → Яндекс", "Sign in: web → Yandex");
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

void ya_status_json(char *buf, size_t n)
{
    if (!buf || n < 64) {
        return;
    }
    const char *state = "stopped";
    if (s_login_active) {
        state = "login";
    } else if (s_state == YS_LOADING) {
        state = "loading";
    } else if (s_state == YS_ERROR) {
        state = "error";
    } else if (owns()) {
        state = player_is_paused() ? "paused" : (player_is_playing() ? "playing" : "stopped");
    }
    int pos = 0, dur = 0, pm = -1;
    if (owns()) {
        (void)player_track_pos(&pos, &dur, &pm);
    }
    char cover[200] = {0};
    lock();
    ya_track_t cur = s_cur;
    char code[24], url[64];
    strlcpy(code, s_login_code, sizeof(code));
    strlcpy(url, s_login_url, sizeof(url));
    unlock();
    if (cur.cover[0]) {
        snprintf(cover, sizeof(cover), "https://%s", cur.cover);
        char *pp = strstr(cover, "%%");
        if (pp) {
            char tail[64];
            strlcpy(tail, pp + 2, sizeof(tail));
            *pp = 0;
            strlcat(cover, "400x400", sizeof(cover));
            strlcat(cover, tail, sizeof(cover));
        }
    }
    if (dur <= 0) {
        dur = cur.dur_ms;
    }
    size_t len = (size_t)snprintf(buf, n, "{\"linked\":%s,\"state\":\"%s\",\"source\":%s,\"status\":",
                                  s_token[0] ? "true" : "false", state,
                                  player_source() == SRC_YANDEX ? "true" : "false");
    len = put_json_str(buf, len, n, ya_status_text());
    len += (size_t)snprintf(buf + len, n - len, ",\"code\":");
    len = put_json_str(buf, len, n, s_login_active ? code : "");
    len += (size_t)snprintf(buf + len, n - len, ",\"url\":");
    len = put_json_str(buf, len, n, s_login_active ? url : "");
    len += (size_t)snprintf(buf + len, n - len, ",\"title\":");
    len = put_json_str(buf, len, n, cur.title);
    len += (size_t)snprintf(buf + len, n - len, ",\"artist\":");
    len = put_json_str(buf, len, n, cur.artist);
    len += (size_t)snprintf(buf + len, n - len, ",\"cover\":");
    len = put_json_str(buf, len, n, cover);
    if (len + 128 >= n) {
        strlcpy(buf, "{}", n);
        return;
    }
    len += (size_t)snprintf(buf + len, n - len, ",\"liked\":%s,\"pos\":%d,\"dur\":%d,\"vol\":%d,\"qi\":%d,\"queue\":[",
                            cur.liked ? "true" : "false", pos, dur, player_volume(), ya_list_index());
    lock();
    for (int i = 0; i < s_qn && len + 440 < n; i++) { /* a row: two strings of 95, escaped */
        len += (size_t)snprintf(buf + len, n - len, i ? ",[" : "[");
        len = put_json_str(buf, len, n, s_queue[i].artist);
        len += (size_t)snprintf(buf + len, n - len, ",");
        len = put_json_str(buf, len, n, s_queue[i].title);
        len += (size_t)snprintf(buf + len, n - len, ",%d]", s_queue[i].dur_ms / 1000);
    }
    unlock();
    strlcpy(buf + len, "]}", n - len);
}
