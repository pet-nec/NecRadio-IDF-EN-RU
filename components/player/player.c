#include "nr_svc.h"
#include "esp_attr.h"
#include "player.h"
#include "air_time.h"

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "app_cores.h"
#include "app_features.h"
#include "board.h"
#include "kit_cfg.h"
#include "display.h"
#include "esp_aac_dec.h"
#include "esp_audio_simple_dec.h"
#include "esp_audio_simple_dec_default.h"
#include "esp_flac_dec.h"
#include "impl/esp_m4a_dec.h"
#include "esp_mp3_dec.h"
#include "impl/esp_ogg_dec.h"
#include "esp_opus_dec.h"
#include "esp_vorbis_dec.h"
#include "impl/esp_wav_dec.h"
#include "agc.h"
#include "loudness.h"
#include "sdcard.h"
#include "stations.h"
#include "usb_play.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "wifi_sta.h"
#include "nr_lang.h"

static const char *TAG = "player";
static int s_icy_eagain;  /* 80 = icy_run read loop gave up (stall) */
#define ICY_STALL_MS 7000 /* no stream bytes this long -> reconnect */

#define HLS_UA       "Mozilla/5.0 (Linux; Android 10) AppleWebKit/537.36 NecRadio/IDF"
#define ICY_UA       "WinampMPEG/5.14"
#define SEG_CAP      (192 * 1024)
#define CHUNK_CAP    (64 * 1024)
#define BR_MAX_BPS   6000000 /* highest believable stream bitrate: FLAC 48/16 is already > 1.5 Mbit/s */
/* FLAC start cushion: 4 s at 1.4 Mbit/s. The real bitrate is not known yet at that moment
 * (icy-br lies), so it is a fixed size. */
#define FLAC_START_BYTES (700 * 1000)
#define PLAYLIST_CAP (24 * 1024)
#define MAX_SEGS     16
static volatile int s_vol_q15 = 22938; /* ~70% until NVS load */
static volatile int s_vol_pct = 70;
static int vol_q15_out(void);
static volatile int s_playing;
static volatile int s_usb_out;
static volatile int s_out_from_usb;
static volatile int s_idx;
static volatile int s_play_ready;
static volatile int s_sd;
static volatile play_source_t s_src = SRC_STREAM;
static volatile int s_i2s_released;
static volatile int s_source_busy;
static volatile int s_last_on;
static TaskHandle_t s_persist_task;
static char s_last_sd[160];
static char s_last_url[384];
/* set by runtime_load() (DevKit pins are run-time values, see kit_cfg.h) */
static int s_i2s_bclk = -1;
static int s_i2s_lrc = -1;
static int s_i2s_dout = -1;

void __attribute__((weak)) bt_link_exclusive_leaving(void) {}
void __attribute__((weak)) fm_exclusive_leaving(void) {}
void __attribute__((weak)) bt_link_start(void) {}
void __attribute__((weak)) bt_link_stop(void) {}
void __attribute__((weak)) fm_start(void) {}
void __attribute__((weak)) fm_stop(void) {}
void __attribute__((weak)) dlna_power(bool on) { (void)on; }
bool __attribute__((weak)) bt_is_on(void) { return false; }
bool __attribute__((weak)) fm_is_on(void) { return false; }
void __attribute__((weak)) fm_set_volume(int percent) { (void)percent; }
void __attribute__((weak)) dlna_handle_eof(void) {}
/* mqttlink: a station whose URL is "mqtt:<request>" asks Home Assistant to start it */
void __attribute__((weak)) mqtt_link_request(const char *what) { (void)what; }
/* yamusic.c: Yandex Music source on / off, end of a track */
void __attribute__((weak)) ya_power(bool on) { (void)on; }
void __attribute__((weak)) ya_track_eof(void) {}
void __attribute__((weak)) ya_stream_failed(int code) { (void)code; }
/* audius.c: the same for the Audius source */
void __attribute__((weak)) au_power(bool on) { (void)on; }
void __attribute__((weak)) au_track_eof(void) {}
void __attribute__((weak)) au_stream_failed(int code) { (void)code; }
int __attribute__((weak)) au_stream_pick(const char *track_url, bool failed, char *out, size_t n)
{
    (void)track_url;
    (void)failed;
    (void)out;
    (void)n;
    return -1;
}
void __attribute__((weak)) au_stream_ok(const char *track_url) { (void)track_url; }
/* jamendo.c: the same for the Jamendo source */
void __attribute__((weak)) ja_power(bool on) { (void)on; }
void __attribute__((weak)) ja_track_eof(void) {}
void __attribute__((weak)) ja_stream_failed(int code) { (void)code; }
/* sources that play a queue of whole tracks (size known, Range resume, EOF = next) */
#define TRACK_SRC(s) ((s) == SRC_YANDEX || (s) == SRC_AUDIUS || (s) == SRC_JAMENDO)
static void track_src_eof(void)
{
    if (s_src == SRC_AUDIUS) {
        au_track_eof();
    } else if (s_src == SRC_JAMENDO) {
        ja_track_eof();
    } else {
        ya_track_eof();
    }
}
static void track_src_failed(int code)
{
    if (s_src == SRC_AUDIUS) {
        au_stream_failed(code);
    } else if (s_src == SRC_JAMENDO) {
        ja_stream_failed(code);
    } else {
        ya_stream_failed(code);
    }
}
static void player_net_announce(int up, int force);
static void player_net_mark_online(void);

/* Both voice sets are in every image (player/CMakeLists.txt): Russian from data/ and
 * clips/, English from data/en/ and clips/en/ embedded as *_en.*. The set is picked at
 * run time by g_kit.lang_en (NVS), like the screen and web page, so one universal
 * update image speaks the language of each radio. */
#define NR_CLIP_SYM(name)                                                          \
    extern const uint8_t _binary_##name##_start[] asm("_binary_" #name "_start"); \
    extern const uint8_t _binary_##name##_end[] asm("_binary_" #name "_end")
NR_CLIP_SYM(hello_mp3);
NR_CLIP_SYM(hello_wav);
NR_CLIP_SYM(net_lost_wav);
NR_CLIP_SYM(net_ok_wav);
NR_CLIP_SYM(doorbell_wav);
NR_CLIP_SYM(hello_en_mp3);
NR_CLIP_SYM(hello_en_wav);
NR_CLIP_SYM(net_lost_en_wav);
NR_CLIP_SYM(net_ok_en_wav);
NR_CLIP_SYM(doorbell_en_wav);

typedef struct {
    const uint8_t *start;
    const uint8_t *end;
} nr_clip_t;

enum { CLIP_HELLO_MP3, CLIP_HELLO_WAV, CLIP_NET_LOST, CLIP_NET_OK, CLIP_DOORBELL, CLIP_COUNT };

#define NR_CLIP(name) { _binary_##name##_start, _binary_##name##_end }
static const nr_clip_t s_clips[2][CLIP_COUNT] = {
    { NR_CLIP(hello_mp3), NR_CLIP(hello_wav), NR_CLIP(net_lost_wav), NR_CLIP(net_ok_wav),
      NR_CLIP(doorbell_wav) },
    { NR_CLIP(hello_en_mp3), NR_CLIP(hello_en_wav), NR_CLIP(net_lost_en_wav),
      NR_CLIP(net_ok_en_wav), NR_CLIP(doorbell_en_wav) },
};

/* The clip of the radio's language. A clip missing from that set (a stub < 200 bytes)
 * falls back to the other language rather than staying silent. */
static const nr_clip_t *clip_get(int id)
{
    int en = g_kit.lang_en ? 1 : 0;
    const nr_clip_t *c = &s_clips[en][id];
    if ((size_t)(c->end - c->start) < 200) {
        c = &s_clips[!en][id];
    }
    return c;
}
#define KIND_AAC  0
#define KIND_MP3  1
#define KIND_FLAC 2
#define KIND_OGG  3
#define KIND_WAV  4
#define KIND_M4A  5

typedef struct {
    uint8_t *buf;
    size_t   len;
    size_t   cap;
    int      kind;
    int      fresh;
    int      eos;
    uint32_t gen;
    int64_t  air_ms;    /* HLS: when this piece was on air, ms since 1970; 0 = unknown */
} hls_buf_t;

static char s_cookie[192];
static hls_buf_t *s_http_out;
static i2s_chan_handle_t s_tx;
#if defined(NEC_BOARD_S3DEVKIT)  /* RDA5807FP I2S code; used when KIT_FM_I2S_OUT */
/* RX half of I2S0 (full duplex with s_tx) while RDA5807FP audio is passed through. */
static i2s_chan_handle_t s_rx;
static volatile int s_fmi_run;
static volatile int s_out_from_fm;
static TaskHandle_t s_fmi_task;
#define FMI_RATE 44100
#endif
static uint32_t s_i2s_rate = 44100;
static uint8_t s_i2s_ch = 2;
static QueueHandle_t s_play_q;
/* HTTP lock: icy_run() holds it for the whole stream session. It used to be a FreeRTOS
 * recursive MUTEX: while a task holds any mutex, the kernel never drops a priority it
 * inherited elsewhere (Wi-Fi/lwIP internal locks, prio 23). "hls" then streamed at
 * prio 23 on core 0 above tiT (18) and httpd (3): ping jumped to 700 ms and the web page
 * hung. A binary semaphore has no priority inheritance and does not count as a mutex,
 * so recursion is done here by hand (owner + depth). */
static SemaphoreHandle_t s_http_mu;
static TaskHandle_t volatile s_http_owner;
static int s_http_depth;

static bool http_lock_take(TickType_t ticks)
{
    TaskHandle_t me = xTaskGetCurrentTaskHandle();
    if (s_http_owner == me) {  /* only this task can have set it to itself */
        s_http_depth++;
        return true;
    }
    if (xSemaphoreTake(s_http_mu, ticks) != pdTRUE) {
        return false;
    }
    s_http_owner = me;
    s_http_depth = 1;
    return true;
}

static void http_lock_give(void)
{
    if (s_http_owner != xTaskGetCurrentTaskHandle() || s_http_depth <= 0) {
        return;
    }
    if (--s_http_depth == 0) {
        s_http_owner = NULL;
        xSemaphoreGive(s_http_mu);
    }
}

static TaskHandle_t s_fetch;
static volatile uint32_t s_gen;
/* s_url + s_gen are written by the UI/web task (station change) and read by fetch_task:
 * copy/update them together, otherwise a fast encoder spin gave fetch_task a half
 * rewritten URL with a valid generation (retried forever). */
static portMUX_TYPE s_url_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile int s_abort;
/* Pause of the SD / DLNA pipeline: pcm_write holds the decoder, the fetch side blocks on
 * the full queue, so playback goes on from the same place. Cleared by any new tune/stop. */
static volatile int s_main_paused;
static char s_url[512];
static char s_title[96];
static char s_artist[96];
/* HLS with dates in the playlist: on-air time of the piece being decoded (s_url_mux) */
static int64_t s_air_ms;
static TickType_t s_air_tick;
static uint32_t s_air_gen;
static void (*s_stream_url_cb)(const char *url);
static void meta_set_track(const char *text);
static void meta_set_parts(const char *artist, const char *title);
static void id3_scan(const uint8_t *p, size_t n);
static char s_codec[16];
static volatile int s_buf_pct;
static volatile int s_stat_ogg_empty;
static volatile int s_stat_flac_lack;
static volatile int s_stat_flac_fail;
static volatile int s_stat_i2s_drop;
static char s_dbg[200];
/* what the stream fetcher is doing — shown in /status "debug" (no serial console needed) */
static const char *volatile s_net_state = "idle";
static volatile int s_net_reconnects;
static volatile int s_net_last_http;
/* real incoming stream rate (bytes from the server), averaged over ~5 s */
static volatile int s_in_kbps = -1;
static uint32_t s_in_bytes;
static TickType_t s_in_t0;
/* last time real bytes came from the internet (stream / HLS): proof the WAN works, no
 * probe needed. The TCP probe to 1.1.1.1 / 8.8.8.8 can miss while the stream fills the
 * link, and 3 misses used to announce "internet lost" and jump to SD over a live stream. */
static volatile TickType_t s_net_rx_tick;

static bool net_rx_recent(uint32_t ms)
{
    TickType_t t = s_net_rx_tick;
    return t && (xTaskGetTickCount() - t) < pdMS_TO_TICKS(ms);
}

static void in_rate_add(int n)
{
    TickType_t now = xTaskGetTickCount();
    s_net_rx_tick = now;
    if (!s_in_t0) {
        s_in_t0 = now;
    }
    s_in_bytes += (uint32_t)n;
    uint32_t ms = (uint32_t)((now - s_in_t0) * portTICK_PERIOD_MS);
    if (ms >= 5000) {
        s_in_kbps = (int)((uint64_t)s_in_bytes * 8u / ms);
        s_in_bytes = 0;
        s_in_t0 = now;
    }
}
static volatile int s_rebuf_level; /* grows with every underrun of this station: bigger cushion */
static volatile int s_br_bps;
static uint64_t s_est_bytes;  /* bitrate estimate: compressed bytes taken by the decoder */
static uint64_t s_est_frames; /* ... and PCM frames it produced */
/* Track position for the web progress bar (SD / USB files, DLNA): compressed bytes the
 * decoder took out of the track's total, and the PCM time it produced. Counts only for the
 * generation the track was started with (s_trk_gen), so a stale chunk does not add to it. */
static volatile uint32_t s_trk_gen = UINT32_MAX;
static volatile uint32_t s_dec_gen;  /* generation of the segment play_task is decoding */
static volatile int64_t s_trk_total;
static volatile int64_t s_trk_done;
static volatile uint64_t s_trk_us;
static int s_buf_bytes;
static volatile int s_chime;
static volatile int s_had_wan;
static volatile int s_net_said; /* 0 none, 1 lost, 2 restored */
static volatile int s_net_busy;
static volatile int s_hello;  /* boot greeting playing: no AGC, no fade-in */
static volatile int s_chime_done;
static volatile uint32_t s_chime_gen;
static int s_chime_saved_vol = -1;
static int s_chime_vol_cfg; /* 0 = auto (radio volume + 18), 5..100 = fixed */
static volatile int s_vol_dirty;
static int s_chime_resume_on;
static play_source_t s_chime_resume;
static char s_chime_resume_url[512];
static volatile int s_file_played;
static FILE *s_local_file;
static volatile int s_disk_busy;

static void vol_apply(int percent);

static void persist_schedule(bool on)
{
    s_last_on = on ? 1 : 0;
    if (s_persist_task) {
        xTaskNotifyGive(s_persist_task);
    }
}

static void persist_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        do {
            vTaskDelay(pdMS_TO_TICKS(1500));
        } while (ulTaskNotifyTake(pdTRUE, 0) != 0);

        nvs_handle_t nvs;
        if (nvs_open("necradio", NVS_READWRITE, &nvs) != ESP_OK) {
            continue;
        }
        nvs_set_u8(nvs, "lastOk", 1);
        nvs_set_u8(nvs, "lastOn", s_last_on ? 1 : 0);
        nvs_set_i32(nvs, "lastSrc", (int32_t)s_src);
        nvs_set_i32(nvs, "lastSt", s_idx);
        nvs_set_str(nvs, "lastSd", s_last_sd);
        nvs_set_str(nvs, "lastUrl", s_last_url);
        if (s_vol_dirty) {
            int vol = s_vol_pct;
            nvs_set_i32(nvs, "vol", vol);
            if (s_vol_pct == vol) {
                s_vol_dirty = 0;
            }
        }
        esp_err_t err = nvs_commit(nvs);
        nvs_close(nvs);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "persist playback: %s", esp_err_to_name(err));
        }
        if (s_vol_dirty) {
            xTaskNotifyGive(s_persist_task);
        }
    }
}

static void remember_source(play_source_t src, const char *url)
{
    s_src = src;
    if (src == SRC_SD) {
        const char *path = sd_file_path(sd_playing_index());
        if (path && path[0]) {
            strlcpy(s_last_sd, path, sizeof(s_last_sd));
        }
    }
    if (url && url[0]) {
        strlcpy(s_last_url, url, sizeof(s_last_url));
    }
    persist_schedule(true);
}

static void capture_cookie(const char *sc)
{
    if (!sc || !sc[0]) {
        return;
    }
    char tmp[192];
    strlcpy(tmp, sc, sizeof(tmp));
    char *cut = strchr(tmp, ';');
    if (cut) {
        *cut = 0;
    }
    if (!strchr(tmp, '=')) {
        return;
    }
    strlcpy(s_cookie, tmp, sizeof(s_cookie));
    ESP_LOGI(TAG, "cookie %s", s_cookie);
}

static void trim_line(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\r' || s[n - 1] == '\n' || s[n - 1] == ' ')) {
        s[--n] = 0;
    }
}

static esp_err_t http_event(esp_http_client_event_t *evt)
{
    hls_buf_t *g = s_http_out;
    if (evt->event_id == HTTP_EVENT_ON_HEADER) {
        if (evt->header_key && strcasecmp(evt->header_key, "Set-Cookie") == 0) {
            capture_cookie(evt->header_value);
        }
    } else if (evt->event_id == HTTP_EVENT_ON_DATA && g && evt->data && evt->data_len > 0) {
        if (g->len + (size_t)evt->data_len > g->cap) {
            size_t ncap = g->cap ? g->cap : 16384;
            while (ncap < g->len + (size_t)evt->data_len) ncap *= 2;
            if (ncap > 2u * 1024 * 1024) {  // sanity limit
                return ESP_FAIL;
            }
            uint8_t *nb = heap_caps_realloc(g->buf, ncap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!nb) {
                return ESP_FAIL;
            }
            g->buf = nb;
            g->cap = ncap;
        }
        memcpy(g->buf + g->len, evt->data, evt->data_len);
        g->len += (size_t)evt->data_len;
    }
    return ESP_OK;
}

static int http_get(const char *url, hls_buf_t *out)
{
    out->len = 0;
    http_lock_take(portMAX_DELAY);
    s_http_out = out;

    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 4000,
        .buffer_size = 4096,
        .buffer_size_tx = 1024,
        .user_agent = HLS_UA,
        .event_handler = http_event,
        .skip_cert_common_name_check = false,
        .crt_bundle_attach = esp_crt_bundle_attach,  /* also for http: a 301/302 to https needs it */
        .keep_alive_enable = false,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        s_http_out = NULL;
        http_lock_give();
        return -1;
    }
    if (s_cookie[0]) {
        esp_http_client_set_header(c, "Cookie", s_cookie);
    }
    esp_err_t err = esp_http_client_perform(c);
    int code = esp_http_client_get_status_code(c);
    esp_http_client_cleanup(c);
    s_http_out = NULL;
    http_lock_give();

    if (s_abort) {
        return -2;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "GET fail %s %s", url, esp_err_to_name(err));
        return -1;
    }
    if (code < 200 || code >= 400) {
        ESP_LOGW(TAG, "HTTP %d %s", code, url);
        if (out->len > 0) {
            out->buf[out->len < out->cap ? out->len : out->cap - 1] = 0;
            ESP_LOGW(TAG, "body: %s", (char *)out->buf);
        }
        return code;
    }
    s_net_rx_tick = xTaskGetTickCount();
    return code;
}

static void resolve_relative(const char *base, const char *ref, char *out, size_t out_sz)
{
    if (strncmp(ref, "http://", 7) == 0 || strncmp(ref, "https://", 8) == 0) {
        strlcpy(out, ref, out_sz);
        return;
    }
    if (ref[0] == '/' && ref[1] == '/') {
        const char *scheme = strstr(base, "://");
        if (!scheme) {
            snprintf(out, out_sz, "https:%s", ref);
        } else {
            snprintf(out, out_sz, "%.*s%s", (int)(scheme - base + 1), base, ref);
        }
        return;
    }
    const char *scheme = strstr(base, "://");
    const char *path = scheme ? strchr(scheme + 3, '/') : strchr(base, '/');
    if (ref[0] == '/') {
        if (!path) {
            snprintf(out, out_sz, "%s%s", base, ref);
        } else {
            snprintf(out, out_sz, "%.*s%s", (int)(path - base), base, ref);
        }
        return;
    }
    char dir[512];
    strlcpy(dir, base, sizeof(dir));
    char *q = strchr(dir, '?');
    if (q) {
        *q = 0;
    }
    char *slash = strrchr(dir, '/');
    if (slash && path && slash >= (dir + (path - base))) {
        slash[1] = 0;
    } else {
        strlcat(dir, "/", sizeof(dir));
    }
    snprintf(out, out_sz, "%s%s", dir, ref);
}

static int parse_bandwidth(const char *line)
{
    const char *p = strstr(line, "BANDWIDTH=");
    if (!p) {
        return 128000;
    }
    return atoi(p + 10);
}

static bool next_uri_line(char *body, char **cursor, char *line, size_t line_sz)
{
    char *p = *cursor;
    while (p && *p) {
        char *nl = strchr(p, '\n');
        size_t n = nl ? (size_t)(nl - p) : strlen(p);
        if (n >= line_sz) {
            n = line_sz - 1;
        }
        memcpy(line, p, n);
        line[n] = 0;
        trim_line(line);
        p = nl ? nl + 1 : p + strlen(p);
        *cursor = p;
        if (line[0] && line[0] != '#') {
            return true;
        }
    }
    return false;
}

/* Is this variant a better choice than the one of best bit/s (0 = none yet)? The best sound up
 * to HLS_BEST_BPS: a 10 s segment of that still fits in SEG_CAP. Above it, and for streams
 * with a picture, the smallest one. */
#define HLS_BEST_BPS 140000
static bool variant_better(const char *inf, int bw, int best)
{
    if (bw <= 0) {
        return false;
    }
    if (strstr(inf, "RESOLUTION=") || strstr(inf, "avc1") || strstr(inf, "hvc1")) {
        return !best || bw <= best;
    }
    if (!best || best > HLS_BEST_BPS) {
        return !best || bw < best;
    }
    return bw <= HLS_BEST_BPS && bw > best;
}

static bool resolve_media_playlist(const char *url, char *media, size_t media_sz, int *as_hls)
{
    if (as_hls) {
        *as_hls = 1;
    }
    hls_buf_t pl = {
        .buf = heap_caps_malloc(PLAYLIST_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
        .cap = PLAYLIST_CAP - 1,
        .len = 0,
    };
    if (!pl.buf) {
        return false;
    }

    char current[512];
    strlcpy(current, url, sizeof(current));

    for (int hop = 0; hop < 4; hop++) {
        ESP_LOGI(TAG, "playlist %s", current);
        int code = http_get(current, &pl);
        if (code < 0) {
            for (int retry = 0; retry < 6 && code < 0 && !s_abort; retry++) {
                ESP_LOGW(TAG, "playlist retry %d", retry + 1);
                vTaskDelay(pdMS_TO_TICKS(400));
                code = http_get(current, &pl);
            }
            if (code < 0) {
                free(pl.buf);
                return false;
            }
        }
        pl.buf[pl.len] = 0;
        char *body = (char *)pl.buf;
        if (!strstr(body, "#EXTM3U")) {
            char *cur = body;
            char ref[384];
            if (next_uri_line(body, &cur, ref, sizeof(ref)) &&
                (strncmp(ref, "http://", 7) == 0 || strncmp(ref, "https://", 8) == 0)) {
                strlcpy(media, ref, media_sz);
            } else {
                strlcpy(media, url, media_sz);
            }
            if (as_hls) {
                *as_hls = 0;
            }
            free(pl.buf);
            return true;
        }
        if (strstr(body, "#EXT-X-STREAM-INF")) {
            int best_score = 0;
            char best[512] = {0};
            char *p = body;
            while (p) {
                char *inf = strstr(p, "#EXT-X-STREAM-INF");
                if (!inf) {
                    break;
                }
                char *nl = strchr(inf, '\n');
                if (!nl) {
                    break;
                }
                char inf_line[256];
                size_t n = (size_t)(nl - inf);
                if (n >= sizeof(inf_line)) {
                    n = sizeof(inf_line) - 1;
                }
                memcpy(inf_line, inf, n);
                inf_line[n] = 0;
                int bw = parse_bandwidth(inf_line);
                char *cur = nl + 1;
                char ref[384];
                if (next_uri_line(body, &cur, ref, sizeof(ref)) && variant_better(inf_line, bw, best_score)) {
                    best_score = bw;
                    strlcpy(best, ref, sizeof(best));
                }
                p = nl + 1;
            }
            if (!best[0]) {
                strlcpy(media, current, media_sz);
                free(pl.buf);
                return true;
            }
            char next[512];
            resolve_relative(current, best, next, sizeof(next));
            ESP_LOGI(TAG, "variant bw=%d -> %s", best_score, next);
            strlcpy(current, next, sizeof(current));
            continue;
        }
        if (strstr(body, "#EXT-X-TARGETDURATION") || strstr(body, "#EXTINF")) {
            strlcpy(media, current, media_sz);
            if (as_hls) {
                *as_hls = 1;
            }
            free(pl.buf);
            return true;
        }
        char *cur = body;
        char ref[384];
        if (next_uri_line(body, &cur, ref, sizeof(ref))) {
            resolve_relative(current, ref, media, media_sz);
            if (as_hls) {
                *as_hls = 0;
            }
            ESP_LOGI(TAG, "m3u stream %s", media);
            free(pl.buf);
            return true;
        }
        strlcpy(media, current, media_sz);
        free(pl.buf);
        return true;
    }
    strlcpy(media, current, media_sz);
    free(pl.buf);
    return true;
}

static size_t ts_to_adts(uint8_t *buf, size_t n)
{
    if (n < 188 || buf[0] != 0x47) {
        return n;
    }
    size_t w = 0;
    int audio_pid = -1;
    for (size_t i = 0; i + 188 <= n; i += 188) {
        if (buf[i] != 0x47) {
            continue;
        }
        int pusi = (buf[i + 1] >> 6) & 1;
        int pid = ((buf[i + 1] & 0x1F) << 8) | buf[i + 2];
        if (pid == 0x1FFF || pid == 0) {
            continue;
        }
        int afc = (buf[i + 3] >> 4) & 3;
        int off = 4;
        if (afc == 2 || afc == 3) {
            int afl = buf[i + 4];
            off = 5 + afl;
        }
        if (off >= 188) {
            continue;
        }
        uint8_t *pl = buf + i + off;
        int plen = 188 - off;
        if (plen <= 0) {
            continue;
        }
        if (pusi && plen >= 9 && pl[0] == 0x00 && pl[1] == 0x00 && pl[2] == 0x01) {
            int sid = pl[3];
            int hlen = pl[8];
            int skip = 9 + hlen;
            if (sid < 0xC0 || sid > 0xDF || skip > plen) {
                continue;
            }
            audio_pid = pid;
            int copy = plen - skip;
            if (copy > 0 && w + (size_t)copy <= n) {
                memmove(buf + w, pl + skip, (size_t)copy);
                w += (size_t)copy;
            }
        } else if (audio_pid >= 0 && pid == audio_pid) {
            if (w + (size_t)plen <= n) {
                memmove(buf + w, pl, (size_t)plen);
                w += (size_t)plen;
            }
        }
    }
    return w;
}

static int collect_segments(char *body, char segs[][384], char titles[][96], int64_t *air, int max)
{
    int n = 0;
    int64_t at = 0; /* on-air time of the next segment */
    int dur_ms = 0;
    char pending[96] = {0};
    char *p = body;
    while (p && *p && n < max) {
        char *nl = strchr(p, '\n');
        size_t ln = nl ? (size_t)(nl - p) : strlen(p);
        char line[384];
        if (ln >= sizeof(line)) {
            ln = sizeof(line) - 1;
        }
        memcpy(line, p, ln);
        line[ln] = 0;
        if (ln && line[ln - 1] == '\r') {
            line[--ln] = 0;
        }
        if (!strncmp(line, "#EXTINF:", 8)) {
            const char *comma = strchr(line, ',');
            dur_ms = (int)(strtof(line + 8, NULL) * 1000.0f);
            pending[0] = 0;
            if (comma && comma[1] && comma[1] != '\r') {
                strlcpy(pending, comma + 1, sizeof(pending));
            }
        } else if (!strncmp(line, "#EXT-X-PROGRAM-DATE-TIME:", 25)) {
            at = air_time_ms(line + 25);
        } else if (line[0] && line[0] != '#') {
            strlcpy(segs[n], line, 384);
            air[n] = at;
            if (at) {
                at += dur_ms;
            }
            if (titles) {
                strlcpy(titles[n], pending, 96);
            }
            pending[0] = 0;
            n++;
        }
        p = nl ? nl + 1 : p + strlen(p);
    }
    return n;
}

/* Which segment to begin with. Normally the last but one; but some stations ask players to
 * start from the beginning of the (one minute long) list, and their song titles are timed for
 * that: #EXT-X-START:TIME-OFFSET=0. It also gives a far bigger reserve against hiccups.
 * A list that does not fit in MAX_SEGS may be hours long: not from its beginning. */
static int first_segment(const char *body, int n)
{
    const char *p = strstr(body, "#EXT-X-START:");
    p = p ? strstr(p, "TIME-OFFSET=") : NULL;
    if (p && n < MAX_SEGS) {
        float off = strtof(p + 12, NULL);
        if (off >= 0.0f && off < 1.0f && p[12] != '-') {
            return 0;
        }
    }
    return n > 1 ? n - 2 : 0;
}

static int parse_media_seq(const char *body)
{
    const char *p = strstr(body, "#EXT-X-MEDIA-SEQUENCE:");
    if (!p) {
        return -1;
    }
    return atoi(p + 22);
}

static int seg_same(const char *a, const char *b)
{
    if (!a || !b) {
        return 0;
    }
    for (;;) {
        char ca = *a;
        char cb = *b;
        if (ca == '?' || ca == '#') {
            ca = 0;
        }
        if (cb == '?' || cb == '#') {
            cb = 0;
        }
        if (ca != cb) {
            return 0;
        }
        if (!ca) {
            return 1;
        }
        a++;
        b++;
    }
}

static size_t skip_id3(const uint8_t *p, size_t n)
{
    size_t off = 0;
    while (off + 10 <= n && p[off] == 'I' && p[off + 1] == 'D' && p[off + 2] == '3') {
        size_t sz = ((p[off + 6] & 0x7f) << 21) | ((p[off + 7] & 0x7f) << 14) |
                    ((p[off + 8] & 0x7f) << 7) | (p[off + 9] & 0x7f);
        size_t tot = 10 + sz;
        if (p[off + 5] & 0x10) {
            tot += 10;
        }
        if (off + tot > n) {
            return n;
        }
        ESP_LOGD(TAG, "skip ID3 %u", (unsigned)tot);
        off += tot;
    }
    return off;
}

static int utf8_ok(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        if (*p < 0x80) {
            p++;
        } else if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
            p += 2;
        } else if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
            p += 3;
        } else if ((p[0] & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 &&
                   (p[3] & 0xC0) == 0x80) {
            p += 4;
        } else {
            return 0;
        }
    }
    return 1;
}

static void latin1_to_utf8(const char *in, char *out, size_t n)
{
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && o + 1 < n; p++) {
        if (*p < 0x80) {
            out[o++] = (char)*p;
        } else {
            if (o + 3 > n) {
                break;
            }
            out[o++] = (char)(0xC0 | (*p >> 6));
            out[o++] = (char)(0x80 | (*p & 0x3F));
        }
    }
    out[o] = 0;
}

static void utf16_to_utf8(const uint8_t *p, size_t n, int be, char *out, size_t outn)
{
    size_t o = 0, i = 0;
    if (n >= 2 && ((p[0] == 0xFF && p[1] == 0xFE) || (p[0] == 0xFE && p[1] == 0xFF))) {
        be = p[0] == 0xFE;
        i = 2;
    }
    while (i + 1 < n && o + 1 < outn) {
        uint16_t c = be ? (uint16_t)((p[i] << 8) | p[i + 1]) : (uint16_t)(p[i] | (p[i + 1] << 8));
        i += 2;
        if (c == 0) {
            break;
        }
        if (c < 0x80) {
            out[o++] = (char)c;
        } else if (c < 0x800) {
            if (o + 3 > outn) {
                break;
            }
            out[o++] = (char)(0xC0 | (c >> 6));
            out[o++] = (char)(0x80 | (c & 0x3F));
        } else {
            if (o + 4 > outn) {
                break;
            }
            out[o++] = (char)(0xE0 | (c >> 12));
            out[o++] = (char)(0x80 | ((c >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (c & 0x3F));
        }
    }
    out[o] = 0;
}

static void text_to_utf8(uint8_t enc, const uint8_t *p, size_t n, char *out, size_t outn)
{
    if (!outn) {
        return;
    }
    out[0] = 0;
    if (!p || !n) {
        return;
    }
    if (enc == 0) {
        char tmp[160];
        size_t i = 0;
        while (i < n && i + 1 < sizeof(tmp) && p[i]) {
            tmp[i] = (char)p[i];
            i++;
        }
        tmp[i] = 0;
        if (utf8_ok(tmp)) {
            strlcpy(out, tmp, outn);
        } else {
            latin1_to_utf8(tmp, out, outn);
        }
        return;
    }
    if (enc == 3) {
        size_t i = 0;
        while (i < n && i + 1 < outn && p[i]) {
            out[i] = (char)p[i];
            i++;
        }
        out[i] = 0;
        return;
    }
    utf16_to_utf8(p, n, enc == 2, out, outn);
}

static void meta_norm(const char *in, char *out, size_t n)
{
    if (!in) {
        out[0] = 0;
        return;
    }
    while (*in == ' ' || *in == '\t') {
        in++;
    }
    if (utf8_ok(in)) {
        strlcpy(out, in, n);
    } else {
        latin1_to_utf8(in, out, n);
    }
    size_t L = strlen(out);
    while (L && (out[L - 1] == ' ' || out[L - 1] == '\t')) {
        out[--L] = 0;
    }
}

static void meta_set_parts(const char *artist, const char *title)
{
    char t[96] = {0};
    char a[96] = {0};
    if (title && title[0]) {
        meta_norm(title, t, sizeof(t));
    }
    if (artist && artist[0]) {
        meta_norm(artist, a, sizeof(a));
    }
    if (!t[0] && !a[0]) {
        return;
    }
    int same = 1;
    if (t[0] && strcmp(s_title, t)) {
        same = 0;
    }
    if (a[0] && strcmp(s_artist, a)) {
        same = 0;
    }
    if (t[0]) {
        strlcpy(s_title, t, sizeof(s_title));
    }
    if (a[0]) {
        strlcpy(s_artist, a, sizeof(s_artist));
    }
    if (!same) {
        ESP_LOGI(TAG, "track %s%s%s", s_artist, s_artist[0] ? " - " : "", s_title);
    }
}

static void meta_set_track(const char *text)
{
    char tmp[160];
    meta_norm(text, tmp, sizeof(tmp));
    if (!tmp[0] || !strncmp(tmp, "<?xml", 5)) {
        return;
    }
    char *sep = strstr(tmp, " - ");
    if (sep && sep != tmp) {
        *sep = 0;
        meta_set_parts(tmp, sep + 3);
    } else {
        if (s_src == SRC_STREAM) {
            s_artist[0] = 0; /* not the artist of the previous song */
        }
        meta_set_parts(NULL, tmp);
    }
}

static bool xml_tag(const char *s, const char *tag, char *out, size_t n)
{
    char open[48];
    char close[48];
    snprintf(open, sizeof(open), "<%s>", tag);
    snprintf(close, sizeof(close), "</%s>", tag);
    const char *a = strstr(s, open);
    const char *b = a ? strstr(a, close) : NULL;
    if (!a || !b || b <= a + strlen(open)) {
        return false;
    }
    a += strlen(open);
    size_t L = (size_t)(b - a);
    if (L >= n) {
        L = n - 1;
    }
    memcpy(out, a, L);
    out[L] = 0;
    return L > 0;
}

static uint32_t id3_u32(const uint8_t *p, int synch)
{
    if (synch) {
        return ((uint32_t)(p[0] & 0x7f) << 21) | ((uint32_t)(p[1] & 0x7f) << 14) |
               ((uint32_t)(p[2] & 0x7f) << 7) | (uint32_t)(p[3] & 0x7f);
    }
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void id3_scan(const uint8_t *p, size_t n)
{
    size_t off = 0;
    char title[96] = {0};
    char artist[96] = {0};
    int found = 0;
    while (off + 10 <= n && p[off] == 'I' && p[off + 1] == 'D' && p[off + 2] == '3') {
        int ver = p[off + 3];
        size_t sz = id3_u32(p + off + 6, 1);
        size_t start = off + 10;
        size_t end = start + sz;
        if (p[off + 5] & 0x10) {
            end += 10;
        }
        if (end > n) {
            end = n;
        }
        size_t f = start;
        if ((p[off + 5] & 0x40) && f + 4 <= end) {
            f += id3_u32(p + f, ver >= 4) + (ver >= 4 ? 0 : 4);
        }
        while (f + 10 <= end) {
            if (!p[f]) {
                break;
            }
            char id[5] = {(char)p[f], (char)p[f + 1], (char)p[f + 2], (char)p[f + 3], 0};
            uint32_t fs = id3_u32(p + f + 4, ver >= 4);
            f += 10;
            if (fs == 0 || f + fs > end) {
                break;
            }
            const uint8_t *body = p + f;
            size_t blen = fs;
            if (blen > 0 && (!strcmp(id, "TIT2") || !strcmp(id, "TT2"))) {
                text_to_utf8(body[0], body + 1, blen - 1, title, sizeof(title));
                found = 1;
            } else if (blen > 0 && (!strcmp(id, "TPE1") || !strcmp(id, "TP1"))) {
                text_to_utf8(body[0], body + 1, blen - 1, artist, sizeof(artist));
                found = 1;
            } else if (blen > 2 && !strcmp(id, "TXXX")) {
                uint8_t enc = body[0];
                char desc[40] = {0};
                char val[96] = {0};
                size_t i = 1;
                if (enc == 0 || enc == 3) {
                    size_t d = 0;
                    while (i < blen && body[i] && d + 1 < sizeof(desc)) {
                        desc[d++] = (char)body[i++];
                    }
                    if (i < blen && body[i] == 0) {
                        i++;
                    }
                    text_to_utf8(enc, body + i, blen > i ? blen - i : 0, val, sizeof(val));
                }
                if (val[0] && (strstr(desc, "treamTitle") || strstr(desc, "treamtitle") ||
                               !strcasecmp(desc, "title") || !strcasecmp(desc, "StreamTitle"))) {
                    strlcpy(title, val, sizeof(title));
                    found = 1;
                }
            }
            f += fs;
        }
        off = end;
    }
    if (found && title[0]) {
        meta_set_parts(artist, title);
    }
}

static int adts_hdr(const uint8_t *p, size_t n)
{
    if (n < 7 || p[0] != 0xff || (p[1] & 0xf6) != 0xf0) {
        return 0;
    }
    int fl = ((p[3] & 3) << 11) | (p[4] << 3) | ((p[5] & 0xe0) >> 5);
    if (fl < 7 || fl > 8191) {
        return 0;
    }
    return fl;
}

/* MPEG audio (MP1/2/3) frame length from its 4-byte header, 0 = not a valid header. */
static int mp3_frame_len(const uint8_t *p, size_t n)
{
    static const uint16_t br_tab[5][15] = {
        {0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448}, /* V1 L1 */
        {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384},    /* V1 L2 */
        {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320},     /* V1 L3 */
        {0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256},    /* V2 L1 */
        {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160},         /* V2 L2/L3 */
    };
    static const uint16_t sr_tab[3] = {44100, 48000, 32000};
    if (n < 4 || p[0] != 0xff || (p[1] & 0xe0) != 0xe0) {
        return 0;
    }
    int ver = (p[1] >> 3) & 3;   /* 0 = 2.5, 2 = 2, 3 = 1 */
    int layer = (p[1] >> 1) & 3; /* 1 = L3, 2 = L2, 3 = L1 */
    int bri = p[2] >> 4;
    int sri = (p[2] >> 2) & 3;
    int pad = (p[2] >> 1) & 1;
    if (ver == 1 || layer == 0 || bri == 0 || bri == 15 || sri == 3) {
        return 0;
    }
    int row;
    if (ver == 3) {
        row = (layer == 3) ? 0 : (layer == 2) ? 1 : 2;
    } else {
        row = (layer == 3) ? 3 : 4;
    }
    int br = br_tab[row][bri] * 1000;
    int sr = sr_tab[sri] >> ((ver == 3) ? 0 : (ver == 2) ? 1 : 2);
    int len;
    if (layer == 3) {
        len = (12 * br / sr + pad) * 4;
    } else if (layer == 1 && ver != 3) {
        len = 72 * br / sr + pad;
    } else {
        len = 144 * br / sr + pad;
    }
    return (len >= 24 && len <= 8192) ? len : 0;
}

static size_t find_adts(const uint8_t *p, size_t n, size_t from)
{
    for (size_t i = from; i + 7 <= n; i++) {
        int fl = adts_hdr(p + i, n - i);
        if (!fl) {
            continue;
        }
        if ((size_t)fl > n - i) {
            return i;
        }
        if (i + (size_t)fl == n || adts_hdr(p + i + (size_t)fl, n - i - (size_t)fl)) {
            return i;
        }
    }
    return n;
}

/* Leftover input the decoder did not take (only on a hard error) — prepended to the
 * next chunk. Normal input is cached by the simple decoder's own parser. */
EXT_RAM_BSS_ATTR static uint8_t s_dec_hold[65536];
static size_t s_dec_hold_n;
static int s_dec_hold_kind = -1;
static uint32_t s_dec_hold_gen;

/* Ogg FLAC (Hard Dance Radio etc.): native fLaC lives inside Ogg pages.
 * Rest = unfinished page + (after a chained-stream BOS) the pages of the next stream,
 * so it must hold a whole input chunk plus one max Ogg page. */
#define OGG_REST_CAP (CHUNK_CAP + 65536)
EXT_RAM_BSS_ATTR static uint8_t s_ogg_rest[OGG_REST_CAP];
static size_t s_ogg_rest_n;
static int s_ogg_want_flac = 1;
static int s_ogg_had_pages;

static void dec_hold_clear(void)
{
    s_est_bytes = 0;
    s_est_frames = 0;
    s_dec_hold_n = 0;
    s_dec_hold_kind = -1;
    s_ogg_rest_n = 0;
    s_ogg_want_flac = 1;
    s_ogg_had_pages = 0;
}

/* Ogg page header with the BOS flag (start of a new logical stream). Icecast Ogg
 * streams are "chained": every track starts a new stream with fresh headers. */
static bool ogg_is_bos(const uint8_t *p, size_t n)
{
    return n >= 27 && !memcmp(p, "OggS", 4) && p[4] == 0 && (p[5] & 0x02);
}

static size_t ogg_find_bos(const uint8_t *p, size_t n, size_t from)
{
    for (size_t i = from; i + 27 <= n; i++) {
        if (p[i] == 'O' && ogg_is_bos(p + i, n - i)) {
            return i;
        }
    }
    return n;
}

/* The library's FLAC parser takes the frame size limit from STREAMINFO. Live encoders leave
 * that field 0 ("unknown"), and then it assumes 20480 bytes and throws away every bigger
 * frame ("Not found frame in max frame size 20480" in the log). 48 kHz / 24-bit stereo with
 * 4096-sample blocks reaches ~24.6 KB: each lost frame is an 85 ms gap. So write the real
 * worst case (uncompressed block) into the empty field. The decoder itself ignores it.
 * p = start of the native stream ("fLaC"). */
#define FLAC_LIB_MAX_FRAME 20480u
void player_flac_fix_header(uint8_t *p, size_t n)
{
    if (!p || n < 26 || memcmp(p, "fLaC", 4) != 0 || (p[4] & 0x7f) != 0) {
        return;
    }
    if (p[15] || p[16] || p[17]) {
        return; /* the encoder gave the real maximum */
    }
    uint32_t block = ((uint32_t)p[10] << 8) | p[11];
    uint32_t ch = ((p[20] >> 1) & 7u) + 1u;
    uint32_t bits = (((p[20] & 1u) << 4) | (p[21] >> 4)) + 1u;
    /* bits + 1: the side channel of a stereo pair is one bit wider; 64: headers and CRC */
    uint32_t worst = block * ch * (bits + 1u) / 8u + 64u;
    if (worst <= FLAC_LIB_MAX_FRAME) {
        return;
    }
    if (worst > 512u * 1024u) {
        worst = 512u * 1024u;
    }
    p[15] = (uint8_t)(worst >> 16);
    p[16] = (uint8_t)(worst >> 8);
    p[17] = (uint8_t)worst;
    ESP_LOGI(TAG, "FLAC %u bit, block %u: frame limit set to %u bytes", (unsigned)bits, (unsigned)block,
             (unsigned)worst);
}

/* Artist and title from the Vorbis comment of a FLAC header. Stations such as GGRN send no
 * ICY titles at all, only this block at the start of every (chained) track. */
static volatile bool s_icy_titles; /* this connection sends ICY titles: they win */
static void flac_read_tags(const uint8_t *p, size_t n)
{
    if (s_chime || (s_src != SRC_SD && (s_src != SRC_STREAM || s_icy_titles)) || n < 8 || memcmp(p, "fLaC", 4)) {
        return;
    }
    size_t i = 4;
    bool last = false;
    while (!last && i + 4 <= n) {
        int type = p[i] & 0x7f;
        last = (p[i] & 0x80) != 0;
        size_t len = ((size_t)p[i + 1] << 16) | ((size_t)p[i + 2] << 8) | p[i + 3];
        i += 4;
        if (len > n - i) {
            return;
        }
        if (type != 4) {
            i += len;
            continue;
        }
        const uint8_t *q = p + i;
        const uint8_t *end = q + len;
        char artist[96] = {0};
        char title[96] = {0};
        uint32_t skip = 1; /* the vendor string comes first, then the number of comments */
        uint32_t cnt = 1;
        while (cnt && end - q >= 4) {
            uint32_t l = q[0] | ((uint32_t)q[1] << 8) | ((uint32_t)q[2] << 16) | ((uint32_t)q[3] << 24);
            q += 4;
            if (l > (size_t)(end - q)) {
                break;
            }
            if (skip) {
                skip = 0;
                q += l;
                if (end - q < 4) {
                    break;
                }
                cnt = q[0] | ((uint32_t)q[1] << 8) | ((uint32_t)q[2] << 16) | ((uint32_t)q[3] << 24);
                q += 4;
                continue;
            }
            char *dst = NULL;
            size_t key = 0;
            if (l > 7 && !strncasecmp((const char *)q, "artist=", 7)) {
                dst = artist;
                key = 7;
            } else if (l > 6 && !strncasecmp((const char *)q, "title=", 6)) {
                dst = title;
                key = 6;
            }
            if (dst && !dst[0]) {
                size_t m = l - key < 95 ? l - key : 95;
                memcpy(dst, q + key, m);
                while (l - key > 95 && m && (q[key + m] & 0xC0) == 0x80) {
                    m--; /* do not cut a UTF-8 character */
                }
                dst[m] = 0;
            }
            q += l;
            cnt--;
        }
        if (title[0]) {
            if (!artist[0]) {
                s_artist[0] = 0;
            }
            meta_set_parts(artist, title);
        }
        return;
    }
}

/* Unwrap Ogg pages into a native FLAC byte stream.
 * *restart = 1: a new chained stream begins in s_ogg_rest — the caller must reset the
 * decoder and call again with no new data. */
static int ogg_flac_take(const uint8_t *src, size_t n, uint8_t **out, size_t *outn, int fresh, int *restart)
{
    *out = NULL;
    *outn = 0;
    *restart = 0;
    if (fresh) {
        s_ogg_rest_n = 0;
        s_ogg_want_flac = 1;
        s_ogg_had_pages = 0;
    }
    size_t tot = s_ogg_rest_n + n;
    if (!tot) {
        return 0;
    }
    uint8_t *buf = heap_caps_malloc(tot, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        return 0;
    }
    if (s_ogg_rest_n) {
        memcpy(buf, s_ogg_rest, s_ogg_rest_n);
    }
    if (n) {
        memcpy(buf + s_ogg_rest_n, src, n);
    }
    s_ogg_rest_n = 0;

    uint8_t *pay = heap_caps_malloc(tot + 8, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!pay) {
        heap_caps_free(buf);
        return 0;
    }
    size_t po = 0;
    size_t i = 0;
    while (i + 27 <= tot) {
        if (memcmp(buf + i, "OggS", 4) != 0 || buf[i + 4] != 0) {
            i++;
            continue;
        }
        if ((buf[i + 5] & 0x02) && s_ogg_had_pages) {
            /* next track of a chained stream: stop here, decoder restarts on it */
            s_ogg_had_pages = 0;
            *restart = 1;
            break;
        }
        uint8_t nseg = buf[i + 26];
        if (i + 27 + nseg > tot) {
            break;
        }
        size_t plen = 0;
        for (uint8_t s = 0; s < nseg; s++) {
            plen += buf[i + 27 + s];
        }
        if (i + 27 + nseg + plen > tot) {
            break;
        }
        memcpy(pay + po, buf + i + 27 + nseg, plen);
        po += plen;
        i += 27 + nseg + plen;
        s_ogg_had_pages = 1;
    }
    if (i < tot) {
        size_t left = tot - i;
        if (left > sizeof(s_ogg_rest)) {
            /* keep the newest bytes, the parser resyncs on "OggS" */
            i = tot - sizeof(s_ogg_rest);
            left = sizeof(s_ogg_rest);
        }
        memcpy(s_ogg_rest, buf + i, left);
        s_ogg_rest_n = left;
    }
    heap_caps_free(buf);
    if (s_ogg_want_flac) {
        size_t k = 0;
        while (k + 4 <= po &&
               !(pay[k] == 'f' && pay[k + 1] == 'L' && pay[k + 2] == 'a' && pay[k + 3] == 'C')) {
            k++;
        }
        if (k + 4 > po) {
            heap_caps_free(pay);
            return 0;
        }
        memmove(pay, pay + k, po - k);
        po -= k;
        player_flac_fix_header(pay, po);
        flac_read_tags(pay, po);
        s_ogg_want_flac = 0;
    }
    if (!po) {
        heap_caps_free(pay);
        return 0;
    }
    *out = pay;
    *outn = po;
    return 1;
}

static TickType_t s_i2s_retry_at;
static int16_t *s_stereo;
static uint32_t s_stereo_cap;

/* One lock for the audio output: play_task and the USB task both run pcm_write()
 * (shared s_stereo realloc + tone state), and BT / DAC routing deletes or reroutes
 * s_tx from other tasks. Without it a write could use a freed channel or buffer. */
static SemaphoreHandle_t s_out_mu;
static portMUX_TYPE s_out_mu_init = portMUX_INITIALIZER_UNLOCKED;
static void out_lock(void)
{
    if (!s_out_mu) {
        SemaphoreHandle_t m = xSemaphoreCreateRecursiveMutex();
        portENTER_CRITICAL(&s_out_mu_init);
        if (!s_out_mu) {
            s_out_mu = m;
            m = NULL;
        }
        portEXIT_CRITICAL(&s_out_mu_init);
        if (m) {
            vSemaphoreDelete(m);
        }
    }
    xSemaphoreTakeRecursive(s_out_mu, portMAX_DELAY);
}
static void out_unlock(void)
{
    xSemaphoreGiveRecursive(s_out_mu);
}

#if defined(NEC_BOARD_S3DEVKIT)  /* RDA5807FP I2S code; used when KIT_FM_I2S_OUT */
/* Drop the FM full-duplex pair (caller holds out_lock). The next i2s_open makes a
 * plain TX channel again with the long DMA. */
static void fmi_close_locked(void)
{
    s_fmi_run = 0;
    if (!s_rx) {
        return;
    }
    i2s_channel_disable(s_rx);
    if (s_tx) {
        i2s_channel_disable(s_tx);
    }
    i2s_del_channel(s_rx);
    s_rx = NULL;
    if (s_tx) {
        i2s_del_channel(s_tx);
        s_tx = NULL;
    }
    ESP_LOGI(TAG, "FM I2S in closed");
}
#endif

static esp_err_t i2s_open_locked(uint32_t rate, uint8_t ch)
{
    (void)ch;
    if (s_i2s_released) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!rate) {
        rate = 44100;
    }
#if defined(NEC_BOARD_S3DEVKIT)  /* RDA5807FP I2S code; used when KIT_FM_I2S_OUT */
    if (s_rx && rate != s_i2s_rate) {
        fmi_close_locked();  // someone else (chime) needs another rate: FM is leaving
    }
#endif
    if (s_tx && rate == s_i2s_rate) {
        return ESP_OK;
    }
    if (xTaskGetTickCount() < s_i2s_retry_at) {
        return s_tx ? ESP_OK : ESP_ERR_NO_MEM;
    }
    i2s_std_clk_config_t clk = I2S_STD_CLK_DEFAULT_CONFIG(rate);
    i2s_std_slot_config_t slot = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
    if (s_tx) {
        /* Clock only — slot reconfig reallocates DMA and fails after TLS. */
        i2s_channel_disable(s_tx);
        if (s_i2s_released) {
            return ESP_ERR_INVALID_STATE;
        }
        esp_err_t err = i2s_channel_reconfig_std_clock(s_tx, &clk);
        if (err == ESP_OK) {
            err = i2s_channel_enable(s_tx);
        }
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "i2s clock %s, keep %lu Hz", esp_err_to_name(err), (unsigned long)s_i2s_rate);
            i2s_channel_enable(s_tx);
            s_i2s_retry_at = xTaskGetTickCount() + pdMS_TO_TICKS(2000);
            return err;
        }
        s_i2s_rate = rate;
        s_i2s_ch = 2;
        ESP_LOGI(TAG, "I2S clock %lu Hz stereo", (unsigned long)rate);
        return ESP_OK;
    }
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    /* Longer DMA so a short fetch stall does not click on AAC/MP3. */
    chan.dma_desc_num = 24;
    chan.dma_frame_num = 384;
    chan.auto_clear = true;
    esp_err_t err = i2s_new_channel(&chan, &s_tx, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s_new_channel %s", esp_err_to_name(err));
        s_tx = NULL;
        s_i2s_retry_at = xTaskGetTickCount() + pdMS_TO_TICKS(2000);
        return err;
    }
    i2s_std_config_t std = {
        .clk_cfg = clk,
        .slot_cfg = slot,
        .gpio_cfg =
            {
                .mclk = I2S_GPIO_UNUSED,
                .bclk = s_i2s_bclk,
                .ws = s_i2s_lrc,
                .dout = s_i2s_dout,
                .din = I2S_GPIO_UNUSED,
                .invert_flags = {.mclk_inv = false, .bclk_inv = false, .ws_inv = false},
            },
    };
    err = i2s_channel_init_std_mode(s_tx, &std);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s_init %s", esp_err_to_name(err));
        i2s_del_channel(s_tx);
        s_tx = NULL;
        return err;
    }
    err = i2s_channel_enable(s_tx);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s_enable %s", esp_err_to_name(err));
        i2s_del_channel(s_tx);
        s_tx = NULL;
        return err;
    }
    s_i2s_rate = rate;
    s_i2s_ch = 2;
    ESP_LOGI(TAG, "I2S %lu Hz stereo BCLK=%d LRC=%d DOUT=%d", (unsigned long)rate,
             s_i2s_bclk, s_i2s_lrc, s_i2s_dout);
    return ESP_OK;
}

static esp_err_t i2s_open(uint32_t rate, uint8_t ch)
{
    out_lock();
    esp_err_t e = i2s_open_locked(rate, ch);
    out_unlock();
    return e;
}

/* VU: RMS of what the speaker plays now. The decoder hands over whole blocks (a FLAC block
 * is 85 ms) and the I2S DMA holds another 0.2 s, so "everything written since the last look"
 * ran ahead of the sound, and a look between two blocks found nothing: the meter fell to
 * zero. The sound is cut into 10 ms slices, each with the moment it will be heard.
 * Writers hold the output lock, the UI task takes: a short spinlock between them. */
#define VU_SLICES 128
#define VU_DMA_FRAMES (24 * 384) /* same as chan.dma_desc_num * dma_frame_num in i2s_open */
typedef struct {
    uint64_t sq[2];
    uint32_t n;
    uint32_t at; /* us, when it starts to play */
} vu_slice_t;
static portMUX_TYPE s_vu_mux = portMUX_INITIALIZER_UNLOCKED;
EXT_RAM_BSS_ATTR static vu_slice_t s_vu_ring[VU_SLICES];
static uint32_t s_vu_w;       /* slices written since power-on */
static uint32_t s_vu_r;       /* slices already shown */
static uint32_t s_vu_end_us;  /* when the last slice ends, us; wraps, only differences count */

static uint32_t vu_now_us(void)
{
    return (uint32_t)((uint64_t)xTaskGetTickCount() * portTICK_PERIOD_MS * 1000u);
}

static void vu_note(const int16_t *pcm, int frames, int ch)
{
    uint32_t rate = s_i2s_rate >= 8000 ? s_i2s_rate : 44100;
    int step = (int)(rate / 100);
    uint32_t now = vu_now_us();
    int32_t lead = (int32_t)(s_vu_end_us - now);
    int32_t full = (int32_t)((uint64_t)(VU_DMA_FRAMES + frames) * 1000000u / rate);
    if (lead < 0) {
        s_vu_end_us = now; /* start, or the output ran dry */
    } else if (lead > full) {
        s_vu_end_us = now + (uint32_t)full;
    }
    for (int at = 0; at < frames; at += step) {
        int n = frames - at < step ? frames - at : step;
        uint64_t sl = 0;
        uint64_t sr = 0;
        if (ch >= 2) {
            const int16_t *p = pcm + 2 * at;
            for (int i = 0; i < n; i++) {
                int32_t l = p[2 * i];
                int32_t r = p[2 * i + 1];
                sl += (uint32_t)(l * l);
                sr += (uint32_t)(r * r);
            }
        } else {
            for (int i = 0; i < n; i++) {
                int32_t v = pcm[at + i];
                sl += (uint32_t)(v * v);
            }
            sr = sl;
        }
        taskENTER_CRITICAL(&s_vu_mux);
        vu_slice_t *s = &s_vu_ring[s_vu_w % VU_SLICES];
        s->sq[0] = sl;
        s->sq[1] = sr;
        s->n = (uint32_t)n;
        s->at = s_vu_end_us;
        s_vu_w++;
        s_vu_end_us += (uint32_t)((uint64_t)n * 1000000u / rate);
        taskEXIT_CRITICAL(&s_vu_mux);
    }
}

/* RMS since the last call, sine-calibrated (full-scale sine = 32767), 0..32767.
 * Taken before the volume control, so it is scaled by the UI volume here
 * (0% volume = empty meter). Not by the DAC headroom of vol_q15_out(),
 * or 100% would only reach a quarter of the meter on the PCM5102 route. */
void player_vu_take(int *left, int *right)
{
    static int s_last[2];
    uint64_t sq[2] = {0, 0};
    uint32_t n = 0;
    uint32_t now = vu_now_us();
    taskENTER_CRITICAL(&s_vu_mux);
    if (s_vu_w - s_vu_r > VU_SLICES) {
        s_vu_r = s_vu_w - VU_SLICES; /* nobody looked for a while: the old ones are gone */
    }
    while (s_vu_r != s_vu_w) {
        const vu_slice_t *s = &s_vu_ring[s_vu_r % VU_SLICES];
        if ((int32_t)(s->at - now) > 0) {
            break; /* still in the DMA */
        }
        if ((int32_t)(now - s->at) < 250000) {
            sq[0] += s->sq[0];
            sq[1] += s->sq[1];
            n += s->n;
        }
        s_vu_r++;
    }
    bool sounding = (int32_t)(s_vu_end_us - now) > 0;
    taskEXIT_CRITICAL(&s_vu_mux);
    int lv[2] = {0, 0};
    if (n) {
        /* level as heard: after the AGC too (its gain changes only slowly) */
        float k = 1.41421356f * (float)s_vol_q15 / 32767.0f * autovol_last_gain();
        for (int c = 0; c < 2; c++) {
            float v = sqrtf((float)sq[c] / (float)n) * k;
            lv[c] = v > 32767.0f ? 32767 : (int)v;
        }
    } else if (sounding) {
        lv[0] = s_last[0]; /* two looks within one slice (full redraw + VU tick) */
        lv[1] = s_last[1];
    }
    s_last[0] = lv[0];
    s_last[1] = lv[1];
    if (left) {
        *left = lv[0];
    }
    if (right) {
        *right = lv[1];
    }
}

/* Same 3-band IIR as ESP32-audioI2S setTone: 500 Hz shelf, 1800 Hz peak, 6000 Hz shelf. */
static int s_tone_bass;
static int s_tone_mid;
static int s_tone_treble;
static volatile int s_tone_gen;
static int s_tone_seen = -1;
static uint32_t s_tone_rate;
static int s_tone_on;
static int s_tone_boost;  /* largest band boost, dB: headroom the writer must keep */
static float s_tone_coef[3][5];
static float s_tone_state[3][4];

static int tone_clamp(int v)
{
    if (v < -12) {
        return -12;
    }
    if (v > 6) {
        return 6;
    }
    return v;
}

static void tone_low_shelf(float *c, float f, float gain, float q)
{
    float A = sqrtf(powf(10.0f, gain / 20.0f));
    float w0 = 2.0f * (float)M_PI * f;
    float cs = cosf(w0);
    float sn = sinf(w0);
    float alpha = sn / (2.0f * q);
    float ap = 2.0f * sqrtf(A) * alpha;
    float b0 = A * ((A + 1.0f) - (A - 1.0f) * cs + ap);
    float b1 = 2.0f * A * ((A - 1.0f) - (A + 1.0f) * cs);
    float b2 = A * ((A + 1.0f) - (A - 1.0f) * cs - ap);
    float a0 = (A + 1.0f) + (A - 1.0f) * cs + ap;
    float a1 = -2.0f * ((A - 1.0f) + (A + 1.0f) * cs);
    float a2 = (A + 1.0f) + (A - 1.0f) * cs - ap;
    c[0] = b0 / a0;
    c[1] = b1 / a0;
    c[2] = b2 / a0;
    c[3] = a1 / a0;
    c[4] = a2 / a0;
}

static void tone_high_shelf(float *c, float f, float gain, float q)
{
    float A = sqrtf(powf(10.0f, gain / 20.0f));
    float w0 = 2.0f * (float)M_PI * f;
    float cs = cosf(w0);
    float sn = sinf(w0);
    float alpha = sn / (2.0f * q);
    float ap = 2.0f * sqrtf(A) * alpha;
    float b0 = A * ((A + 1.0f) + (A - 1.0f) * cs + ap);
    float b1 = -2.0f * A * ((A - 1.0f) + (A + 1.0f) * cs);
    float b2 = A * ((A + 1.0f) + (A - 1.0f) * cs - ap);
    float a0 = (A + 1.0f) - (A - 1.0f) * cs + ap;
    float a1 = 2.0f * ((A - 1.0f) - (A + 1.0f) * cs);
    float a2 = (A + 1.0f) - (A - 1.0f) * cs - ap;
    c[0] = b0 / a0;
    c[1] = b1 / a0;
    c[2] = b2 / a0;
    c[3] = a1 / a0;
    c[4] = a2 / a0;
}

static void tone_peak(float *c, float f, int gain, float q)
{
    float A = powf(10.0f, gain / 40.0f);
    float w0 = 2.0f * (float)M_PI * f;
    float cw = cosf(w0);
    float sw = sinf(w0);
    float alpha = sw / (2.0f * q);
    float b0 = 1.0f + alpha * A;
    float b1 = -2.0f * cw;
    float b2 = 1.0f - alpha * A;
    float a0 = 1.0f + alpha / A;
    float a1 = -2.0f * cw;
    float a2 = 1.0f - alpha / A;
    c[0] = b0 / a0;
    c[1] = b1 / a0;
    c[2] = b2 / a0;
    c[3] = a1 / a0;
    c[4] = a2 / a0;
}

static float tone_norm(float hz, float rate)
{
    float f = hz / rate;
    if (f < 0.001f) {
        f = 0.001f;
    }
    if (f > 0.45f) {
        f = 0.45f;
    }
    return f;
}

void player_set_loudness(bool on)
{
    loudness_set_enabled(on);  /* a flag only: the audio writer picks it up next block */
}

bool player_loudness(void)
{
    return loudness_enabled();
}

void player_set_tone(int bass, int mid, int treble)
{
    s_tone_bass = tone_clamp(bass);
    s_tone_mid = tone_clamp(mid);
    s_tone_treble = tone_clamp(treble);
    s_tone_gen++;
}

static void tone_biquad(float *s, const float *c, float *w)
{
    float d0 = s[0] - c[3] * w[0] - c[4] * w[1];
    s[0] = c[0] * d0 + c[1] * w[0] + c[2] * w[1];
    w[1] = w[0];
    w[0] = d0;
    d0 = s[1] - c[3] * w[2] - c[4] * w[3];
    s[1] = c[0] * d0 + c[1] * w[2] + c[2] * w[3];
    w[3] = w[2];
    w[2] = d0;
}

static void tone_sync(uint32_t rate)
{
    int gen = s_tone_gen;
    if (!rate) {
        rate = 44100;
    }
    if (gen == s_tone_seen && rate == s_tone_rate) {
        return;
    }
    s_tone_seen = gen;
    s_tone_rate = rate;
    int bass = s_tone_bass;
    int mid = s_tone_mid;
    int treble = s_tone_treble;
    if (!bass && !mid && !treble) {
        s_tone_on = 0;
        return;
    }
    float sr = (float)rate;
    int boost = 0;
    if (bass > boost) {
        boost = bass;
    }
    if (mid > boost) {
        boost = mid;
    }
    if (treble > boost) {
        boost = treble;
    }
    s_tone_boost = boost;
    tone_low_shelf(s_tone_coef[0], tone_norm(500.0f, sr), (float)bass, 0.707f);
    tone_peak(s_tone_coef[1], tone_norm(1800.0f, sr), mid, 0.707f);
    tone_high_shelf(s_tone_coef[2], tone_norm(6000.0f, sr), (float)treble, 0.707f);
    memset(s_tone_state, 0, sizeof(s_tone_state));
    s_tone_on = 1;
}

/* g: volume and headroom in one factor (see pcm_write_locked) */
static void tone_frame(int16_t *lr, float g)
{
    float s[2] = {(float)lr[0] * g, (float)lr[1] * g};
    tone_biquad(s, s_tone_coef[0], s_tone_state[0]);
    tone_biquad(s, s_tone_coef[1], s_tone_state[1]);
    tone_biquad(s, s_tone_coef[2], s_tone_state[2]);
    for (int i = 0; i < 2; i++) {
        float x = s[i];
        if (x > 32767.0f) {
            x = 32767.0f;
        }
        if (x < -32768.0f) {
            x = -32768.0f;
        }
        lr[i] = (int16_t)lrintf(x);
    }
}

/* ---- gain stages around the filters ------------------------------------------
 * pre  (before tone/loudness, may boost): volume x AGC, limited by the filters' headroom
 * post (after them, only cuts, ramped per block): soft start x sleep fade x balance */
static volatile int s_bal;            /* -10 (left only) .. +10 (right only) */
static volatile int s_soft_on = 1;    /* fade-in on a new station / source */
static volatile float s_master_fade = 1.0f;  /* sleep timer fade-out, set by the UI */
static uint32_t s_fx_gen = UINT32_MAX;
static uint32_t s_fade_pos;           /* frames since the fade-in started */
static uint32_t s_fade_len;           /* 0 = no fade running */
static float s_post_l = 1.0f;         /* post gain at the end of the last block */
static float s_post_r = 1.0f;
static float s_pre_last = -1.0f;      /* pre gain of the last block, <0 = none yet */
#define PRE_RAMP_MS 4u                /* pre gain change is spread over this (see pcm_write_locked) */
#define SOFT_START_S 1.5f

void player_set_balance(int bal)
{
    s_bal = bal < -10 ? -10 : (bal > 10 ? 10 : bal);
}

int player_balance(void)
{
    return s_bal;
}

void player_set_soft_start(bool on)
{
    s_soft_on = on ? 1 : 0;
}

bool player_soft_start(void)
{
    return s_soft_on != 0;
}

void player_set_agc(bool on)
{
    autovol_set_enabled(on);
}

bool player_agc(void)
{
    return autovol_enabled();
}

void player_set_master_fade(float g)
{
    s_master_fade = g < 0.0f ? 0.0f : (g > 1.0f ? 1.0f : g);
}

static float fade_curve(uint32_t pos)
{
    if (!s_fade_len || pos >= s_fade_len) {
        return 1.0f;
    }
    float t = (float)pos / (float)s_fade_len;
    return t * t;  /* slow start, as the ear hears level */
}

/* stereo int16 in place, gain ramped from (l0,r0) to (l1,r1); all gains <= 1 */
static void post_gain(int16_t *lr, int frames, float l0, float l1, float r0, float r1)
{
    float dl = (l1 - l0) / (float)frames;
    float dr = (r1 - r0) / (float)frames;
    for (int i = 0; i < frames; i++) {
        lr[2 * i] = (int16_t)lrintf((float)lr[2 * i] * (l0 + dl * (float)i));
        lr[2 * i + 1] = (int16_t)lrintf((float)lr[2 * i + 1] * (r0 + dr * (float)i));
    }
}

static int16_t *stereo_buf(int frames)
{
    uint32_t need = (uint32_t)frames * 2u * sizeof(int16_t);
    if (need > s_stereo_cap) {
        int16_t *nbuf = heap_caps_realloc(s_stereo, need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!nbuf) {
            return NULL;
        }
        s_stereo = nbuf;
        s_stereo_cap = need;
    }
    return s_stereo;
}

static void pcm_write_locked(int16_t *pcm, int samples, uint8_t ch)
{
    if (samples <= 0 || !pcm) {
        return;
    }
    int src_ch = (ch >= 2) ? 2 : 1;
    vu_note(pcm, samples, src_ch);
    uint32_t rate = s_i2s_rate ? s_i2s_rate : 44100;
    tone_sync(rate);
    int vol = vol_q15_out();
    int vol_pct = s_vol_pct;
    /* the radio's own clips (hourly chime, doorbell, network voice) skip AGC and fade-in */
    const int own_clip = s_chime || s_net_busy || s_hello;
    uint32_t gen = s_gen;
    if (gen != s_fx_gen && !own_clip) {
        /* new station / track pick / source: fresh AGC level, fade in */
        s_fx_gen = gen;
        autovol_reset();
        s_fade_pos = 0;
        s_fade_len = s_soft_on ? (uint32_t)(SOFT_START_S * (float)rate) : 0;
    }
    /* everything below works on stereo: mono is doubled first (balance needs two sides) */
    int16_t *work = pcm;
    if (src_ch == 1) {
        work = stereo_buf(samples);
        if (!work) {
            return;
        }
        for (int i = samples - 1; i >= 0; i--) {
            work[2 * i] = pcm[i];
            work[2 * i + 1] = pcm[i];
        }
    }
    const int work_ch = 2;

    /* PRE: volume x AGC in float before the filters (better resolution at low volume).
     * Headroom is ONE factor min(gain, 10^(-boost/20)): it only cuts when the boost would
     * really clip. The old fixed pre-cut of 10^(-boost/20) on top of the volume made
     * "bass +6" just 6 dB quieter mids with the bass where it was. */
    const int loud = loudness_engaged(vol_pct);
    float pre = (float)vol / 32767.0f;
    if (!own_clip) {
        pre *= autovol_process(work, samples, 2, rate);
    }
    if (s_tone_on || loud) {
        float boost_db = (s_tone_on ? (float)s_tone_boost : 0.0f) +
                         (loud ? loudness_boost_db(vol_pct) : 0.0f);
        if (boost_db > 0.0f) {
            float lim = powf(10.0f, -boost_db / 20.0f);
            if (pre > lim) {
                pre = lim;
            }
        }
    }
    /* The pre gain moves block by block (AGC, its instant cut on a loud peak, volume knob).
     * A step at the block edge is a click as loud as the music: at 50 %+ it was heard as
     * crackle on dense masters. The first PRE_RAMP_MS go from the last block's gain. */
    float pre0 = s_pre_last < 0.0f ? pre : s_pre_last;
    s_pre_last = pre;
    int ramp = (int)(rate / (1000u / PRE_RAMP_MS));
    if (ramp > samples) {
        ramp = samples;
    }
    if (pre0 == pre) {
        ramp = 0;
    }
    if (s_tone_on) {
        float dg = ramp ? (pre - pre0) / (float)ramp : 0.0f;
        for (int i = 0; i < samples; i++) {
            tone_frame(work + (i * work_ch), i < ramp ? pre0 + dg * (float)i : pre);
        }
        pre = 1.0f;  /* volume and headroom are in already */
        ramp = 0;
    }
    if (loud) {
        /* we hold the output lock */
        loudness_process(work, samples, rate, vol_pct, ramp ? pre0 : pre, pre, ramp);
        pre = 1.0f;
        ramp = 0;
    }
    if (ramp) {
        float dg = (pre - pre0) / (float)ramp;
        for (int i = 0; i < ramp; i++) {
            float g = pre0 + dg * (float)i;
            for (int c = 0; c < 2; c++) {
                float x = (float)work[2 * i + c] * g;
                work[2 * i + c] = (int16_t)(x > 32767.0f ? 32767 : (x < -32768.0f ? -32768 : lrintf(x)));
            }
        }
    }
    if (pre != 1.0f) {
        int n = (samples - ramp) * 2;
        int16_t *w = work + 2 * ramp;
        if (pre < 1.0f) {
            int q = (int)lrintf(pre * 32768.0f);
            for (int i = 0; i < n; i++) {
                w[i] = (int16_t)(((int32_t)w[i] * q) >> 15);
            }
        } else {
            /* AGC boost (peak-limited in autovol_process, the clamp only guards rounding) */
            for (int i = 0; i < n; i++) {
                float x = (float)w[i] * pre;
                w[i] = (int16_t)(x > 32767.0f ? 32767 : (x < -32768.0f ? -32768 : lrintf(x)));
            }
        }
    }

    /* POST: soft start x sleep fade x balance, ramped across the block (no zipper) */
    float f1 = 1.0f;
    if (s_fade_len && !own_clip) {
        s_fade_pos += (uint32_t)samples;
        f1 = fade_curve(s_fade_pos);
        if (s_fade_pos >= s_fade_len) {
            s_fade_len = 0;
        }
    }
    f1 *= s_master_fade;
    int bal = s_bal;
    float l1 = f1 * (bal > 0 ? 1.0f - (float)bal / 10.0f : 1.0f);
    float r1 = f1 * (bal < 0 ? 1.0f + (float)bal / 10.0f : 1.0f);
    if (l1 != 1.0f || r1 != 1.0f || s_post_l != 1.0f || s_post_r != 1.0f) {
        post_gain(work, samples, s_post_l, l1, s_post_r, r1);
    }
    s_post_l = l1;
    s_post_r = r1;

    const int16_t *out = work;
    int out_ch = 2;
    size_t bytes = (size_t)samples * (size_t)out_ch * sizeof(int16_t);
    if (!s_tx || s_i2s_released) {
        return;
    }
    /* Must write ALL pcm. A 500 ms timeout used to drop the rest of the frame
     * (doorbell / weather / probe stole the CPU) and play_task then drained the
     * compressed queue as if that audio had played. */
    const uint8_t *p = (const uint8_t *)out;
    size_t done = 0;
    int spins = 0;
    /* s_abort only stops the stream/SD decoder. A USB session sets s_abort = 1 to park
     * play_task and keeps it set, so here it must not stop the USB writer — that made
     * every USB file "play" silently (the loop never wrote a byte). */
#if defined(NEC_BOARD_S3DEVKIT)  /* RDA5807FP I2S code; used when KIT_FM_I2S_OUT */
    const int keep_on = s_usb_out || s_out_from_fm;
#else
    const int keep_on = s_usb_out;
#endif
    while (done < bytes && s_tx && !s_i2s_released && !(s_abort && !keep_on)) {
        size_t wr = 0;
        esp_err_t e = i2s_channel_write(s_tx, p + done, bytes - done, &wr, pdMS_TO_TICKS(1000));
        if (wr) {
            done += wr;
            spins = 0;
            continue;
        }
        if (e != ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(5));
            if (++spins > 40) {
                s_stat_i2s_drop++;
                break;
            }
            continue;
        }
        break;
    }
}

/* from_usb: who is writing. The old global s_out_from_usb flag was set by the USB task
 * while play_task could pass the same check at that moment. The owner check now runs
 * BEFORE any processing, and everything happens under the output lock. */
static void pcm_write_src(int16_t *pcm, int samples, uint8_t ch, bool from_usb)
{
    if (!from_usb && s_usb_out) {
        return;  // USB owns the output
    }
    if (s_net_busy && !from_usb) {
        return;
    }
    if (s_abort && !s_usb_out) {
        return;
    }
    while (!from_usb && s_main_paused && !s_abort && !s_usb_out) {
        vTaskDelay(pdMS_TO_TICKS(20));  /* paused: hold this frame (I2S plays silence) */
    }
    if (s_abort && !s_usb_out) {
        return;
    }
    out_lock();
    pcm_write_locked(pcm, samples, ch);
    out_unlock();
}

static void pcm_write(int16_t *pcm, int samples, uint8_t ch)
{
    pcm_write_src(pcm, samples, ch, false);
}

/* Any decoder output -> interleaved int16, max 2 channels. Returns frames (0 = nothing).
 * 8-bit needs a bigger buffer, so it goes to *scratch; everything else is converted in place. */
int player_pcm_to16(uint8_t *buf, uint32_t decoded, uint8_t ch, uint8_t bps, int16_t **out, uint8_t *out_ch,
                    int16_t **scratch, uint32_t *scratch_cap)
{
    *out = NULL;
    *out_ch = 0;
    if (!buf || decoded == 0) {
        return 0;
    }
    if (!ch) {
        ch = 2;
    }
    if (!bps) {
        bps = 16;
    }
    int bpf = bps / 8;
    if (bpf < 1 || bpf > 4 || (bps % 8) != 0) {
        ESP_LOGW(TAG, "pcm bits=%u unsupported", (unsigned)bps);
        return 0;
    }
    int frames = (int)(decoded / ((uint32_t)bpf * ch));
    if (frames <= 0) {
        return 0;
    }
    int n = frames * ch;
    int16_t *dst = (int16_t *)buf;
    if (bpf == 1) {
        uint32_t need = (uint32_t)n * sizeof(int16_t);
        if (need > *scratch_cap) {
            int16_t *nb = heap_caps_realloc(*scratch, need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!nb) {
                return 0;
            }
            *scratch = nb;
            *scratch_cap = need;
        }
        dst = *scratch;
        for (int i = 0; i < n; i++) {
            dst[i] = (int16_t)(((int)buf[i] - 128) << 8); /* WAV 8-bit is unsigned */
        }
    } else if (bpf == 3) {
        for (int i = 0; i < n; i++) {
            int32_t v = (int32_t)((uint32_t)buf[3 * i] | ((uint32_t)buf[3 * i + 1] << 8) |
                                  ((uint32_t)buf[3 * i + 2] << 16));
            if (v & 0x800000) {
                v |= ~0xffffff;
            }
            dst[i] = (int16_t)(v >> 8);
        }
    } else if (bpf == 4) {
        const int32_t *src = (const int32_t *)buf;
        for (int i = 0; i < n; i++) {
            dst[i] = (int16_t)(src[i] >> 16);
        }
    }
    if (ch > 2) {
        /* 5.1 FLAC/WAV/AAC: keep front L/R (in place, write index <= read index) */
        for (int f = 0; f < frames; f++) {
            int16_t l = dst[f * ch];
            int16_t r = dst[f * ch + 1];
            dst[2 * f] = l;
            dst[2 * f + 1] = r;
        }
        ch = 2;
    }
    *out = dst;
    *out_ch = ch;
    return frames;
}

static int16_t *s_pcm8_scratch;
static uint32_t s_pcm8_cap;

static void pcm_out(uint8_t *buf, uint32_t decoded, uint8_t ch, uint8_t bps)
{
    int16_t *pcm16 = NULL;
    uint8_t och = 0;
    int frames = player_pcm_to16(buf, decoded, ch, bps, &pcm16, &och, &s_pcm8_scratch, &s_pcm8_cap);
    if (frames > 0) {
        pcm_write(pcm16, frames, och);
    }
}

static void dec_hold_save(const uint8_t *p, size_t n, int kind)
{
    if (!n) {
        return;
    }
    if (n > sizeof(s_dec_hold)) {
        p += n - sizeof(s_dec_hold);
        n = sizeof(s_dec_hold);
    }
    memmove(s_dec_hold, p, n);
    s_dec_hold_n = n;
    s_dec_hold_kind = kind;
    s_dec_hold_gen = s_gen;
}

/* Feed bytes to the simple decoder. It accepts input of ANY size and finds the frames
 * itself (internal parser + cache), so the data must go in exactly as it came, in order,
 * with nothing cut or skipped by us. The old code split FLAC on 0xFFF8 "sync" bytes (they
 * also occur inside frames), held back AAC tails and marked unconsumed bytes as consumed —
 * that broke frames at the 64 KB chunk boundaries (clicks, skips, FLAC errors). */
static void decode_feed(esp_audio_simple_dec_handle_t dec, uint8_t *data, size_t len, uint8_t **pcm,
                        uint32_t *pcm_cap, int kind, int eos)
{
    static uint8_t dummy;
    uint8_t *tmp = NULL;
    uint8_t *use = (data && len) ? data : NULL;
    size_t use_len = use ? len : 0;
    if (s_dec_hold_n && s_dec_hold_kind == kind && s_dec_hold_gen == s_gen) {
        tmp = heap_caps_malloc(s_dec_hold_n + use_len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (tmp) {
            memcpy(tmp, s_dec_hold, s_dec_hold_n);
            if (use_len) {
                memcpy(tmp + s_dec_hold_n, use, use_len);
            }
            use = tmp;
            use_len += s_dec_hold_n;
        }
    }
    s_dec_hold_n = 0;
    esp_audio_simple_dec_raw_t raw = {
        .buffer = use ? use : &dummy,
        .len = (uint32_t)use_len,
        .eos = eos ? true : false,
        .consumed = 0,
    };
    int errs = 0;
    int idle = 0;
    for (;;) {
        if (s_abort) {
            break;
        }
        if (raw.len == 0 && !raw.eos) {
            break;
        }
        esp_audio_simple_dec_out_t out = {
            .buffer = *pcm,
            .len = *pcm_cap,
        };
        raw.consumed = 0;
        esp_audio_err_t er = esp_audio_simple_dec_process(dec, &raw, &out);
        if (er == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
            uint32_t need = out.needed_size > *pcm_cap ? out.needed_size : (*pcm_cap * 2);
            uint8_t *nbuf = heap_caps_realloc(*pcm, need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!nbuf) {
                ESP_LOGE(TAG, "pcm buf %u: no mem", (unsigned)need);
                break;
            }
            *pcm = nbuf;
            *pcm_cap = need;
            continue;
        }
        if (raw.consumed > raw.len) {
            raw.consumed = raw.len;
        }
        s_est_bytes += raw.consumed;
        bool trk = !s_chime && s_dec_gen == s_trk_gen && s_trk_gen == s_gen;
        if (trk) {
            s_trk_done += raw.consumed;
        }
        if (out.decoded_size > 0 && !s_abort) {
            esp_audio_simple_dec_info_t info = {0};
            if (esp_audio_simple_dec_get_info(dec, &info) == ESP_AUDIO_ERR_OK) {
                if (trk && info.sample_rate && info.channel && info.bits_per_sample >= 8) {
                    uint32_t fr = out.decoded_size / ((uint32_t)info.channel * (info.bits_per_sample / 8));
                    s_trk_us += (uint64_t)fr * 1000000ull / info.sample_rate;
                }
                /* FLAC is always measured: a decoder may report the PCM rate for it */
                if (kind != KIND_FLAC && info.bitrate >= 8000 && info.bitrate <= BR_MAX_BPS) {
                    s_br_bps = (int)info.bitrate;
                } else if (info.sample_rate && info.channel && info.bits_per_sample >= 8) {
                    /* MP3/FLAC/OGG often report no bitrate: measure it (compressed bytes
                     * per second of decoded audio). Buffer % and the prebuffer depend on it. */
                    s_est_frames += out.decoded_size / ((uint32_t)info.channel * (info.bits_per_sample / 8));
                    if (s_est_frames >= (uint64_t)info.sample_rate * 4) {
                        uint64_t br = s_est_bytes * 8ull * info.sample_rate / s_est_frames;
                        if (br >= 8000 && br <= BR_MAX_BPS) {
                            s_br_bps = (int)br;
                        }
                        s_est_bytes = 0;
                        s_est_frames = 0;
                    }
                }
                if (info.sample_rate && info.sample_rate != s_i2s_rate) {
                    i2s_open(info.sample_rate, 2);
                }
                pcm_out(out.buffer, out.decoded_size, info.channel, info.bits_per_sample);
            }
        }
        if (er == ESP_AUDIO_ERR_DATA_LACK || er == ESP_AUDIO_ERR_CONTINUE) {
            /* "need more input" is not a broken frame: never skip bytes for it */
            er = ESP_AUDIO_ERR_OK;
        }
        if (er != ESP_AUDIO_ERR_OK) {
            /* Broken frame: the decoder skips it itself (consumed > 0); if it did not move,
             * step one byte so the parser can find the next sync word. */
            if (kind == KIND_FLAC || kind == KIND_OGG) {
                s_stat_flac_fail++;
            }
            if (++errs > 4096 || raw.len == 0) {
                break;
            }
            uint32_t step = raw.consumed ? raw.consumed : 1;
            raw.buffer += step;
            raw.len -= step;
            continue;
        }
        errs = 0;
        if (raw.consumed) {
            raw.buffer += raw.consumed;
            raw.len -= raw.consumed;
            idle = 0;
            continue;
        }
        if (out.decoded_size) {
            /* frame from the decoder cache, input not touched yet: call again */
            idle = 0;
            continue;
        }
        /* nothing taken, nothing produced */
        if (raw.len == 0) {
            break; /* eos flush done */
        }
        if (++idle > 2) {
            if (kind == KIND_FLAC) {
                s_stat_flac_lack++;
            }
            break;
        }
    }
    if (!eos && raw.len > 0 && !s_abort) {
        dec_hold_save(raw.buffer, raw.len, kind);
    }
    if (tmp) {
        heap_caps_free(tmp);
    }
}

static void decode_segment(esp_audio_simple_dec_handle_t dec, uint8_t *data, size_t len, uint8_t **pcm,
                           uint32_t *pcm_cap, int kind, int fresh, int eos)
{
    size_t off = 0;
    if (fresh) {
        dec_hold_clear();
    }
    if (data && len) {
        if (len >= 3 && data[0] == 'I' && data[1] == 'D' && data[2] == '3' &&
            (fresh || kind == KIND_MP3 || kind == KIND_AAC)) {
            id3_scan(data, len);
            off = skip_id3(data, len);
        }
        if (fresh && kind == KIND_AAC) {
            /* stream joined mid-frame: start on a real ADTS header */
            size_t a = find_adts(data, len, off);
            if (a < len) {
                off = a;
            }
        }
        if (off > len) {
            off = len;
        }
        if (kind == KIND_FLAC && (s_ogg_rest_n || (len > off + 3 && !memcmp(data + off, "OggS", 4)))) {
            const uint8_t *src = data + off;
            size_t sn = len - off;
            for (int guard = 0; guard < 8; guard++) {
                uint8_t *native = NULL;
                size_t nn = 0;
                int restart = 0;
                if (ogg_flac_take(src, sn, &native, &nn, fresh && guard == 0, &restart) && native) {
                    decode_feed(dec, native, nn, pcm, pcm_cap, kind, 0);
                } else if (!restart) {
                    s_stat_ogg_empty++;
                }
                if (native) {
                    heap_caps_free(native);
                }
                if (!restart || s_abort) {
                    break;
                }
                /* new chained track: finish the old one, restart on the new headers */
                decode_feed(dec, NULL, 0, pcm, pcm_cap, kind, 1);
                esp_audio_simple_dec_reset(dec);
                s_dec_hold_n = 0;
                s_ogg_want_flac = 1;
                src = NULL;
                sn = 0;
            }
            if (eos) {
                decode_feed(dec, NULL, 0, pcm, pcm_cap, kind, 1);
                dec_hold_clear();
            }
            return;
        }
        if (kind == KIND_OGG) {
            /* chained Ogg Vorbis/Opus (Icecast): every track is a new logical stream with
             * new headers — finish the old one and restart the decoder on the BOS page. */
            size_t from = off;
            size_t b = (!fresh && ogg_is_bos(data + off, len - off)) ? off : ogg_find_bos(data, len, off + 1);
            while (b < len && !s_abort) {
                if (b > from) {
                    decode_feed(dec, data + from, b - from, pcm, pcm_cap, kind, 0);
                }
                decode_feed(dec, NULL, 0, pcm, pcm_cap, kind, 1);
                esp_audio_simple_dec_reset(dec);
                s_dec_hold_n = 0;
                from = b;
                /* skip the other BOS pages of the same (multiplexed) start */
                size_t nx = b + 27;
                while (nx < len) {
                    nx = ogg_find_bos(data, len, nx);
                    if (nx >= len || nx > b + 8192) {
                        break;
                    }
                    nx += 27;
                }
                b = (nx < len) ? nx : len;
            }
            off = from;
        }
        if (fresh && kind == KIND_FLAC) {
            player_flac_fix_header(data + off, len - off);
            flac_read_tags(data + off, len - off);
        }
    }
    decode_feed(dec, data ? data + off : NULL, (data && len > off) ? len - off : 0, pcm, pcm_cap, kind, 0);
    if (eos) {
        decode_feed(dec, NULL, 0, pcm, pcm_cap, kind, 1);
        dec_hold_clear();
    }
}

/* Register every decoder + container parser once (MP3, AAC, FLAC, WAV, M4A/ALAC, TS,
 * OGG Vorbis/Opus). The old code registered only some and only on demand; the USB task
 * registered MP3 alone, so FLAC/AAC/WAV/M4A from USB failed to open. */
void player_codecs_register(void)
{
    static volatile int done;
    static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    static SemaphoreHandle_t mu;
    if (done) {
        return;
    }
    if (!mu) {
        SemaphoreHandle_t m = xSemaphoreCreateMutex();
        portENTER_CRITICAL(&mux);
        if (!mu) {
            mu = m;
            m = NULL;
        }
        portEXIT_CRITICAL(&mux);
        if (m) {
            vSemaphoreDelete(m);
        }
    }
    if (mu) {
        xSemaphoreTake(mu, portMAX_DELAY);
    }
    if (!done) {
        if (esp_audio_dec_register_default() != ESP_AUDIO_ERR_OK) {
            ESP_LOGE(TAG, "audio decoders register fail");
        }
        if (esp_audio_simple_dec_register_default() != ESP_AUDIO_ERR_OK) {
            ESP_LOGE(TAG, "simple decoders register fail");
        }
        ESP_LOGI(TAG, "codecs registered, heap int=%u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        done = 1;
    }
    if (mu) {
        xSemaphoreGive(mu);
    }
}

static esp_audio_simple_dec_handle_t open_dec(int kind)
{
    player_codecs_register();
    esp_audio_simple_dec_cfg_t cfg = {0};
    static esp_aac_dec_cfg_t aac_cfg;
    switch (kind) {
    case KIND_MP3:
        cfg.dec_type = ESP_AUDIO_SIMPLE_DEC_TYPE_MP3;
        break;
    case KIND_FLAC:
        cfg.dec_type = ESP_AUDIO_SIMPLE_DEC_TYPE_FLAC;
        break;
    case KIND_OGG:
        cfg.dec_type = ESP_AUDIO_SIMPLE_DEC_TYPE_OGG;
        break;
    case KIND_WAV:
        cfg.dec_type = ESP_AUDIO_SIMPLE_DEC_TYPE_WAV;
        break;
    case KIND_M4A:
        cfg.dec_type = ESP_AUDIO_SIMPLE_DEC_TYPE_M4A;
        break;
    default:
        aac_cfg = (esp_aac_dec_cfg_t)ESP_AAC_DEC_CONFIG_DEFAULT();
        aac_cfg.aac_plus_enable = true; /* HE-AAC / AAC+ radio streams */
        aac_cfg.no_adts_header = false;
        cfg.dec_type = ESP_AUDIO_SIMPLE_DEC_TYPE_AAC;
        cfg.dec_cfg = &aac_cfg;
        cfg.cfg_size = sizeof(aac_cfg);
        break;
    }
    esp_audio_simple_dec_handle_t dec = NULL;
    esp_audio_err_t er = esp_audio_simple_dec_open(&cfg, &dec);
    if (er != ESP_AUDIO_ERR_OK) {
        ESP_LOGE(TAG, "dec open kind=%d fail %d", kind, (int)er);
        return NULL;
    }
    return dec;
}

static void buf_add(int delta);
static int buf_full_bytes(void);
static volatile int s_stat_rebuf;

/* Wait until 'want' compressed bytes are queued (or the queue is nearly full / time out). */
static uint32_t play_prebuffer(uint32_t gen, int want, uint32_t max_ms)
{
    TickType_t t0 = xTaskGetTickCount();
    while (!s_abort && gen == s_gen && __atomic_load_n(&s_buf_bytes, __ATOMIC_RELAXED) < want &&
           uxQueueMessagesWaiting(s_play_q) < 20 && (xTaskGetTickCount() - t0) < pdMS_TO_TICKS(max_ms)) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return (uint32_t)((xTaskGetTickCount() - t0) * portTICK_PERIOD_MS);
}

static void play_rebuffer(uint32_t gen)
{
    s_stat_rebuf++;
    /* Servers that send exactly in real time (no burst) can never refill a small cushion:
     * every underrun of this station asks for 2 s more, 4 s .. 12 s. */
    if (s_rebuf_level < 4) {
        s_rebuf_level++;
    }
    int secs = 2 + 2 * s_rebuf_level;
    int br = s_br_bps >= 8000 ? s_br_bps : 128000;
    int want = (br / 8) * secs;
    if (want > 1024 * 1024) {
        want = 1024 * 1024;
    }
    s_net_state = "rebuffering";
    uint32_t ms = play_prebuffer(gen, want, 4000 + 1000u * (uint32_t)secs);
    if (s_net_state[0] == 'r' && s_net_state[2] == 'b') {
        s_net_state = "streaming";
    }
    ESP_LOGW(TAG, "underrun #%d: rebuffered %d KB in %u ms (stream needs %d kbit/s, server gives %d)",
             s_stat_rebuf, __atomic_load_n(&s_buf_bytes, __ATOMIC_RELAXED) / 1024, (unsigned)ms, s_br_bps / 1000,
             s_in_kbps);
}

static void play_task(void *arg)
{
    (void)arg;
    player_codecs_register();
    int kind = -1;
    esp_audio_simple_dec_handle_t dec = NULL;
    i2s_open(44100, 2);
    s_play_ready = 1;

    uint32_t pcm_cap = 8192;
    uint8_t *pcm = heap_caps_malloc(pcm_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

    hls_buf_t *seg;
    for (;;) {
        TickType_t w0 = xTaskGetTickCount();
        if (xQueueReceive(s_play_q, &seg, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        /* waited longer than the I2S DMA holds (~0.2 s) = audible gap already */
        bool starved = (xTaskGetTickCount() - w0) > pdMS_TO_TICKS(150);
        int queued = seg ? (int)seg->len : 0;
        if (!seg || (!seg->eos && (!seg->buf || seg->len < 4))) {
            if (seg) {
                if (seg->buf) {
                    heap_caps_free(seg->buf);
                }
                free(seg);
            }
            buf_add(-queued);
            continue;
        }
        if (seg->gen != s_gen) {
            dec_hold_clear();
            if (seg->buf) {
                heap_caps_free(seg->buf);
            }
            free(seg);
            buf_add(-queued);
            continue;
        }
        if (!dec || seg->kind != kind) {
            dec_hold_clear();
            if (dec) {
                esp_audio_simple_dec_close(dec);
                dec = NULL;
            }
            kind = seg->kind;
            dec = open_dec(kind);
            if (!dec) {
                if (seg->buf) {
                    heap_caps_free(seg->buf);
                }
                free(seg);
                buf_add(-queued);
                continue;
            }
        } else if (seg->fresh && !seg->eos) {
            esp_audio_simple_dec_reset(dec);
        }
        ESP_LOGD(TAG, "play %u bytes kind=%d eos=%d", (unsigned)seg->len, seg->kind, seg->eos);
        while (s_net_busy && seg->gen == s_gen && !s_abort) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        /* Start of a network stream: collect ~3 s of audio before the first note (the
         * Icecast burst usually gives it at once). Without it the player started on the
         * first chunk and kept a 1-2 chunk cushion forever — every Wi-Fi hiccup = gap. */
        if (seg->fresh && !seg->eos && s_src != SRC_SD && !s_chime) {
            int want = buf_full_bytes() * 3 / 5;
            if (seg->kind == KIND_FLAC && want < FLAC_START_BYTES) {
                want = FLAC_START_BYTES;
            }
            play_prebuffer(seg->gen, want, 6000);
        }
        /* Network underrun (slow server): playing each small piece the moment it comes
         * gives choppy sound with many short gaps. Refill about half the buffer first —
         * one longer pause instead of dozens of dropouts. */
        if (starved && !seg->fresh && !seg->eos && seg->gen == s_gen && s_src != SRC_SD && !s_chime) {
            play_rebuffer(seg->gen);
        }
        /* An EOS-only segment must still flush the decoder: FLAC/OGG/M4A keep the last
         * frame(s) in the parser until eos, so the end of every file was cut off. */
        s_dec_gen = seg->gen;
        if (seg->air_ms) {
            portENTER_CRITICAL(&s_url_mux);
            s_air_ms = seg->air_ms;
            s_air_tick = xTaskGetTickCount();
            s_air_gen = seg->gen;
            portEXIT_CRITICAL(&s_url_mux);
        }
        decode_segment(dec, (seg->buf && seg->len) ? seg->buf : NULL, seg->buf ? seg->len : 0, &pcm, &pcm_cap,
                       seg->kind, seg->fresh, seg->eos);
        if (seg->eos && seg->gen == s_gen && !s_abort) {
            if (s_chime) {
                s_chime_done = 1;
            } else {
                s_file_played = 1;
            }
        }
        if (seg->buf) {
            heap_caps_free(seg->buf);
        }
        free(seg);
        buf_add(-queued);
    }
}

/* 100% ≈ 5 s of compressed audio, same idea as Universal. */
static int buf_full_bytes(void)
{
    int br = s_br_bps;
    if (br < 8000) {
        br = (s_codec[0] == 'F') ? 512000 : 128000;
    }
    if (br > BR_MAX_BPS) {
        br = BR_MAX_BPS;
    }
    int healthy = (br / 8) * 5;
    if (healthy < 32 * 1024) {
        healthy = 32 * 1024;
    }
    /* The cap was 512 KB: only 2.3 s of a 1.8 Mbit/s FLAC, shown as 100%. 20 chunks is where
     * play_prebuffer() stops waiting too. */
    if (healthy > 20 * CHUNK_CAP) {
        healthy = 20 * CHUNK_CAP;
    }
    return healthy;
}

static void buf_add(int delta)
{
    int v = __atomic_add_fetch(&s_buf_bytes, delta, __ATOMIC_RELAXED);
    if (v < 0) {
        __atomic_store_n(&s_buf_bytes, 0, __ATOMIC_RELAXED);
        v = 0;
    }
    v += (int)s_ogg_rest_n;
    int full = buf_full_bytes();
    int pct = (v * 100) / full;
    if (pct > 100) {
        pct = 100;
    }
    s_buf_pct = pct;
}

static void buf_reset(void)
{
    __atomic_store_n(&s_buf_bytes, 0, __ATOMIC_RELAXED);
    s_buf_pct = 0;
    s_br_bps = 0;
}

/* New track of generation gen; total = its audio bytes (0 = unknown / live stream). */
static void trk_begin(uint32_t gen, int64_t total)
{
    s_trk_gen = UINT32_MAX;  /* the decoder stops counting while the fields change */
    s_trk_total = total > 0 ? total : 0;
    s_trk_done = 0;
    s_trk_us = 0;
    s_trk_gen = gen;
}

static void drain_q(void)
{
    hls_buf_t *p;
    buf_reset();
    while (xQueueReceive(s_play_q, &p, 0) == pdTRUE) {
        if (p) {
            if (p->buf) {
                heap_caps_free(p->buf);
            }
            free(p);
        }
    }
}

static bool q_push(hls_buf_t *seg, uint32_t gen)
{
    if (!seg) {
        return false;
    }
    seg->gen = gen;
    while (!s_abort && gen == s_gen) {
        if (xQueueSend(s_play_q, &seg, pdMS_TO_TICKS(200)) == pdTRUE) {
            buf_add((int)seg->len);
            return true;
        }
    }
    heap_caps_free(seg->buf);
    free(seg);
    return false;
}

static void q_push_eos(uint32_t gen, int kind)
{
    hls_buf_t *seg = calloc(1, sizeof(*seg));
    if (!seg) {
        return;
    }
    seg->kind = kind >= 0 ? kind : KIND_MP3;
    seg->eos = 1;
    (void)q_push(seg, gen);
}

static int url_kind(const char *u)
{
    char tmp[512];
    strlcpy(tmp, u, sizeof(tmp));
    for (char *p = tmp; *p; p++) {
        *p = (char)tolower((unsigned char)*p);
    }
    if (strstr(tmp, ".m3u8") || strstr(tmp, ".m3u")) {
        return -1;
    }
    if (strstr(tmp, ".flac")) {
        return KIND_FLAC;
    }
    if (strstr(tmp, ".ogg") || strstr(tmp, ".oga") || strstr(tmp, ".opus")) {
        return KIND_OGG;
    }
    if (strstr(tmp, ".wav")) {
        return KIND_WAV;
    }
    if (strstr(tmp, ".m4a") || strstr(tmp, ".mp4")) {
        return KIND_M4A;
    }
    if (strstr(tmp, ".mp3")) {
        return KIND_MP3;
    }
    if (strstr(tmp, ".aac")) {
        return KIND_AAC;
    }
    return -3;
}

static int sniff_kind(const uint8_t *p, size_t n)
{
    size_t off = skip_id3(p, n);
    if (off + 4 > n) {
        return -3;
    }
    const uint8_t *b = p + off;
    size_t left = n - off;
    if (left >= 4 && !memcmp(b, "OggS", 4)) {
        size_t scan = left < 256 ? left : 256;
        for (size_t i = 0; i + 5 < scan; i++) {
            if (b[i] == 0x7f && !memcmp(b + i + 1, "FLAC", 4)) {
                return KIND_FLAC;
            }
        }
        return KIND_OGG;
    }
    if (left >= 4 && !memcmp(b, "fLaC", 4)) {
        return KIND_FLAC;
    }
    if (left >= 12 && !memcmp(b, "RIFF", 4) && !memcmp(b + 8, "WAVE", 4)) {
        return KIND_WAV;
    }
    if (left >= 8 && !memcmp(b + 4, "ftyp", 4)) {
        return KIND_M4A;
    }
    if (left < 2) {
        return -3;
    }
    /* A stream may start mid-frame, and one 0xFFF sync is often a false hit (the old
     * check took any 0xFF 0xEx as MP3). Need two frames in a row. */
    size_t scan = left < 16384 ? left : 16384;
    for (size_t i = 0; i + 4 <= scan; i++) {
        if (b[i] != 0xff) {
            continue;
        }
        int fl = adts_hdr(b + i, left - i);
        if (fl && ((size_t)(i + fl) + 7 > left || adts_hdr(b + i + fl, left - i - fl))) {
            return KIND_AAC;
        }
        fl = mp3_frame_len(b + i, left - i);
        if (fl && ((size_t)(i + fl) + 4 > left || mp3_frame_len(b + i + fl, left - i - fl))) {
            return KIND_MP3;
        }
    }
    return -3;
}

/* Content-Type of an HTTP stream -> kind (-3 unknown). */
static int mime_kind(const char *ct)
{
    if (!ct || !ct[0]) {
        return -3;
    }
    char t[64];
    strlcpy(t, ct, sizeof(t));
    for (char *q = t; *q; q++) {
        *q = (char)tolower((unsigned char)*q);
    }
    if (strstr(t, "mpegurl") || strstr(t, "x-scpls")) {
        return -3;
    }
    if (strstr(t, "aac") || strstr(t, "adts")) {
        return KIND_AAC;
    }
    if (strstr(t, "mpeg") || strstr(t, "mp3")) {
        return KIND_MP3;
    }
    if (strstr(t, "flac")) {
        return KIND_FLAC;
    }
    if (strstr(t, "ogg") || strstr(t, "opus") || strstr(t, "vorbis")) {
        return KIND_OGG;
    }
    if (strstr(t, "wav")) {
        return KIND_WAV;
    }
    if (strstr(t, "mp4") || strstr(t, "m4a")) {
        return KIND_M4A;
    }
    return -3;
}

static const char *kind_label(int kind)
{
    switch (kind) {
    case KIND_MP3:
        return "MP3";
    case KIND_FLAC:
        return "FLAC";
    case KIND_OGG:
        return "OGG";
    case KIND_WAV:
        return "WAV";
    case KIND_M4A:
        return "M4A";
    default:
        return "AAC";
    }
}

static void icy_run(const char *url, uint32_t gen, int kind);
static bool file_wait_played(uint32_t gen);

/* WiFi can stay on the router with no WAN. Pause internet radio, keep FM/SD/USB/BT/DLNA free. */
static int stream_wait_net(uint32_t gen)
{
    if (s_src != SRC_STREAM) {
        return 0;
    }
    /* No drain_q() here: what is already buffered keeps playing while we wait. The old
     * code threw the whole buffer away on any failed reconnect ("buffer drops to 0"). */
    s_net_state = "waiting for internet";
    ESP_LOGW(TAG, "no internet, radio paused");
    player_net_announce(0, 1);
    int ticks = 0;
    while (!s_abort && gen == s_gen && s_src == SRC_STREAM) {
        if (wifi_sta_ready() && wifi_internet_probe()) {
            ESP_LOGI(TAG, "internet is back");
            player_net_announce(1, 1);
            return 1;
        }
        ticks++;
        if (ticks >= 3) {
            ticks = 0;
            if (wifi_sta_ready()) {
                return 1;  /* Wi-Fi is up: just try the server again */
            }
        }
        for (int i = 0; i < 30 && !s_abort && gen == s_gen && s_src == SRC_STREAM; i++) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
    return 0;
}

static void hls_run(const char *master, uint32_t gen)
{
    char media[512] = {0};
    int as_hls = 1;
    // retry with back-off (WiFi down / server error) instead of giving up silently
    for (int tries = 0; !resolve_media_playlist(master, media, sizeof(media), &as_hls); tries++) {
        ESP_LOGE(TAG, "resolve playlist failed, retry");
        if (s_src == SRC_STREAM) {
            if (wifi_sta_ready() && wifi_internet_probe()) {
                vTaskDelay(pdMS_TO_TICKS(3000));
            } else if (!stream_wait_net(gen)) {
                return;
            }
        } else {
            uint32_t wait_ms = 1000u << (tries < 4 ? tries : 4);
            for (uint32_t w = 0; w < wait_ms && !s_abort && gen == s_gen; w += 100) {
                vTaskDelay(pdMS_TO_TICKS(100));
            }
        }
        if (s_abort || gen != s_gen) {
            return;
        }
        media[0] = 0;
        as_hls = 1;
    }
    if (!as_hls) {
        ESP_LOGI(TAG, "playlist -> icy %s", media);
        icy_run(media, gen, -3);
        return;
    }
    ESP_LOGI(TAG, "media %s", media);

    hls_buf_t pl = {
        .buf = heap_caps_malloc(PLAYLIST_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
        .cap = PLAYLIST_CAP - 1,
        .len = 0,
    };
    if (!pl.buf) {
        return;
    }
    char last[384] = {0};
    int last_seq = -1;
    bool started = false;
    bool first_seg = true;
    int hls_kind = -1;

    while (!s_abort && gen == s_gen) {
        if (!wifi_sta_ready()) {
            if (s_src == SRC_STREAM) {
                if (!stream_wait_net(gen)) {
                    break;
                }
            } else {
                vTaskDelay(pdMS_TO_TICKS(500));
            }
            continue;
        }
        int code = http_get(media, &pl);
        if (code == -2 || s_abort || gen != s_gen) {
            break;
        }
        if (code >= 200 && code < 400) {
            player_net_mark_online();
        }
        if (code < 0) {
            if (s_src == SRC_STREAM) {
                if (wifi_sta_ready() && wifi_internet_probe()) {
                    vTaskDelay(pdMS_TO_TICKS(1500));
                } else if (!stream_wait_net(gen)) {
                    break;
                }
            } else {
                vTaskDelay(pdMS_TO_TICKS(1500));
            }
            continue;
        }
        pl.buf[pl.len] = 0;
        char *body = (char *)pl.buf;
        if (strstr(body, "#EXT-X-KEY")) {
            ESP_LOGE(TAG, "encrypted HLS is not supported");
            break;
        }
        if (!strstr(body, "#EXTM3U")) {
            ESP_LOGW(TAG, "session: %s", body);
            s_cookie[0] = 0;
            int again = 1;
            if (!resolve_media_playlist(master, media, sizeof(media), &again)) {
                vTaskDelay(pdMS_TO_TICKS(2000));
            } else if (!again) {
                heap_caps_free(pl.buf);
                icy_run(media, gen, -3);
                return;
            }
            continue;
        }

        char segs[MAX_SEGS][384];
        char titles[MAX_SEGS][96];
        int64_t air[MAX_SEGS];
        int n = collect_segments(body, segs, titles, air, MAX_SEGS);
        if (n <= 0) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        int seq0 = parse_media_seq(body);
        int start = 0;
        if (seq0 >= 0 && last_seq >= 0) {
            start = last_seq + 1 - seq0;
            if (start > n + 3 || start < -8) {
                ESP_LOGW(TAG, "hls seq reset last=%d seq0=%d n=%d", last_seq, seq0, n);
                last_seq = -1;
                start = n > 1 ? n - 2 : 0;
            } else if (start < 0) {
                start = 0;
            }
        } else if (!started) {
            start = first_segment(body, n);
        } else if (last[0]) {
            start = n;
            for (int i = 0; i < n; i++) {
                if (seg_same(segs[i], last)) {
                    start = i + 1;
                    break;
                }
            }
        } else {
            start = n > 1 ? n - 2 : 0;
        }
        started = true;
        if (start >= n) {
            vTaskDelay(pdMS_TO_TICKS(800));
            continue;
        }

        for (int i = start; i < n && !s_abort && gen == s_gen; i++) {
            char url[512];
            resolve_relative(media, segs[i], url, sizeof(url));
            hls_buf_t *seg = calloc(1, sizeof(*seg));
            if (!seg) {
                break;
            }
            seg->cap = SEG_CAP;
            seg->kind = KIND_AAC;
            seg->fresh = first_seg ? 1 : 0;
            seg->air_ms = air[i];
            seg->buf = heap_caps_malloc(SEG_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!seg->buf) {
                free(seg);
                break;
            }
            ESP_LOGD(TAG, "GET %s", url);
            int sc = http_get(url, seg);
            if (sc < 200 || sc >= 300 || seg->len < 32) {  // 403/404 HTML is not audio
                heap_caps_free(seg->buf);
                free(seg);
                continue;
            }
            /* TS -> elementary audio first (non-TS segments pass through), then decide
             * MP3 vs AAC on the real frames. Sticky across segments so one odd segment
             * does not reopen the decoder. */
            size_t es = ts_to_adts(seg->buf, seg->len);
            if (es < 32) {
                heap_caps_free(seg->buf);
                free(seg);
                continue;
            }
            seg->len = es;
            /* a minute of sound may be waiting in the queue: give the unused part back */
            uint8_t *fit = heap_caps_realloc(seg->buf, es + 16, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (fit) {
                seg->buf = fit;
                seg->cap = es + 16;
            }
            int sniffed = sniff_kind(seg->buf, seg->len);
            if (sniffed == KIND_MP3 || sniffed == KIND_AAC) {
                hls_kind = sniffed;
            }
            seg->kind = (hls_kind >= 0) ? hls_kind : KIND_AAC;
            strlcpy(s_codec, kind_label(seg->kind), sizeof(s_codec));
            first_seg = false;
            if (titles[i][0]) {
                meta_set_track(titles[i]);
            }
            strlcpy(last, segs[i], sizeof(last));
            if (seq0 >= 0) {
                last_seq = seq0 + i;
            }
            q_push(seg, gen);
        }
        vTaskDelay(pdMS_TO_TICKS(400));
    }
    heap_caps_free(pl.buf);
}

typedef struct {
    int metaint;
} icy_http_t;

static esp_err_t icy_http_event(esp_http_client_event_t *evt)
{
    icy_http_t *h = evt ? evt->user_data : NULL;
    if (!h || evt->event_id != HTTP_EVENT_ON_HEADER || !evt->header_key || !evt->header_value) {
        return ESP_OK;
    }
    if (strcasecmp(evt->header_key, "icy-metaint") == 0 || strcasecmp(evt->header_key, "icy-meta-int") == 0) {
        h->metaint = atoi(evt->header_value);
    }
    return ESP_OK;
}

static bool icy_copy_field(const char *meta, const char *key, char *out, size_t n)
{
    const char *p = strstr(meta, key);
    if (!p || n < 2) {
        return false;
    }
    p += strlen(key);
    char q = 0;
    if (*p == '\'' || *p == '"') {
        q = *p++;
    }
    while (*p == ' ') {
        p++;
    }
    size_t i = 0;
    /* The quote ends the text only before ';' or at the very end: "Devil's Plan" has one inside */
    while (p[i] && i + 1 < n && !(q ? p[i] == q && (p[i + 1] == ';' || !p[i + 1]) : p[i] == ';')) {
        out[i] = p[i];
        i++;
    }
    while (i && out[i - 1] == ' ') {
        i--;
    }
    out[i] = 0;
    return i > 0;
}

static void icy_apply_meta(const char *meta)
{
    if (!meta || !meta[0]) {
        return;
    }
    if (strstr(meta, "xml version") || strstr(meta, "<DB_")) {
        char title[96] = {0};
        char artist[96] = {0};
        if (!xml_tag(meta, "DB_DALET_TITLE_NAME", title, sizeof(title))) {
            xml_tag(meta, "DB_SONG_NAME", title, sizeof(title));
        }
        xml_tag(meta, "DB_LEAD_ARTIST_NAME", artist, sizeof(artist));
        if (title[0]) {
            meta_set_parts(artist, title);
        }
    } else {
        char title[96];
        if (icy_copy_field(meta, "StreamTitle=", title, sizeof(title)) ||
            icy_copy_field(meta, "Title=", title, sizeof(title))) {
            /* some servers put an invisible UTF-8 mark (BOM) before the artist */
            const char *from = strncmp(title, "\xEF\xBB\xBF", 3) == 0 ? title + 3 : title;
            s_icy_titles = from[0] != 0;
            meta_set_track(from);
        }
    }
    char art[256];
    /* Music Assistant sends "StreamURL=" (the track cover with ICY metadata "full") */
    if ((icy_copy_field(meta, "StreamUrl=", art, sizeof(art)) ||
         icy_copy_field(meta, "StreamURL=", art, sizeof(art))) && s_stream_url_cb) {
        s_stream_url_cb(art);
    }
}

void player_set_stream_url_cb(void (*cb)(const char *url))
{
    s_stream_url_cb = cb;
}

/* Audius: the address in use. Longer than s_url (signed links), only the fetch task uses it */
#define AU_FEW_BYTES (128 * 1024)
EXT_RAM_BSS_ATTR static char s_au_url[800];

/* the address in s_au_url did not work: put the next one there.
 * 1 = open it, 0 = the track has no more, -1 = the network itself is down, try again later */
static int au_next_url(const char *track)
{
    if (!wifi_sta_ready()) {
        return -1;
    }
    int r = au_stream_pick(track, true, s_au_url, sizeof(s_au_url));
    if (r == 0 && !wifi_internet_probe_ms(1500)) {
        (void)au_stream_pick(track, false, s_au_url, sizeof(s_au_url)); /* from the first one again */
        return -1;
    }
    return r;
}

static void icy_run(const char *url, uint32_t gen, int kind)
{
    const char *track = url;
    const bool au = s_src == SRC_AUDIUS && !s_chime &&
                    au_stream_pick(track, false, s_au_url, sizeof(s_au_url)) > 0;
    if (au) {
        url = s_au_url;
    }
    http_lock_take(portMAX_DELAY);
    int net_fail = 0;
    /* Yandex: a file with a known size. The server drops a connection that sits idle
     * while the play queue is full, so a cut is resumed with Range, not taken as EOF. */
    int64_t ya_got = 0;
    int64_t ya_len = 0;
    int ya_kind = -1;
    while (!s_abort && gen == s_gen) {
        /* one probe can miss under load: only a 2nd miss in a row means "no internet" */
        if (s_src == SRC_STREAM &&
            (!wifi_sta_ready() ||
             (net_fail >= 1 && !net_rx_recent(3000) && !wifi_internet_probe_ms(1000) &&
              !wifi_internet_probe_ms(1500)))) {
            http_lock_give();
            if (wifi_sta_ready() && wifi_internet_probe_ms(600)) {
                net_fail = 0;
                http_lock_take(portMAX_DELAY);
                vTaskDelay(pdMS_TO_TICKS(1000));
                continue;
            }
            int back = stream_wait_net(gen);
            http_lock_take(portMAX_DELAY);
            net_fail = 0;
            if (!back) {
                break;
            }
            continue;
        }
        if (!wifi_sta_ready()) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        ESP_LOGI(TAG, "stream %s kind=%d", url, kind);
        s_net_state = "connecting";
        icy_http_t icy = {0};
        esp_http_client_config_t cfg = {
            .url = url,
            .timeout_ms = au ? 5000 : 8000, /* Audius has other servers to try */
            .buffer_size = 16384,
            .buffer_size_tx = 2048, /* signed Yandex links are long */
            .user_agent = ICY_UA,
            .skip_cert_common_name_check = false,
            .crt_bundle_attach = esp_crt_bundle_attach,  /* also for http: a 301/302 to https needs it */
            .keep_alive_enable = false,
            .event_handler = icy_http_event,
            .user_data = &icy,
        };
        esp_http_client_handle_t c = esp_http_client_init(&cfg);
        if (!c) {
            net_fail++;
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        /* ICY titles for every format. Ogg/FLAC streams (e.g. Hard Dance Radio) carry no
         * tags inside the stream, only ICY. The metadata blocks are cut out byte-exact
         * below (metaint), so the Ogg/FLAC bitstream stays intact. */
        esp_http_client_set_header(c, "Icy-MetaData", "1");
        esp_http_client_set_header(c, "Accept", "*/*");
        esp_http_client_set_header(c, "Connection", "close");
        const bool ya_resume = (TRACK_SRC(s_src) && ya_got > 0 && ya_len > 0);
        if (ya_resume) {
            char rg[40];
            snprintf(rg, sizeof(rg), "bytes=%lld-", (long long)ya_got);
            esp_http_client_set_header(c, "Range", rg);
            ESP_LOGI(TAG, "resume at %lld of %lld", (long long)ya_got, (long long)ya_len);
        }
        int hops = 0;
        int hdr = 0;
        int code = 0;
        esp_err_t err;
        for (;;) {
            icy.metaint = 0;
            err = esp_http_client_open(c, 0);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "open %s errno=%d", esp_err_to_name(err), esp_http_client_get_errno(c));
                break;
            }
            hdr = esp_http_client_fetch_headers(c);
            code = esp_http_client_get_status_code(c);
            s_net_last_http = code;
            ESP_LOGI(TAG, "HTTP %d hdr=%d hop=%d", code, hdr, hops);
            if (code != 301 && code != 302 && code != 303 && code != 307 && code != 308) {
                break;
            }
            if (hops++ >= 8) {
                ESP_LOGW(TAG, "too many redirects");
                err = ESP_FAIL;
                break;
            }
            err = esp_http_client_set_redirection(c);
            esp_http_client_close(c);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "redirect %s", esp_err_to_name(err));
                break;
            }
        }
        if (err != ESP_OK || code < 200 || code >= 400) {
            if (err == ESP_OK) {
                ESP_LOGW(TAG, "HTTP %d errno=%d", code, esp_http_client_get_errno(c));
            }
            s_net_state = (err != ESP_OK) ? "connect failed" : "http error";
            esp_http_client_close(c);
            esp_http_client_cleanup(c);
            net_fail++;
            if (au) {
                if (s_abort || gen != s_gen) {
                    continue;
                }
                int r = au_next_url(track);
                if (r == 0) {
                    http_lock_give();
                    s_playing = 0;
                    track_src_failed(err == ESP_OK ? code : 0);
                    return;
                }
                vTaskDelay(pdMS_TO_TICKS(r > 0 ? 50 : 600));
                continue;
            }
            /* Yandex links are signed and expire: a 4xx will not heal by retrying
             * the same URL, the yamusic module fetches a new link instead */
            if (TRACK_SRC(s_src) && err == ESP_OK && code >= 400 && code < 500 && net_fail >= 2) {
                http_lock_give();
                s_playing = 0;
                s_net_state = "http error";
                track_src_failed(code);
                return;
            }
            vTaskDelay(pdMS_TO_TICKS(600));
            continue;
        }
        net_fail = 0;
        s_playing = 1;
        s_net_state = "streaming";
        if (ya_resume && code != 206) {
            /* server ignored Range: replaying from byte 0 would repeat the track */
            ESP_LOGW(TAG, "resume refused (HTTP %d)%s", code, au ? "" : ", track ends here");
            esp_http_client_close(c);
            esp_http_client_cleanup(c);
            if (au && !s_abort && gen == s_gen && au_next_url(track) > 0) {
                continue;
            }
            ya_len = 0;
            q_push_eos(gen, ya_kind >= 0 ? ya_kind : KIND_MP3);
            http_lock_give();
            if (file_wait_played(gen)) {
                s_playing = 0;
                track_src_eof();
            }
            return;
        }
        if (!s_chime && !ya_resume) {
            /* DLNA file: Content-Length gives the track size; radio has none (no bar) */
            trk_begin(gen, (s_src == SRC_DLNA || TRACK_SRC(s_src)) ? esp_http_client_get_content_length(c) : 0);
        }
        if (TRACK_SRC(s_src) && !ya_resume) {
            ya_len = esp_http_client_get_content_length(c);
            ya_got = 0;
        }
        player_net_mark_online();
        /* short read timeout: a slow server gives partial chunks quickly instead of
         * holding up to 8 s of audio back while the play queue runs dry */
        (void)esp_http_client_set_timeout_ms(c, 1500);
        char *mh = NULL;
        if (esp_http_client_get_header(c, "icy-metaint", &mh) == ESP_OK && mh && mh[0]) {
            icy.metaint = atoi(mh);
        } else if (esp_http_client_get_header(c, "Icy-Metaint", &mh) == ESP_OK && mh && mh[0]) {
            icy.metaint = atoi(mh);
        }
        int metaint = icy.metaint;
        s_icy_titles = false;
        if (metaint < 0) {
            metaint = 0;
        }
        ESP_LOGI(TAG, "icy metaint %d", metaint);
        int until_meta = metaint;
        int meta_need = 0;
        char meta[400];
        int meta_n = 0;
        int first = ya_resume ? 0 : 1;
        int use_kind = ya_resume ? ya_kind : kind;
        if (use_kind < 0) {
            char *ct = NULL;
            if (esp_http_client_get_header(c, "Content-Type", &ct) == ESP_OK && ct) {
                int mk = mime_kind(ct);
                ESP_LOGI(TAG, "content-type %s -> kind %d", ct, mk);
                if (mk >= 0) {
                    use_kind = mk;
                }
            }
        }
        if (s_br_bps < 8000) {
            char *br = NULL;
            if (esp_http_client_get_header(c, "icy-br", &br) == ESP_OK && br) {
                int kb = atoi(br);
                if (kb >= 8 && kb <= 1500) {
                    s_br_bps = kb * 1000;  /* real value is measured later while decoding */
                }
            }
        }
        TickType_t last_data = xTaskGetTickCount();
        /* "too slow" watch: a connection stuck in TCP loss recovery trickles a few kbit/s
         * for many seconds (bytes still come, so it is not a stall), while a NEW connection
         * gets a fresh burst at once - measured: 1-11 kbit/s on the old one, 190-250 right
         * after reconnecting. */
        TickType_t slow_t0 = xTaskGetTickCount();
        uint32_t slow_bytes = 0;
        static TickType_t s_slow_last_reconnect;
        bool too_slow = false;
        const int64_t conn_from = ya_got;
        bool held = false; /* the full play queue made this connection wait */
        while (!s_abort && gen == s_gen && !too_slow) {
            hls_buf_t *seg = calloc(1, sizeof(*seg));
            if (!seg) {
                break;
            }
            /* ~1 s of audio per chunk: a fixed 64 KB was 2 s at 256 kbit/s (8 s at 64k)
             * held back in the fetch task — the player had almost no cushion. */
            int cap = (s_br_bps >= 8000) ? s_br_bps / 8 : 16384;
            if (cap < 8192) {
                cap = 8192;
            }
            if (cap > CHUNK_CAP) {
                cap = CHUNK_CAP;
            }
            seg->cap = (size_t)cap;
            seg->kind = (use_kind >= 0) ? use_kind : KIND_MP3;
            seg->fresh = first;
            seg->buf = heap_caps_malloc(seg->cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!seg->buf) {
                free(seg);
                break;
            }
            int r = 0;
            while (r < (int)seg->cap && !s_abort && gen == s_gen) {
                TickType_t rd0 = xTaskGetTickCount();
                int n = esp_http_client_read(c, (char *)seg->buf + r, (int)seg->cap - r);
                if (n == -(int)ESP_ERR_HTTP_EAGAIN) {
                    /* HTTPS: the socket had bytes but the TLS record (up to 16 KB) is not
                     * complete yet ("esp_tls_conn_read error, errno=11" in the log). That
                     * returns at once, a real read timeout only after the full 1.5 s - so a
                     * quick EAGAIN means data IS arriving: not a stall. On a slow link one
                     * record can take > 7 s, and the stall check used to drop a live stream. */
                    if ((xTaskGetTickCount() - rd0) < pdMS_TO_TICKS(1000)) {
                        last_data = xTaskGetTickCount();
                    }
                    if (r > 0) {
                        break;
                    }
                    /* Stall by TIME, not by count: each EAGAIN already waited the read
                     * timeout, so the old "80 in a row" meant ~10 min of silent dead air. */
                    if ((xTaskGetTickCount() - last_data) >= pdMS_TO_TICKS(ICY_STALL_MS)) {
                        ESP_LOGW(TAG, "stream stalled %d ms, reconnect", ICY_STALL_MS);
                        s_net_state = "stalled";
                        s_icy_eagain = 80;
                        break;
                    }
                    vTaskDelay(pdMS_TO_TICKS(20));
                    continue;
                }
                s_icy_eagain = 0;
                if (n > 0) {
                    last_data = xTaskGetTickCount();
                    in_rate_add(n);
                    slow_bytes += (uint32_t)n;
                }
                {
                    TickType_t now_t = xTaskGetTickCount();
                    uint32_t ms = (uint32_t)((now_t - slow_t0) * portTICK_PERIOD_MS);
                    if (ms >= 8000) {
                        int need = s_br_bps;
                        int got = (int)((uint64_t)slow_bytes * 8000u / ms);
                        int br = need >= 8000 ? need : 128000;
                        int left_ms = (int)((int64_t)__atomic_load_n(&s_buf_bytes, __ATOMIC_RELAXED) * 8000 / br);
                        if (s_src == SRC_STREAM && need >= 8000 && got < need / 4 && left_ms < 8000 &&
                            (now_t - s_slow_last_reconnect) > pdMS_TO_TICKS(20000)) {
                            ESP_LOGW(TAG, "stream too slow (%d of %d kbit/s, %d ms left), reconnect", got / 1000,
                                     need / 1000, left_ms);
                            s_slow_last_reconnect = now_t;
                            s_net_state = "too slow";
                            too_slow = true;
                            break;
                        }
                        slow_t0 = now_t;
                        slow_bytes = 0;
                    }
                }
                if (n <= 0) {
                    if (r == 0) {
                        ESP_LOGW(TAG, "read r=%d errno=%d", n, esp_http_client_get_errno(c));
                    }
                    break;
                }
                r += n;
            }
            if (r <= 0) {
                heap_caps_free(seg->buf);
                free(seg);
                if (s_icy_eagain >= 80) {
                    s_icy_eagain = 0;
                    break;
                }
                break;
            }
            if (metaint > 0) {
                int o = 0;
                for (int i = 0; i < r; i++) {
                    uint8_t b = seg->buf[i];
                    if (meta_need > 0) {
                        if (meta_n < (int)sizeof(meta) - 1) {
                            meta[meta_n++] = (char)b;
                        }
                        if (--meta_need == 0) {
                            meta[meta_n] = 0;
                            icy_apply_meta(meta);
                            meta_n = 0;
                            until_meta = metaint;
                        }
                        continue;
                    }
                    if (until_meta == 0) {
                        meta_need = (int)b * 16;
                        meta_n = 0;
                        if (meta_need == 0) {
                            until_meta = metaint;
                        }
                        continue;
                    }
                    seg->buf[o++] = b;
                    until_meta--;
                }
                r = o;
                if (r == 0) {
                    heap_caps_free(seg->buf);
                    free(seg);
                    continue;
                }
            }
            seg->len = (size_t)r;
            if (first) {
                int sniffed = sniff_kind(seg->buf, seg->len);
                if (use_kind < 0) {
                    use_kind = sniffed >= 0 ? sniffed : KIND_MP3;
                } else if (sniffed >= 0 && sniffed != use_kind) {
                    ESP_LOGI(TAG, "sniff codec %d -> %d", use_kind, sniffed);
                    use_kind = sniffed;
                }
                seg->kind = use_kind;
                strlcpy(s_codec, kind_label(use_kind), sizeof(s_codec));
                if (use_kind == KIND_FLAC && s_br_bps < 600000) {
                    s_br_bps = 800000;  /* icy-br lies for FLAC; measured value replaces it */
                }
                first = 0;
            }
            TickType_t push0 = xTaskGetTickCount();
            int seg_len = r;
            bool pushed = q_push(seg, gen);
            if (!pushed) {
                break;
            }
            ya_got += seg_len;
            ya_kind = use_kind;
            if ((xTaskGetTickCount() - push0) > pdMS_TO_TICKS(1000)) {
                /* the queue was full (pause / slow decoder): that wait is not a stall */
                held = true;
                last_data = xTaskGetTickCount();
                slow_t0 = last_data;
                slow_bytes = 0;
            }
            if (uxQueueMessagesWaiting(s_play_q) >= 10) {
                vTaskDelay(pdMS_TO_TICKS(2));
            }
        }
        const bool ya_cut = (TRACK_SRC(s_src) && ya_len > 0 && ya_got < ya_len);
        if (!ya_cut) {
            q_push_eos(gen, use_kind);
        }
        esp_http_client_close(c);
        esp_http_client_cleanup(c);
        if (ya_cut && !s_abort && gen == s_gen) {
            ESP_LOGW(TAG, "track cut at %lld of %lld, resume", (long long)ya_got, (long long)ya_len);
            if (au && !held && ya_got - conn_from < AU_FEW_BYTES) {
                /* a filtered connection opens and then stops after a few KB: another server */
                if (au_next_url(track) == 0) {
                    http_lock_give();
                    s_playing = 0;
                    track_src_failed(0);
                    return;
                }
            } else if (au) {
                au_stream_ok(track);
            }
            vTaskDelay(pdMS_TO_TICKS(300));
            continue;
        }
        if (!s_abort && gen == s_gen) {
            if (s_src == SRC_DLNA) {
                s_playing = 0;
                dlna_handle_eof();
                break;
            }
            if (TRACK_SRC(s_src)) {
                /* the whole file is downloaded: let the queue play out, then the next track */
                http_lock_give();
                if (file_wait_played(gen)) {
                    s_playing = 0;
                    track_src_eof();
                }
                return;
            }
            s_net_reconnects++;
            if (s_net_state[0] != 's' || s_net_state[1] != 't' || s_net_state[2] != 'a') {
                s_net_state = "reconnecting";
            }
            ESP_LOGW(TAG, "stream ended, retry (int heap %u)",
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
            net_fail++;
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
    http_lock_give();
}

static void file_close_local(void)
{
    if (s_local_file) {
        fclose(s_local_file);
        s_local_file = NULL;
    }
}

/* Skip ID3v2 tags at the start of a file with fseek. With cover art they are 100 KB+,
 * bigger than one chunk: the tail of the tag went to the decoder as audio (noise and
 * a wrong format sniff), and FLAC with a leading ID3 did not open at all. */
static void file_skip_id3(FILE *f)
{
    long pos = 0;
    for (int guard = 0; guard < 4; guard++) {
        uint8_t h[10];
        if (fseek(f, pos, SEEK_SET) != 0 || fread(h, 1, sizeof(h), f) != sizeof(h) || memcmp(h, "ID3", 3) != 0 ||
            ((h[6] | h[7] | h[8] | h[9]) & 0x80)) {
            break;
        }
        size_t tot = 10 + (size_t)id3_u32(h + 6, 1) + ((h[5] & 0x10) ? 10 : 0);
        size_t want = tot < 65536 ? tot : 65536;
        /* Hourly time voice: its ID3 title (e.g. ".1980.") must not replace the track title. */
        uint8_t *t = s_chime ? NULL : heap_caps_malloc(want, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (t) {
            memcpy(t, h, sizeof(h));
            size_t got = sizeof(h) + fread(t + sizeof(h), 1, want - sizeof(h), f);
            id3_scan(t, got);
            heap_caps_free(t);
        }
        ESP_LOGI(TAG, "skip ID3 %u bytes", (unsigned)tot);
        pos += (long)tot;
    }
    fseek(f, pos, SEEK_SET);
}

static bool file_run(const char *vfs, uint32_t gen, int kind)
{
    file_close_local();
    while (sd_upload_busy() && !s_abort && gen == s_gen) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (s_abort || gen != s_gen || sd_upload_busy()) {
        s_playing = 0;
        return false;
    }
    s_disk_busy = 1;
    FILE *f = fopen(vfs, "rb");
    if (!f) {
        s_disk_busy = 0;
        ESP_LOGE(TAG, "open %s failed", vfs);
        s_playing = 0;
        return false;
    }
    bool usb = vfs && !strncmp(vfs, "/usb", 4);
    ESP_LOGI(TAG, "file %s kind=%d", vfs, kind);
    file_skip_id3(f);
    if (!s_chime) {
        struct stat fst;
        long audio0 = ftell(f);
        int64_t total = (fstat(fileno(f), &fst) == 0 && audio0 >= 0) ? (int64_t)fst.st_size - audio0 : 0;
        trk_begin(gen, total);
    }
    int first = 1;
    int use_kind = kind;
    while (!s_abort && gen == s_gen && !sd_upload_busy()) {
        hls_buf_t *seg = calloc(1, sizeof(*seg));
        if (!seg) {
            break;
        }
        seg->cap = CHUNK_CAP;
        seg->fresh = first;
        seg->buf = heap_caps_malloc(CHUNK_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!seg->buf) {
            free(seg);
            break;
        }
        size_t r = fread(seg->buf, 1, CHUNK_CAP, f);
        if (r == 0) {
            heap_caps_free(seg->buf);
            free(seg);
            break;
        }
        seg->len = r;
        if (first) {
            int sniffed = sniff_kind(seg->buf, seg->len);
            if (use_kind < 0) {
                use_kind = sniffed >= 0 ? sniffed : KIND_MP3;
            } else if (sniffed >= 0 && sniffed != use_kind) {
                ESP_LOGI(TAG, "file sniff %d -> %d", use_kind, sniffed);
                use_kind = sniffed;
            }
            if (!s_chime) {
                strlcpy(s_codec, kind_label(use_kind >= 0 ? use_kind : KIND_MP3), sizeof(s_codec));
            }
            first = 0;
        }
        seg->kind = (use_kind >= 0) ? use_kind : KIND_MP3;
        if (!q_push(seg, gen)) {
            break;
        }
    }
    if (s_abort || gen != s_gen || sd_upload_busy()) {
        fclose(f);
        s_disk_busy = 0;
        return true;
    }
    q_push_eos(gen, use_kind);
    if (usb) {
        /* Close after the decoder finishes — fclose during play wedges MSC. */
        s_local_file = f;
    } else {
        fclose(f);
    }
    s_disk_busy = 0;
    return true;
}

static bool file_wait_played(uint32_t gen)
{
    TickType_t t0 = xTaskGetTickCount();
    while (!s_file_played && !s_abort && gen == s_gen &&
           (xTaskGetTickCount() - t0) < pdMS_TO_TICKS(30 * 60 * 1000)) {
        if (s_main_paused) {
            t0 = xTaskGetTickCount();  /* a pause does not count towards the time limit */
        }
        vTaskDelay(pdMS_TO_TICKS(40));
    }
    return s_file_played && !s_abort && gen == s_gen;
}

static bool file_next_sd(char *url, size_t url_n, char *vfs, size_t vfs_n, uint32_t *gen, int *kind)
{
    if (s_src != SRC_SD) {
        return false;
    }
    int cur = sd_playing_index();
    int next = sd_auto_next(cur);  /* play order: loop / repeat / shuffle / next folder */
    if (next < 0 || (next == cur && sd_play_mode() != SD_MODE_REPEAT)) {
        return false;
    }
    const char *path = sd_file_path(next);
    if (!path || !path[0]) {
        return false;
    }
    sd_set_playing(next);
    s_title[0] = 0; /* a file without tags kept those of the previous one */
    s_artist[0] = 0;
    snprintf(url, url_n, "sd:%s", path);
    portENTER_CRITICAL(&s_url_mux);
    strlcpy(s_url, url, sizeof(s_url));
    *gen = s_gen;
    portEXIT_CRITICAL(&s_url_mux);
    remember_source(SRC_SD, url);
    sd_vfs_from_card(path, vfs, vfs_n);
    *kind = url_kind(url);
    s_playing = 1;
    s_file_played = 0;
    ESP_LOGI(TAG, "SD EOF, next %d %s", next, path);
    return vfs[0] != 0;
}

static void chime_finish(char *url, size_t url_n, uint32_t *gen)
{
    TickType_t t0 = xTaskGetTickCount();
    while (s_chime && !s_chime_done && !s_abort && *gen == s_gen &&
           xTaskGetTickCount() - t0 < pdMS_TO_TICKS(25000)) {
        vTaskDelay(pdMS_TO_TICKS(40));
    }
    int aborted = s_abort || *gen != s_gen;
    s_chime = 0;
    if (s_chime_saved_vol >= 0) {
        vol_apply(s_chime_saved_vol);
        s_chime_saved_vol = -1;
    }
    if (aborted) {
        return;
    }
    if (!s_chime_resume_on) {
        s_playing = 0;
        return;
    }
    if (s_chime_resume == SRC_FM || s_chime_resume == SRC_BT) {
        s_playing = 0;
        if (s_chime_resume == SRC_FM) {
            fm_start();
        } else {
            bt_link_start();
        }
        return;
    }
    if (!s_chime_resume_url[0]) {
        s_playing = 0;
        return;
    }
    strlcpy(url, s_chime_resume_url, url_n);
    portENTER_CRITICAL(&s_url_mux);
    strlcpy(s_url, url, sizeof(s_url));
    *gen = s_gen;
    portEXIT_CRITICAL(&s_url_mux);
    s_playing = 1;
    int kind = url_kind(url);
    ESP_LOGI(TAG, "hourly chime done, resume %s", url);
    if (strncmp(url, "sd:", 3) == 0) {
        char vfs[384];
        sd_vfs_from_card(url + 3, vfs, sizeof(vfs));
        (void)file_run(vfs, *gen, kind);
        return;
    }
    if (kind == -1) {
        hls_run(url, *gen);
    } else {
        icy_run(url, *gen, kind);
    }
}

static void fetch_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        char url[512];
        uint32_t gen;
        portENTER_CRITICAL(&s_url_mux);
        strlcpy(url, s_url, sizeof(url));
        gen = s_gen;
        portEXIT_CRITICAL(&s_url_mux);
        s_abort = 0;
        drain_q();
        s_codec[0] = 0;
        s_rebuf_level = 0;
        s_in_kbps = -1;
        s_in_bytes = 0;
        s_in_t0 = 0;
        s_net_reconnects = 0;
        s_net_last_http = 0;
        s_cookie[0] = 0;
        int kind = url_kind(url);
        ESP_LOGI(TAG, "tune %s kind=%d heap int=%u psram=%u", url, kind,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
        if (strncmp(url, "sd:", 3) == 0) {
            char vfs[384];
            sd_vfs_from_card(url + 3, vfs, sizeof(vfs));
            for (;;) {
                s_file_played = 0;
                bool opened = file_run(vfs, gen, kind);
                if (s_chime && gen == s_chime_gen) {
                    if (!opened) {
                        s_chime_done = 1;
                    }
                    chime_finish(url, sizeof(url), &gen);
                    break;
                }
                if (!opened || s_abort || gen != s_gen) {
                    break;
                }
                if (!file_wait_played(gen)) {
                    file_close_local();
                    break;
                }
                bool usb = !strncmp(vfs, "/usb", 4);
                file_close_local();
                if (usb) {
                    vTaskDelay(pdMS_TO_TICKS(800));
                }
                if (!file_next_sd(url, sizeof(url), vfs, sizeof(vfs), &gen, &kind)) {
                    s_playing = 0;
                    break;
                }
            }
            continue;
        }
        if (kind == -1) {
            hls_run(url, gen);
        } else {
            icy_run(url, gen, kind);
        }
    }
}

void player_out_pcm16(int16_t *pcm, int frames, int ch, uint32_t rate)
{
    s_out_from_usb = 1;
    if (rate) {
        i2s_open(rate, 2);
    }
    pcm_write_src(pcm, frames, ch, true);
    s_out_from_usb = 0;
}

void player_usb_session_begin(int idx, const char *path)
{
    player_exclusive_source(SRC_SD);
    s_abort = 1;
    s_main_paused = 0;
    s_gen++;
    s_usb_out = 1;
    s_playing = 1;
    s_sd = 1;
    s_src = SRC_SD;
    s_title[0] = 0;
    s_artist[0] = 0;
    s_codec[0] = 0;
    s_br_bps = 0;
    sd_set_playing(idx);
    char url[176];
    snprintf(url, sizeof(url), "sd:%s", path ? path : "");
    remember_source(SRC_SD, url);
}

void player_usb_out_release(void)
{
    s_usb_out = 0;
    s_out_from_usb = 0;
}

void player_usb_session_end(void)
{
    s_usb_out = 0;
    s_out_from_usb = 0;
    if (s_src == SRC_SD) {
        s_playing = 0;
    }
}

/* the source the PLAY button starts when the current one is switched off */
static play_source_t svc_first_source(void)
{
    static const play_source_t k_order[] = {SRC_STREAM, SRC_YANDEX, SRC_AUDIUS, SRC_JAMENDO,
                                            SRC_SD, SRC_DLNA, SRC_FM, SRC_BT};
    for (size_t i = 0; i < sizeof(k_order) / sizeof(k_order[0]); i++) {
        play_source_t s = k_order[i];
        if (nr_svc_on(s) && !(s == SRC_SD && !KIT_SD_USB) && !(s == SRC_FM && !KIT_FM) &&
            !(s == SRC_BT && !KIT_BT)) {
            return s;
        }
    }
    return SRC_STREAM;
}

static void svc_src_fix(void)
{
    if (!s_playing && !nr_svc_on(s_src)) {
        s_src = svc_first_source();
    }
}

/* true = the service is switched off in the web page, do not start it */
static bool svc_refused(play_source_t src)
{
    if (nr_svc_on(src)) {
        return false;
    }
    ESP_LOGW(TAG, "source %d is switched off in the settings", (int)src);
    svc_src_fix();
    return true;
}

void player_service_changed(play_source_t svc)
{
    if (!nr_svc_on(svc)) {
        if (svc == SRC_FM) {
            if (fm_is_on()) {
                fm_stop();
                persist_schedule(false); /* fm_stop() works later, s_src is changed below */
            }
        } else if (svc == SRC_BT) {
            if (bt_is_on()) {
                bt_link_stop();
            }
        } else if (s_src == svc) {
            player_source_power(svc, false);
        }
    }
    svc_src_fix();
}

static void play_url(const char *url, bool force)
{
    if (!url || !url[0]) {
        return;
    }
    play_source_t next = strncmp(url, "sd:", 3) == 0 ? SRC_SD : SRC_STREAM;
    if (!force && svc_refused(next)) {
        return;
    }
    usb_play_stop();
    player_exclusive_source(next);
    s_abort = 1;
    s_main_paused = 0;
    s_gen++;
    s_file_played = 0;
    s_playing = 1;
    s_title[0] = 0;
    s_artist[0] = 0;
    s_sd = next == SRC_SD;
    remember_source(next, url);
    if (!s_sd) {
        sd_set_playing(-1);
    }
    portENTER_CRITICAL(&s_url_mux);
    strlcpy(s_url, url, sizeof(s_url));
    s_gen++;
    portEXIT_CRITICAL(&s_url_mux);
    if (s_fetch) {
        xTaskNotifyGive(s_fetch);
    }
}

void player_play_url(const char *url)
{
    play_url(url, false);
}

static void play_http_src(const char *url, play_source_t src)
{
    if (!url || !url[0] || svc_refused(src)) {
        return;
    }
    usb_play_stop();
    player_exclusive_source(src);
    s_abort = 1;
    s_main_paused = 0;
    s_gen++;
    s_playing = 1;
    s_title[0] = 0;
    s_artist[0] = 0;
    s_sd = 0;
    s_file_played = 0;
    remember_source(src, url);
    sd_set_playing(-1);
    portENTER_CRITICAL(&s_url_mux);
    strlcpy(s_url, url, sizeof(s_url));
    s_gen++;
    portEXIT_CRITICAL(&s_url_mux);
    if (s_fetch) {
        xTaskNotifyGive(s_fetch);
    }
}

void player_play_dlna(const char *url)
{
    play_http_src(url, SRC_DLNA);
}

uint32_t player_play_yandex(const char *url, const char *title, const char *artist)
{
    play_http_src(url, SRC_YANDEX);
    if (title && title[0]) {
        strlcpy(s_title, title, sizeof(s_title));
    }
    if (artist && artist[0]) {
        strlcpy(s_artist, artist, sizeof(s_artist));
    }
    return s_gen;
}

uint32_t player_play_jamendo(const char *url, const char *title, const char *artist)
{
    play_http_src(url, SRC_JAMENDO);
    if (title && title[0]) {
        strlcpy(s_title, title, sizeof(s_title));
    }
    if (artist && artist[0]) {
        strlcpy(s_artist, artist, sizeof(s_artist));
    }
    return s_gen;
}

uint32_t player_play_audius(const char *url, const char *title, const char *artist)
{
    play_http_src(url, SRC_AUDIUS);
    if (title && title[0]) {
        strlcpy(s_title, title, sizeof(s_title));
    }
    if (artist && artist[0]) {
        strlcpy(s_artist, artist, sizeof(s_artist));
    }
    return s_gen;
}

uint32_t player_play_renderer(const char *url, const char *title, const char *artist)
{
    play_http_src(url, SRC_DLNA);
    if (title && title[0]) {
        strlcpy(s_title, title, sizeof(s_title));
    }
    if (artist && artist[0]) {
        strlcpy(s_artist, artist, sizeof(s_artist));
    }
    return s_gen;
}

uint32_t player_gen(void)
{
    return s_gen;
}

int64_t player_air_ms(void)
{
    portENTER_CRITICAL(&s_url_mux);
    int64_t at = s_air_gen == s_gen ? s_air_ms : 0;
    TickType_t t = s_air_tick;
    portEXIT_CRITICAL(&s_url_mux);
    /* the decoder runs as fast as the sound plays; the I2S DMA holds another 0.2 s */
    return at ? at + (int64_t)pdTICKS_TO_MS(xTaskGetTickCount() - t) - 200 : 0;
}

void player_air_title(uint32_t gen, const char *artist, const char *title)
{
    if (gen != s_gen || s_src != SRC_STREAM || s_chime) {
        return;
    }
    if (strcmp(s_artist, artist) != 0 || strcmp(s_title, title) != 0) {
        strlcpy(s_artist, artist, sizeof(s_artist));
        strlcpy(s_title, title, sizeof(s_title));
        ESP_LOGI(TAG, "track %s%s%s", s_artist, s_artist[0] ? " - " : "", s_title);
    }
}

bool player_is_paused(void)
{
    return s_playing && s_main_paused;
}

static void play_index(int idx, bool force)
{
    const char *url = stations_url(idx);
    if (!url || !url[0]) {
        return;
    }
    if (!force && svc_refused(strncmp(url, "sd:", 3) == 0 ? SRC_SD : SRC_STREAM)) {
        return;
    }
    if (strncmp(url, "mqtt:", 5) == 0) {
        /* not a stream: Home Assistant starts it (e.g. Music Assistant on this radio) */
        s_idx = idx;
        stations_remember(idx);
        ESP_LOGI(TAG, "station %d %s: request %s", idx, stations_name(idx), url + 5);
        mqtt_link_request(url + 5);
        return;
    }
    s_idx = idx;
    if (strncmp(url, "sd:", 3) != 0) {
        stations_remember(idx);
    }
    ESP_LOGI(TAG, "station %d %s", idx, stations_name(idx));
    play_url(url, force);
}

void player_play_index(int idx)
{
    play_index(idx, false);
}

void player_play_alarm(int idx)
{
    play_index(idx, true);
}

void player_play_sd(int idx)
{
    if (sd_file_is_dir(idx) || svc_refused(SRC_SD)) {
        return;
    }
    const char *path = sd_file_path(idx);
    if (!path || !path[0]) {
        return;
    }
    if (sd_file_is_usb(idx)) {
        usb_play_start(idx);
        return;
    }
    usb_play_stop();
    sd_set_playing(idx);
    int n = stations_count();
    for (int i = 0; i < n; i++) {
        const char *u = stations_url(i);
        if (u && strncmp(u, "sd:", 3) == 0 && strcmp(u + 3, path) == 0) {
            player_play_index(i);
            return;
        }
    }
    char url[176];
    snprintf(url, sizeof(url), "sd:%s", path);
    player_play_url(url);
}

int player_is_sd(void)
{
    return s_sd;
}

bool player_pause(void)
{
    if (usb_play_active()) {
        if (usb_play_paused()) {
            return false;
        }
        usb_play_pause(true);
        s_playing = 0;
        return true;
    }
    /* SD card / DLNA: hold the pipeline (s_playing stays 1 inside, see player_is_playing) */
    if (s_playing && !s_main_paused && !s_chime && (s_src == SRC_SD || s_src == SRC_DLNA || TRACK_SRC(s_src))) {
        s_main_paused = 1;
        return true;
    }
    return false;
}

bool player_resume(void)
{
    if (usb_play_active()) {
        if (!usb_play_paused()) {
            return false;
        }
        usb_play_pause(false);
        s_playing = 1;
        return true;
    }
    if (s_main_paused && s_playing) {
        s_main_paused = 0;
        return true;
    }
    return false;
}

void player_quiesce_storage(void)
{
    player_stop();
    for (int i = 0; i < 150 && (s_disk_busy || usb_play_active()); i++) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void player_stop(void)
{
    usb_play_stop();
    bool own = !s_source_busy;
    if (own) {
        s_source_busy = 1;
        bt_link_exclusive_leaving();
        fm_exclusive_leaving();
    }
    s_abort = 1;
    s_main_paused = 0;
    s_gen++;
    s_playing = 0;
    s_sd = 0;
    sd_set_playing(-1);
    persist_schedule(false);
    if (own) {
        s_source_busy = 0;
    }
}

play_source_t player_source(void)
{
    return s_src;
}

bool player_source_is_on(play_source_t src)
{
    if (src == SRC_FM) {
        return fm_is_on();
    }
    if (src == SRC_BT) {
        return bt_is_on();
    }
    if (src == SRC_DLNA) {
        return s_playing && s_src == SRC_DLNA;
    }
    return s_playing && s_src == src;
}

void player_source_power(play_source_t src, bool on)
{
    if (!on) {
        if (src == SRC_FM) {
            fm_stop();
            return;
        }
        if (src == SRC_BT) {
            bt_link_stop();
            return;
        }
        if (src == SRC_YANDEX) {
            ya_power(false);
            return;
        }
        if (src == SRC_AUDIUS) {
            au_power(false);
            return;
        }
        if (src == SRC_JAMENDO) {
            ja_power(false);
            return;
        }
        if (s_src == src) {
            player_stop();
        }
        return;
    }
    /* module not chosen in the flasher (old IR binding, autoplay or alarm setting):
     * keep playing what plays now instead of switching to silence */
    if ((src == SRC_FM && !KIT_FM) || (src == SRC_BT && !KIT_BT) ||
        (src == SRC_SD && !KIT_SD_USB)) {
        return;
    }
    if (svc_refused(src)) {
        return;
    }
    if (src == SRC_STREAM) {
        int idx = s_idx;
        if (idx < 0 || idx >= stations_count() || !stations_is_stream(idx)) {
            idx = -1;
            int n = stations_count();
            for (int i = 0; i < n; i++) {
                if (stations_is_stream(i)) {
                    idx = i;
                    break;
                }
            }
        }
        if (idx >= 0) {
            player_play_index(idx);
        } else {
            player_stop();
        }
        return;
    }
    if (src == SRC_SD) {
        int n = sd_file_count();
        if (n > 0) {
            int i = sd_playing_index();
            if (i < 0 || i >= n) {
                i = 0;
            }
            player_play_sd(i);
        } else {
            ESP_LOGW(TAG, "SD on: no files");
            player_stop();
            s_src = SRC_SD;
        }
        return;
    }
    if (src == SRC_DLNA) {
        dlna_power(true);
        return;
    }
    if (src == SRC_YANDEX) {
        ya_power(true);
        return;
    }
    if (src == SRC_AUDIUS) {
        au_power(true);
        return;
    }
    if (src == SRC_JAMENDO) {
        ja_power(true);
        return;
    }
    if (src == SRC_BT) {
        bt_link_start();
        return;
    }
    if (src == SRC_FM) {
        fm_start();
        return;
    }
    ESP_LOGW(TAG, "source %d on: not implemented, stopping radio", (int)src);
    player_stop();
    s_src = src;
}

void player_set_source(play_source_t src)
{
    s_src = src;
    if (src != SRC_SD) {
        s_sd = 0;
    }
}

void player_exclusive_source(play_source_t keep)
{
    if (s_source_busy) {
        return;
    }
    s_source_busy = 1;
    if (keep != SRC_BT) {
        bt_link_exclusive_leaving();
    }
    if (keep != SRC_FM) {
        fm_exclusive_leaving();
    }
    if (s_playing && s_src != keep) {
        s_abort = 1;
        s_main_paused = 0;
        s_gen++;
        s_playing = 0;
        s_sd = 0;
        sd_set_playing(-1);
    }
    s_src = keep;
    s_source_busy = 0;
    if (keep != SRC_SD) {
        usb_play_stop();
    }
}

void player_source_started(play_source_t src)
{
    player_exclusive_source(src);
    s_src = src;
    remember_source(src, NULL);
}

void player_source_stopped(play_source_t src)
{
    if (s_src == src) {
        persist_schedule(false);
    }
}

static int find_sd_path(const char *want)
{
    if (!want || !want[0]) {
        return -1;
    }
    if (!strncmp(want, "sd:", 3)) {
        want += 3;
    }
    for (int i = 0; i < sd_file_count(); i++) {
        if (!strcmp(sd_file_path(i), want)) {
            return i;
        }
    }
    return -1;
}

static int find_stream_url(const char *url)
{
    if (!url || !url[0]) {
        return -1;
    }
    for (int i = 0; i < stations_count(); i++) {
        if (stations_is_stream(i) && !strcmp(stations_url(i), url)) {
            return i;
        }
    }
    return -1;
}

/* Right after the station list is loaded, before the UI draws: make "current" the station
 * boot playback will start. Until Wi-Fi was up (~15 s) the screen showed station 0 and even
 * fetched its logo, then jumped to the real one. */
void player_boot_preselect(bool autoplay, play_source_t autoplay_src, int autoplay_station,
                           play_source_t last_src, int last_station, const char *last_url)
{
    int idx = -1;
    play_source_t src = autoplay ? autoplay_src : last_src;
    if (src == SRC_STREAM) {
        if (autoplay) {
            idx = autoplay_station;
        } else {
            idx = find_stream_url(last_url);
            if (idx < 0) {
                idx = last_station;
            }
        }
    }
    if (idx < 0 || idx >= stations_count() || !stations_is_stream(idx)) {
        idx = stations_boot_index();  /* last listened stream from NVS (also when resume is off) */
    }
    if (idx >= 0 && idx < stations_count()) {
        stations_remember(idx);
        s_idx = idx;
        ESP_LOGI(TAG, "boot station %d %s", idx, stations_name(idx));
    }
    svc_src_fix();
}

void player_boot_resume(bool autoplay, play_source_t autoplay_src, int autoplay_station,
                        const char *autoplay_url, bool last_ok, bool last_on,
                        play_source_t last_src, int last_station,
                        const char *last_sd, const char *last_url)
{
    play_source_t src = autoplay ? autoplay_src : last_src;
    if (!autoplay && (!last_ok || !last_on)) {
        ESP_LOGI(TAG, "boot resume: last source was off");
        return;
    }
    ESP_LOGI(TAG, "boot %s source=%d", autoplay ? "autoplay" : "resume", (int)src);
    if (src == SRC_FM || src == SRC_BT || src == SRC_YANDEX || src == SRC_AUDIUS || src == SRC_JAMENDO) {
        player_source_power(src, true);  /* Yandex: asks HA again once MQTT is up */
        return;
    }
    if (src == SRC_DLNA) {
        const char *url = autoplay && autoplay_url && autoplay_url[0] ? autoplay_url : last_url;
        if (url && url[0]) {
            player_play_dlna(url);
        }
        return;
    }
    if (src == SRC_SD) {
        const char *path = autoplay && autoplay_url && autoplay_url[0] ? autoplay_url : last_sd;
        int i = find_sd_path(path);
        if (i >= 0) {
            player_play_sd(i);
        } else if (path && path[0]) {
            char url[192];
            if (!strncmp(path, "sd:", 3)) {
                player_play_url(path);
            } else {
                snprintf(url, sizeof(url), "sd:%s", path);
                player_play_url(url);
            }
        } else {
            ESP_LOGW(TAG, "boot SD track not found");
        }
        return;
    }
    int idx = autoplay ? autoplay_station : find_stream_url(last_url);
    if (idx < 0 && !autoplay) {
        idx = last_station;
    }
    if (idx >= 0 && idx < stations_count() && stations_is_stream(idx)) {
        player_play_index(idx);
    } else {
        ESP_LOGW(TAG, "boot stream not found");
    }
}

static void i2s_float_pin(int pin)
{
    if (pin < 0) {
        return;
    }
    gpio_num_t gpio = (gpio_num_t)pin;
    gpio_reset_pin(gpio);
    /* gpio_reset_pin enables a pull-up, which holds the DAC lines against the BT module. */
    gpio_set_pull_mode(gpio, GPIO_FLOATING);
    gpio_set_direction(gpio, GPIO_MODE_INPUT);
}

static volatile int s_bt_mode;

static void i2s_release_pins(void)
{
    out_lock();  // no write may be using s_tx while it is deleted
    s_i2s_released = 1;
#if defined(NEC_BOARD_S3DEVKIT)  /* RDA5807FP I2S code; used when KIT_FM_I2S_OUT */
    fmi_close_locked();
#endif
    if (s_tx) {
        i2s_channel_disable(s_tx);
        i2s_del_channel(s_tx);
        s_tx = NULL;
    }
    i2s_float_pin(s_i2s_bclk);
    i2s_float_pin(s_i2s_lrc);
    i2s_float_pin(s_i2s_dout);
    out_unlock();
}

void player_i2s_release(void)
{
    s_bt_mode = 1;
#ifdef I2S_HAS_INTERNAL
    /* Companion shares only the external DAC header. The onboard speaker stays put. */
    if (s_i2s_bclk != I2S_BCLK_EXT) {
        ESP_LOGI(TAG, "BT on, internal speaker unchanged");
        return;
    }
#endif
    i2s_release_pins();
    ESP_LOGI(TAG, "I2S %d/%d/%d released for BT", s_i2s_bclk, s_i2s_lrc, s_i2s_dout);
}

void player_bt_follow(void)
{
    s_bt_mode = 1;
}

bool player_bt_on_speaker(void)
{
    return false;
}

void player_bt_audio_info(char *buf, size_t n)
{
    if (!buf || !n) {
        return;
    }
    snprintf(buf, n, "%s", s_bt_mode ? TR("динамик", "speaker") : TR("выкл", "off"));
}

static void i2s_claim_locked(void)
{
    s_bt_mode = 0;
    if (!s_i2s_released) {
        return;
    }
    s_i2s_released = 0;
    uint32_t rate = s_i2s_rate ? s_i2s_rate : 44100;
    if (!s_tx) {
        i2s_open(rate, 2);
        ESP_LOGI(TAG, "I2S claimed");
        return;
    }
    /* gpio_reset_pin in release unbinds the matrix; enable alone stays silent. */
    (void)i2s_channel_disable(s_tx);
    i2s_std_gpio_config_t gpio = {
        .mclk = I2S_GPIO_UNUSED,
        .bclk = s_i2s_bclk,
        .ws = s_i2s_lrc,
        .dout = s_i2s_dout,
        .din = I2S_GPIO_UNUSED,
        .invert_flags = {.mclk_inv = false, .bclk_inv = false, .ws_inv = false},
    };
    esp_err_t err = i2s_channel_reconfig_std_gpio(s_tx, &gpio);
    if (err == ESP_OK) {
        err = i2s_channel_enable(s_tx);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "I2S reclaim %s, recreate", esp_err_to_name(err));
        i2s_del_channel(s_tx);
        s_tx = NULL;
        i2s_open(rate, 2);
    }
    ESP_LOGI(TAG, "I2S claimed");
}

static bool i2s_set_external_locked(bool external)
{
    if (!KIT_EXT_DAC && external) {
        ESP_LOGW(TAG, "external DAC is not in this kit");
        return false;
    }
#ifndef I2S_HAS_INTERNAL
    (void)external;
    ESP_LOGW(TAG, "board has no separate I2S route");
    return false;
#else
    int bclk = external ? I2S_BCLK_EXT : I2S_BCLK_INT;
    int lrc = external ? I2S_LRC_EXT : I2S_LRC_INT;
    int dout = external ? I2S_DOUT_EXT : I2S_DOUT_INT;
    if (bclk == s_i2s_bclk && lrc == s_i2s_lrc && dout == s_i2s_dout) {
        return true;
    }
    int prev_bclk = s_i2s_bclk;
    int prev_lrc = s_i2s_lrc;
    int prev_dout = s_i2s_dout;
    if (s_tx) {
        (void)i2s_channel_disable(s_tx);
    }
    gpio_reset_pin(s_i2s_bclk);
    gpio_reset_pin(s_i2s_lrc);
    gpio_reset_pin(s_i2s_dout);
    s_i2s_bclk = bclk;
    s_i2s_lrc = lrc;
    s_i2s_dout = dout;
    /* Shared header must stay Hi-Z for whoever is not the owner. */
    if (prev_bclk == I2S_BCLK_EXT && !external) {
        i2s_float_pin(prev_bclk);
        i2s_float_pin(prev_lrc);
        i2s_float_pin(prev_dout);
    }
    if (s_bt_mode && external) {
        i2s_release_pins();
        ESP_LOGI(TAG, "I2S route external, lines left for BT");
        return true;
    }
    if (s_i2s_released && !external) {
        s_i2s_released = 0;
        i2s_open(s_i2s_rate ? s_i2s_rate : 44100, 2);
        ESP_LOGI(TAG, "I2S route internal BCLK=%d LRC=%d DOUT=%d",
                 s_i2s_bclk, s_i2s_lrc, s_i2s_dout);
        return true;
    }
    if (s_tx && !s_i2s_released) {
        i2s_std_gpio_config_t gpio = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = s_i2s_bclk,
            .ws = s_i2s_lrc,
            .dout = s_i2s_dout,
            .din = I2S_GPIO_UNUSED,
            .invert_flags = {.mclk_inv = false, .bclk_inv = false, .ws_inv = false},
        };
        esp_err_t err = i2s_channel_reconfig_std_gpio(s_tx, &gpio);
        if (err == ESP_OK) {
            err = i2s_channel_enable(s_tx);
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "I2S route change: %s", esp_err_to_name(err));
            return false;
        }
    }
    ESP_LOGI(TAG, "I2S route %s BCLK=%d LRC=%d DOUT=%d",
             external ? "external" : "internal", s_i2s_bclk, s_i2s_lrc, s_i2s_dout);
    return true;
#endif
}

#if defined(NEC_BOARD_S3DEVKIT)  /* RDA5807FP I2S code; used when KIT_FM_I2S_OUT */
#define FMI_FRAMES 256
static int16_t s_fmi_buf[FMI_FRAMES * 2];

static void fmi_task(void *arg)
{
    (void)arg;
    TickType_t peak_at = xTaskGetTickCount();
    int peak = 0;
    while (s_fmi_run) {
        out_lock();
        if (!s_fmi_run || !s_rx || !s_tx || s_i2s_released) {
            out_unlock();
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        size_t got = 0;
        esp_err_t e = i2s_channel_read(s_rx, s_fmi_buf, sizeof(s_fmi_buf), &got, pdMS_TO_TICKS(100));
        int frames = (int)(got / 4);
        if (e == ESP_OK && frames > 0) {
            for (int i = 0; i < frames * 2; i++) {
                int v = s_fmi_buf[i] < 0 ? -s_fmi_buf[i] : s_fmi_buf[i];
                if (v > peak) {
                    peak = v;
                }
            }
            s_out_from_fm = 1;
            pcm_write_locked(s_fmi_buf, frames, 2);
            s_out_from_fm = 0;
        }
        out_unlock();
        TickType_t now = xTaskGetTickCount();
        if (now - peak_at > pdMS_TO_TICKS(10000)) {  // a level line in /api/log every 10 s: wiring check
            ESP_LOGI(TAG, "FM I2S in: peak %d%s", peak, peak ? "" : " (silence: check SD wire / FP chip)");
            peak = 0;
            peak_at = now;
        }
        taskYIELD();  // let a waiting out_lock user in
    }
    s_fmi_task = NULL;
    vTaskDelete(NULL);
}

bool player_fm_i2s_start(void)
{
    if (!KIT_FM_I2S_OUT) {
        return false;
    }
    for (int i = 0; i < 30 && s_fmi_task && !s_fmi_run; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));  // previous task still leaving
    }
    if (s_fmi_task && s_fmi_run && s_rx) {
        return true;
    }
    player_i2s_claim();
    out_lock();
    if (s_i2s_released) {
        out_unlock();
        ESP_LOGW(TAG, "FM I2S: lines are with BT");
        return false;
    }
    fmi_close_locked();
    if (s_tx) {
        i2s_channel_disable(s_tx);
        i2s_del_channel(s_tx);
        s_tx = NULL;
    }
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    /* both halves get these DMA buffers: 2 x 6 x 240 x 4 = 11.5 KB internal RAM */
    chan.dma_desc_num = 6;
    chan.dma_frame_num = 240;
    chan.auto_clear = true;
    esp_err_t err = i2s_new_channel(&chan, &s_tx, &s_rx);
    i2s_std_config_t std = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(FMI_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg =
            {
                .mclk = I2S_GPIO_UNUSED,
                .bclk = s_i2s_bclk,
                .ws = s_i2s_lrc,
                .dout = s_i2s_dout,
                .din = FM_I2S_DIN,
                .invert_flags = {.mclk_inv = false, .bclk_inv = false, .ws_inv = false},
            },
    };
    if (err == ESP_OK) {
        err = i2s_channel_init_std_mode(s_tx, &std);
    }
    if (err == ESP_OK) {
        err = i2s_channel_init_std_mode(s_rx, &std);
    }
    if (err == ESP_OK) {
        err = i2s_channel_enable(s_tx);
    }
    if (err == ESP_OK) {
        err = i2s_channel_enable(s_rx);
    }
    if (err == ESP_OK) {
        s_i2s_rate = FMI_RATE;
        s_i2s_ch = 2;
        s_fmi_run = 1;
        if (xTaskCreatePinnedToCore(fmi_task, "fmi2s", 3072, NULL, NR_PRIO_AUDIO, &s_fmi_task,
                                    NR_CORE_AUDIO) != pdPASS) {
            s_fmi_task = NULL;
            err = ESP_ERR_NO_MEM;
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "FM I2S in: %s", esp_err_to_name(err));
        if (s_rx) {
            fmi_close_locked();
        } else if (s_tx) {
            i2s_del_channel(s_tx);
            s_tx = NULL;
        }
        i2s_open_locked(FMI_RATE, 2);
        out_unlock();
        return false;
    }
    out_unlock();
    ESP_LOGI(TAG, "FM I2S in %d Hz BCLK=%d LRC=%d DIN=%d -> DAC DOUT=%d", FMI_RATE, s_i2s_bclk,
             s_i2s_lrc, FM_I2S_DIN, s_i2s_dout);
    return true;
}

void player_fm_i2s_stop(void)
{
    if (!s_fmi_task && !s_rx) {
        return;
    }
    s_fmi_run = 0;
    for (int i = 0; i < 30 && s_fmi_task; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    out_lock();
    fmi_close_locked();
    if (!s_i2s_released) {
        i2s_open_locked(FMI_RATE, 2);  // plain TX again: a chime may be writing right now
    }
    out_unlock();
}
#else
bool player_fm_i2s_start(void)
{
    return false;
}

void player_fm_i2s_stop(void)
{
}
#endif

bool player_is_playing(void)
{
    return s_playing && !s_main_paused;
}

int player_volume(void)
{
    return s_vol_pct;
}

static int vol_q15_out(void)
{
    int vol = s_vol_q15;
    /* PCM5102 ~2 Vrms at 0 dBFS overdrives a typical speaker amp: with half FS at 100%
     * internet radio (loud, dense masters) still crackled above 50% UI on the DevKit.
     * Decoded audio (stream/SD/USB) gets quarter FS at 100% = the old clean 50%.
     * FM I2S keeps half FS: the RDA chip volume already attenuates it once. */
    if (s_i2s_dout == I2S_DOUT_EXT) {
#if defined(NEC_BOARD_S3DEVKIT)
        vol = s_out_from_fm ? vol / 2 : vol / 4;
#else
        vol = vol / 4;
#endif
    }
    return vol;
}

static void vol_apply(int percent)
{
    if (percent < 0) {
        percent = 0;
    }
    if (percent > 100) {
        percent = 100;
    }
    s_vol_pct = percent;
    s_vol_q15 = (percent * 32767) / 100;
}

static void vol_save_schedule(void)
{
    s_vol_dirty = 1;
    if (s_persist_task) {
        xTaskNotifyGive(s_persist_task);
    }
}

static void vol_load(void)
{
    nvs_handle_t nvs;
    int32_t v = 70;
    if (nvs_open("necradio", NVS_READONLY, &nvs) != ESP_OK) {
        return;
    }
    if (nvs_get_i32(nvs, "vol", &v) == ESP_OK) {
        vol_apply((int)v);
        ESP_LOGI(TAG, "volume restore %d%%", s_vol_pct);
    }
    nvs_close(nvs);
}

static void runtime_load(void)
{
    s_i2s_bclk = I2S_BCLK;  /* default route; NVS may pick the external DAC below */
    s_i2s_lrc = I2S_LRC;
    s_i2s_dout = I2S_DOUT;
    nvs_handle_t nvs;
    if (nvs_open("necradio", NVS_READONLY, &nvs) != ESP_OK) {
        return;
    }
    uint8_t ext = 0;
    esp_err_t have_ext = nvs_get_u8(nvs, "i2sExt", &ext);
#if defined(I2S_HAS_INTERNAL)
    if (!KIT_EXT_DAC) {
        ext = 0;
    } else if (have_ext != ESP_OK) {
        ext = 1;
    }
#else
    (void)have_ext;
    ext = 0;
#endif
    int32_t st = 0;
    if (nvs_get_i32(nvs, "lastSt", &st) == ESP_OK) {
        s_idx = st;
    }
    size_t n = sizeof(s_last_sd);
    (void)nvs_get_str(nvs, "lastSd", s_last_sd, &n);
    n = sizeof(s_last_url);
    (void)nvs_get_str(nvs, "lastUrl", s_last_url, &n);
    int32_t bass = 0;
    int32_t mid = 0;
    int32_t treble = 0;
    (void)nvs_get_i32(nvs, "bass", &bass);
    (void)nvs_get_i32(nvs, "mid", &mid);
    (void)nvs_get_i32(nvs, "treble", &treble);
    uint8_t loud = 0;
    (void)nvs_get_u8(nvs, "loud", &loud);
    uint8_t agc = 0;
    (void)nvs_get_u8(nvs, "agc", &agc);
    int32_t bal = 0;
    (void)nvs_get_i32(nvs, "bal", &bal);
    uint8_t soft = 1;
    (void)nvs_get_u8(nvs, "soft", &soft);
    int32_t sd_mode = 0;
    (void)nvs_get_i32(nvs, "sdMode", &sd_mode);
    int32_t ch_vol = 0;
    (void)nvs_get_i32(nvs, "chVol", &ch_vol);
    nvs_close(nvs);
    player_set_chime_vol((int)ch_vol);
    player_set_tone((int)bass, (int)mid, (int)treble);
    player_set_loudness(loud != 0);
    player_set_agc(agc != 0);
    player_set_balance((int)bal);
    player_set_soft_start(soft != 0);
    sd_set_play_mode((int)sd_mode);
#ifdef I2S_HAS_INTERNAL
    if (ext) {
        s_i2s_bclk = I2S_BCLK_EXT;
        s_i2s_lrc = I2S_LRC_EXT;
        s_i2s_dout = I2S_DOUT_EXT;
    } else {
        s_i2s_bclk = I2S_BCLK_INT;
        s_i2s_lrc = I2S_LRC_INT;
        s_i2s_dout = I2S_DOUT_INT;
    }
    ESP_LOGI(TAG, "I2S route %s", ext ? "external" : "internal");
#else
    if (ext) {
        ESP_LOGW(TAG, "external I2S requested but board has no separate route");
    }
#endif
}

void player_set_volume(int percent)
{
    int prev = s_vol_pct;
    vol_apply(percent);
    if (fm_is_on()) {
        fm_set_volume(s_vol_pct);
    }
    if (s_vol_pct != prev) {
        ESP_LOGI(TAG, "volume %d%%", s_vol_pct);
        vol_save_schedule();
    }
}

int player_index(void)
{
    return s_idx;
}

void player_station_moved(int from, int to)
{
    s_idx = stations_moved_index(s_idx, from, to);  /* same station keeps playing */
    persist_schedule(s_last_on != 0);               /* save the new index, on/off unchanged */
}

void player_station_edited(int idx)
{
    /* new URL of the station that is on now: switch to it at once */
    if (idx == s_idx && s_src == SRC_STREAM && s_playing) {
        const char *u = stations_url(idx);
        if (u && strcmp(u, s_url) != 0) {
            player_play_index(idx);
        }
    }
}

void player_station_deleted(int idx)
{
    if (idx >= 0 && s_idx > idx) {
        s_idx--;  // keep pointing at the same station
    }
}

const char *player_last_url(void)
{
    return s_last_url;
}

const char *player_title(void)
{
    return s_title;
}

const char *player_artist(void)
{
    return s_artist;
}

const char *player_codec(void)
{
    return s_codec;
}

void player_note_media(const char *codec, int bps)
{
    if (codec) {
        strlcpy(s_codec, codec, sizeof(s_codec));
    }
    if (bps < 0) {
        s_br_bps = 0;
    } else if (bps >= 8000 && bps <= 2000000) {
        s_br_bps = bps;
    }
}

void player_media_text(char *buf, size_t n, int compact)
{
    if (!buf || !n) {
        return;
    }
    buf[0] = 0;
    if (!s_playing && !usb_play_active()) {
        return;
    }
    if (s_src != SRC_STREAM && s_src != SRC_SD && s_src != SRC_DLNA && !TRACK_SRC(s_src)) {
        return;
    }
    if (!s_codec[0]) {
        return;
    }
    int kbps = (s_br_bps >= 8000) ? (s_br_bps + 500) / 1000 : 0;
    if (kbps > 0) {
        snprintf(buf, n, compact ? TR("%s %dк", "%s %dk") : TR("%s %d кбит/с", "%s %d kbps"), s_codec, kbps);
    } else {
        snprintf(buf, n, "%s", s_codec);
    }
}

int player_buffer_percent(void)
{
    if (s_usb_out && usb_play_active()) {
        return 100;  /* USB files are decoded straight from the drive: nothing to wait for */
    }
    return s_buf_pct;
}

void player_track_usb_begin(int64_t total)
{
    trk_begin(s_gen, total);
}

void player_track_usb_note(uint32_t consumed, uint32_t frames, uint32_t rate)
{
    if (!s_usb_out || s_trk_gen != s_gen) {
        return;
    }
    s_trk_done += consumed;
    if (rate) {
        s_trk_us += (uint64_t)frames * 1000000ull / rate;
    }
}

bool player_track_pos(int *pos_ms, int *dur_ms, int *permille)
{
    int pos = 0, dur = 0, pm = -1;
    bool ok = s_trk_gen == s_gen && (s_src == SRC_SD || s_src == SRC_DLNA || TRACK_SRC(s_src));
    if (ok) {
        int64_t total = s_trk_total;
        int64_t done = s_trk_done;
        uint64_t us = s_trk_us;
        pos = (int)(us / 1000ull);
        if (total > 0) {
            if (done > total) {
                done = total;
            }
            pm = (int)(done * 1000 / total);
            /* time per byte so far x all bytes; exact for CBR, the average for VBR */
            if (done >= 16 * 1024 && us >= 1000000ull) {
                dur = (int)((double)us / 1000.0 * (double)total / (double)done);
            }
        }
    }
    if (pos_ms) {
        *pos_ms = pos;
    }
    if (dur_ms) {
        *dur_ms = dur;
    }
    if (permille) {
        *permille = pm;
    }
    return ok;
}

const char *player_debug(void)
{
    unsigned q = s_play_q ? (unsigned)uxQueueMessagesWaiting(s_play_q) : 0;
    int br = s_br_bps >= 8000 ? s_br_bps : 128000;
    int sec10 = (int)((int64_t)__atomic_load_n(&s_buf_bytes, __ATOMIC_RELAXED) * 80 / br);
    snprintf(s_dbg, sizeof(s_dbg),
             "q=%u buf=%d.%ds in=%d/%dk empty=%d lack=%d fail=%d i2s=%d rebuf=%d lvl=%d net=%s rc=%d http=%d", q,
             sec10 / 10, sec10 % 10, s_in_kbps, s_br_bps / 1000, s_stat_ogg_empty, s_stat_flac_lack,
             s_stat_flac_fail, s_stat_i2s_drop, s_stat_rebuf, s_rebuf_level, s_net_state, s_net_reconnects,
             s_net_last_http);
    return s_dbg;
}

bool player_play_chime(const char *path)
{
    char vfs[384];
    if (!path || !path[0]) {
        return false;
    }
    if (strncmp(path, "sd:", 3) == 0) {
        sd_vfs_from_card(path + 3, vfs, sizeof(vfs));
    } else if (path[0] == '/') {
        strlcpy(vfs, path, sizeof(vfs));
    } else {
        snprintf(vfs, sizeof(vfs), "%s/%s", SD_MOUNT, path);
    }
    FILE *f = fopen(vfs, "rb");
    if (!f) {
        return false;
    }
    fclose(f);

    if (s_chime_saved_vol < 0) {
        s_chime_saved_vol = s_vol_pct;
    }
    s_chime_resume_url[0] = 0;
    if (fm_is_on()) {
        s_chime_resume = SRC_FM;
        s_chime_resume_on = 1;
    } else if (bt_is_on()) {
        s_chime_resume = SRC_BT;
        s_chime_resume_on = 1;
    } else {
        s_chime_resume = s_src;
        s_chime_resume_on = s_playing && !s_main_paused;
        if (s_playing && s_url[0]) {
            strlcpy(s_chime_resume_url, s_url, sizeof(s_chime_resume_url));
        }
    }
    fm_exclusive_leaving();
    bt_link_exclusive_leaving();
    player_i2s_claim();
    s_chime_done = 0;
    s_chime = 1;
    s_abort = 1;
    s_main_paused = 0;
    s_gen++;
    s_chime_gen = s_gen;
    s_playing = 1;
    int chime_vol = s_chime_vol_cfg > 0 ? s_chime_vol_cfg : s_chime_saved_vol + 18;
    if (chime_vol > 100) {
        chime_vol = 100;
    }
    vol_apply(chime_vol);
    if (strncmp(vfs, SD_MOUNT, strlen(SD_MOUNT)) == 0) {
        snprintf(s_url, sizeof(s_url), "sd:%s", vfs + strlen(SD_MOUNT));
    } else {
        snprintf(s_url, sizeof(s_url), "sd:%s", vfs);
    }
    ESP_LOGI(TAG, "hourly chime %s", s_url);
    if (s_fetch) {
        xTaskNotifyGive(s_fetch);
    }
    return true;
}

bool player_play_hour_chime(int hour)
{
    char card[160];
    if (hour < 0 || hour > 23) {
        return false;
    }
    if (!sd_find_mayak(hour, card, sizeof(card))) {
        return false;
    }
    char vfs[192];
    sd_vfs_from_card(card, vfs, sizeof(vfs));
    return player_play_chime(vfs);
}

void player_set_chime_vol(int pct)
{
    if (pct <= 0) {
        pct = 0;
    } else if (pct < 5) {
        pct = 5;
    } else if (pct > 100) {
        pct = 100;
    }
    s_chime_vol_cfg = pct;
}

int player_chime_vol(void)
{
    return s_chime_vol_cfg;
}

bool player_http_lock_timeout(int ms)
{
    if (!s_http_mu) {
        return false;
    }
    TickType_t ticks = (ms < 0) ? portMAX_DELAY : pdMS_TO_TICKS(ms);
    return http_lock_take(ticks);
}

void player_http_unlock(void)
{
    if (s_http_mu) {
        http_lock_give();
    }
}

static bool load_hello_file(const char *path, uint8_t **buf, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    bool ok = false;
    if (fseek(f, 0, SEEK_END) == 0) {
        long sz = ftell(f);
        rewind(f);
        if (sz > 200 && sz < 400000) {
            uint8_t *p = heap_caps_malloc((size_t)sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (p && fread(p, 1, (size_t)sz, f) == (size_t)sz) {
                *buf = p;
                *len = (size_t)sz;
                ok = true;
                ESP_LOGI(TAG, "Boot hello: %s %ld bytes", path, sz);
            } else {
                free(p);
            }
        }
    }
    fclose(f);
    return ok;
}

static bool load_hello(uint8_t **buf, size_t *len)
{
    static const char *paths[] = {
        "/spiffs/hello.mp3", "/sd/hello.mp3", "/sd/music/hello.mp3",
        "/spiffs/hello.wav", "/sd/hello.wav", "/sd/music/hello.wav",
    };
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        if (load_hello_file(paths[i], buf, len)) {
            return true;
        }
    }
    const nr_clip_t *c = clip_get(CLIP_HELLO_MP3);
    size_t n = (size_t)(c->end - c->start);
    const uint8_t *src = c->start;
    const char *tag = g_kit.lang_en ? "embedded EN hello.mp3" : "embedded RU hello.mp3";
    if (n < 200) {
        c = clip_get(CLIP_HELLO_WAV);
        n = (size_t)(c->end - c->start);
        src = c->start;
        tag = g_kit.lang_en ? "embedded EN hello.wav" : "embedded RU hello.wav";
    }
    if (n < 200) {
        return false;
    }
    uint8_t *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) {
        return false;
    }
    memcpy(p, src, n);
    *buf = p;
    *len = n;
    ESP_LOGI(TAG, "Boot hello: %s %u bytes", tag, (unsigned)n);
    return true;
}

void player_play_hello(void)
{
    for (int i = 0; i < 80 && !s_play_ready; i++) {
        vTaskDelay(pdMS_TO_TICKS(25));
    }
    if (!s_play_ready || !s_play_q) {
        ESP_LOGW(TAG, "Boot hello: player not ready");
        return;
    }

    uint8_t *buf = NULL;
    size_t len = 0;
    if (!load_hello(&buf, &len)) {
        ESP_LOGI(TAG, "Boot hello: no hello.wav");
        return;
    }

    int kind = sniff_kind(buf, len);
    if (kind < 0) {
        kind = KIND_WAV;
    }

    ESP_LOGI(TAG, "Boot hello: play through before WiFi kind=%d", kind);
    s_hello = 1;
    s_abort = 0;
    s_file_played = 0;
    s_playing = 1;
    uint32_t gen = s_gen;

    hls_buf_t *seg = calloc(1, sizeof(*seg));
    if (!seg) {
        heap_caps_free(buf);
        s_playing = 0;
        s_hello = 0;
        return;
    }
    seg->buf = buf;
    seg->len = len;
    seg->kind = kind;
    seg->fresh = 1;
    if (!q_push(seg, gen)) {
        s_playing = 0;
        s_hello = 0;
        return;
    }
    q_push_eos(gen, kind);

    TickType_t t0 = xTaskGetTickCount();
    while (!s_file_played && !s_abort && gen == s_gen &&
           (xTaskGetTickCount() - t0) < pdMS_TO_TICKS(12000)) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    s_playing = 0;
    vTaskDelay(pdMS_TO_TICKS(200));
    s_hello = 0;
    ESP_LOGI(TAG, "Boot hello done played=%d", s_file_played);
}

static void player_net_mark_online(void)
{
    s_had_wan = 1;
}

static bool load_embed(const uint8_t *start, const uint8_t *end, uint8_t **buf, size_t *len)
{
    size_t n = (size_t)(end - start);
    if (n < 200) {
        return false;
    }
    uint8_t *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) {
        return false;
    }
    memcpy(p, start, n);
    *buf = p;
    *len = n;
    return true;
}

static bool load_net_clip(int up, uint8_t **buf, size_t *len)
{
    /* WAV only: the clip is played straight to I2S by play_wav_direct(), which cannot
     * decode MP3. data/ also holds net_*.mp3, and since the .mp3 was tried first every
     * announcement ended as "bad wav" - silence. */
    static const char *lost_paths[] = {
        "/spiffs/net_lost.wav", "/sd/net_lost.wav", "/sd/music/net_lost.wav", NULL,
    };
    static const char *ok_paths[] = {
        "/spiffs/net_ok.wav", "/sd/net_ok.wav", "/sd/music/net_ok.wav", NULL,
    };
    const char **paths = up ? ok_paths : lost_paths;
    for (int i = 0; paths[i]; i++) {
        if (load_hello_file(paths[i], buf, len)) {
            if (*len >= 12 && !memcmp(*buf, "RIFF", 4) && !memcmp(*buf + 8, "WAVE", 4)) {
                return true;
            }
            ESP_LOGW(TAG, "net voice: %s is not a WAV, skipped", paths[i]);
            heap_caps_free(*buf);
            *buf = NULL;
            *len = 0;
        }
    }
    const nr_clip_t *c = clip_get(up ? CLIP_NET_OK : CLIP_NET_LOST);
    return load_embed(c->start, c->end, buf, len);
}

static int wav_chunk(const uint8_t *p, size_t n, const char *id, size_t *off, size_t *sz)
{
    size_t i = 12;
    while (i + 8 <= n) {
        uint32_t csz = (uint32_t)p[i + 4] | ((uint32_t)p[i + 5] << 8) |
                       ((uint32_t)p[i + 6] << 16) | ((uint32_t)p[i + 7] << 24);
        if (!memcmp(p + i, id, 4)) {
            *off = i + 8;
            *sz = csz;
            return 1;
        }
        i += 8 + csz + (csz & 1u);
    }
    return 0;
}

/* Speak through I2S now — not the stream queue (that path stayed silent). */
static bool play_wav_direct(uint8_t *wav, size_t n)
{
    size_t foff = 0, fsz = 0, doff = 0, dsz = 0;
    if (!wav || n < 44 || memcmp(wav, "RIFF", 4) || memcmp(wav + 8, "WAVE", 4) ||
        !wav_chunk(wav, n, "fmt ", &foff, &fsz) || fsz < 16 ||
        !wav_chunk(wav, n, "data", &doff, &dsz)) {
        ESP_LOGW(TAG, "net voice: bad wav n=%u", (unsigned)n);
        heap_caps_free(wav);
        return false;
    }
    uint16_t fmt = (uint16_t)(wav[foff] | (wav[foff + 1] << 8));
    uint16_t ch = (uint16_t)(wav[foff + 2] | (wav[foff + 3] << 8));
    uint32_t rate = (uint32_t)wav[foff + 4] | ((uint32_t)wav[foff + 5] << 8) |
                    ((uint32_t)wav[foff + 6] << 16) | ((uint32_t)wav[foff + 7] << 24);
    uint16_t bits = (uint16_t)(wav[foff + 14] | (wav[foff + 15] << 8));
    if ((fmt != 1 && fmt != 0xFFFE) || bits != 16 || ch < 1 || !rate || doff + dsz > n) {
        ESP_LOGW(TAG, "net voice: wav fmt=%u ch=%u bits=%u rate=%lu", fmt, ch, bits,
                 (unsigned long)rate);
        heap_caps_free(wav);
        return false;
    }
    const int16_t *src = (const int16_t *)(wav + doff);
    int src_frames = (int)(dsz / (2u * ch));
    uint32_t dst_rate = s_i2s_rate ? s_i2s_rate : 44100;
    player_i2s_claim();
    ESP_LOGI(TAG, "net voice pcm %d frames %lu Hz -> %lu", src_frames, (unsigned long)rate,
             (unsigned long)dst_rate);
    out_lock();
    i2s_open_locked(dst_rate, 2);
    int16_t stereo[512];
    int out_n = 0;
    uint32_t acc = 0;
    for (int i = 0; i < src_frames; i++) {
        int16_t l = src[i * ch];
        int16_t r = (ch >= 2) ? src[i * ch + 1] : l;
        acc += dst_rate;
        while (acc >= rate) {
            acc -= rate;
            stereo[out_n * 2] = l;
            stereo[out_n * 2 + 1] = r;
            out_n++;
            if (out_n == 256) {
                pcm_write_locked(stereo, 256, 2);
                out_n = 0;
            }
        }
    }
    if (out_n > 0) {
        pcm_write_locked(stereo, out_n, 2);
    }
    out_unlock();
    heap_caps_free(wav);
    return true;
}

static void player_net_announce(int up, int force)
{
    if (wifi_setup_mode()) {
        ESP_LOGI(TAG, "net voice skip: AP");
        return;
    }
    if (s_chime || s_net_busy) {
        ESP_LOGI(TAG, "net voice skip: busy");
        return;
    }
    if (up) {
        s_had_wan = 1;
        if (s_net_said == 2) {
            return;
        }
        if (s_net_said != 1 && !force) {
            return;
        }
    } else {
        if (s_net_said == 1) {
            return;
        }
        if (!s_had_wan && !force) {
            ESP_LOGI(TAG, "net voice skip: never online");
            return;
        }
    }
    uint8_t *buf = NULL;
    size_t len = 0;
    if (!load_net_clip(up, &buf, &len)) {
        ESP_LOGW(TAG, "net voice: no clip");
        return;
    }
    s_net_busy = 1;
    int fm = fm_is_on() ? 1 : 0;
    if (fm) {
        fm_set_volume(0);
    }
    ESP_LOGI(TAG, "net voice %s %u bytes", up ? "online" : "lost", (unsigned)len);
    bool played = play_wav_direct(buf, len);
    if (fm) {
        fm_set_volume(s_vol_pct);
    }
    if (played) {
        s_net_said = up ? 2 : 1;  /* only a clip that really sounded counts as said */
    }
    s_net_busy = 0;
}

static bool load_doorbell(uint8_t **buf, size_t *len)
{
    static const char *paths[] = {
        "/spiffs/doorbell.wav", "/sd/doorbell.wav", "/sd/music/doorbell.wav", NULL,
    };
    for (int i = 0; paths[i]; i++) {
        if (load_hello_file(paths[i], buf, len)) {
            if (*len >= 12 && !memcmp(*buf, "RIFF", 4) && !memcmp(*buf + 8, "WAVE", 4)) {
                return true;
            }
            heap_caps_free(*buf);
            *buf = NULL;
            *len = 0;
        }
    }
    const nr_clip_t *c = clip_get(CLIP_DOORBELL);
    return load_embed(c->start, c->end, buf, len);
}

static void doorbell_task(void *arg)
{
    (void)arg;
    uint8_t *buf = NULL;
    size_t len = 0;
    if (s_chime || s_net_busy) {
        vTaskDelete(NULL);
        return;
    }
    if (!load_doorbell(&buf, &len)) {
        ESP_LOGW(TAG, "doorbell: no clip");
        vTaskDelete(NULL);
        return;
    }
    s_net_busy = 1;
    int fm = fm_is_on() ? 1 : 0;
    if (fm) {
        fm_set_volume(0);
    }
    ESP_LOGI(TAG, "doorbell %u bytes", (unsigned)len);
    (void)play_wav_direct(buf, len);
    if (fm) {
        fm_set_volume(s_vol_pct);
    }
    s_net_busy = 0;
    vTaskDelete(NULL);
}

void player_play_doorbell(void)
{
    static TickType_t last;
    TickType_t now = xTaskGetTickCount();
    if (last && (now - last) < pdMS_TO_TICKS(4000)) {
        ESP_LOGI(TAG, "doorbell debounce");
        return;
    }
    last = now;
    if (xTaskCreate(doorbell_task, "doorbell", 4096, NULL, 5, NULL) != pdPASS) {
        ESP_LOGW(TAG, "doorbell: no task");
    }
}

/* ---- internet lost -> SD/USB music, internet back -> the radio station again ----
 * Only when internet radio was on (playing or waiting for the network). If the user picks
 * anything else meanwhile (stop, FM, BT, another station), nothing is switched back. */
static int s_fb_active;
static char s_fb_url[384];
static int s_fb_sd_next;  /* SD/USB file to start from next time (keeps going round) */

static void net_fallback_lost(void)
{
    if (s_fb_active || s_src != SRC_STREAM || s_abort) {
        return;  /* radio was not on, or already switched */
    }
    const char *url = stations_url(s_idx);
    if (!url || !url[0] || strncmp(url, "sd:", 3) == 0) {
        return;
    }
    int n = nr_svc_on(SRC_SD) ? sd_file_count() : 0;
    if (n <= 0) {
        ESP_LOGI(TAG, "net fallback: no SD/USB music, radio waits for the internet");
        return;  /* stream_wait_net() keeps waiting and resumes by itself */
    }
    strlcpy(s_fb_url, url, sizeof(s_fb_url));
    int i = s_fb_sd_next % n;
    s_fb_sd_next = i + 1;
    s_fb_active = 1;
    ESP_LOGI(TAG, "net fallback: internet lost, playing SD/USB file %d of %d", i + 1, n);
    player_play_sd(i);
}

/* the user changed the source while we were on SD/USB: forget the way back */
static void net_fallback_check_user(void)
{
    if (s_fb_active && s_src != SRC_SD && !usb_play_active()) {
        ESP_LOGI(TAG, "net fallback: source changed by the user, no auto return");
        s_fb_active = 0;
    }
}

static void net_fallback_back(void)
{
    net_fallback_check_user();
    if (!s_fb_active) {
        return;
    }
    s_fb_active = 0;
    int n = stations_count();
    for (int i = 0; i < n; i++) {
        const char *u = stations_url(i);
        if (u && strcmp(u, s_fb_url) == 0) {
            ESP_LOGI(TAG, "net fallback: internet back, station %d again", i);
            play_index(i, true); /* it played before: the alarm may have started it */
            return;
        }
    }
    ESP_LOGW(TAG, "net fallback: station is gone from the list, staying on SD/USB");
}

static void net_voice_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(2000));
    for (;;) {
        /* Wi-Fi switched off for FM on purpose: nothing was lost, say nothing */
        if (wifi_setup_mode() || wifi_sta_user_off()) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        /* A short WiFi drop (router kicks the station, roaming, a missed beacon) usually
         * reconnects in 1-3 s and the stream buffer rides over it. Only a link that stays
         * down for 6 s is "internet lost" - before, any single disconnect event said it. */
        static TickType_t sta_down_t0;
        (void)wifi_sta_drop();
        if (!wifi_sta_ready()) {
            TickType_t now = xTaskGetTickCount();
            if (!sta_down_t0) {
                sta_down_t0 = now;
            }
            if (s_had_wan && (now - sta_down_t0) >= pdMS_TO_TICKS(6000)) {
                player_net_announce(0, 1);
                net_fallback_lost();
            }
            vTaskDelay(pdMS_TO_TICKS(250));
            continue;
        }
        sta_down_t0 = 0;
        static TickType_t wan_fail_t0;
        /* stream bytes arrived just now: the internet works, the probe would only add
         * load and could miss under it */
        int wan = net_rx_recent(4000) || wifi_internet_probe_ms(1000);
        if (wan) {
            wan_fail_t0 = 0;
            player_net_mark_online();
            player_net_announce(1, 0);
            net_fallback_back();
            vTaskDelay(pdMS_TO_TICKS(2000));
        } else if (s_had_wan) {
            /* WiFi up but no internet: say it only after probes and the stream have both
             * been silent for 6 s, not after ~1 s of slow probes */
            TickType_t now = xTaskGetTickCount();
            if (!wan_fail_t0) {
                wan_fail_t0 = now;
            }
            if ((now - wan_fail_t0) >= pdMS_TO_TICKS(6000)) {
                ESP_LOGW(TAG, "no internet for %d ms (WiFi up, rssi %d)",
                         (int)((now - wan_fail_t0) * portTICK_PERIOD_MS), wifi_sta_rssi());
                player_net_announce(0, 1);
                net_fallback_lost();
            }
            net_fallback_check_user();
            vTaskDelay(pdMS_TO_TICKS(700));
        } else {
            vTaskDelay(pdMS_TO_TICKS(800));
        }
    }
}

esp_err_t player_start(void)
{
    /* "esp_tls_conn_read error, errno=11" / "esp_transport_read returned:0 and errno:11" is
     * just a TLS record still arriving on HTTPS streams: it flooded the log. Real stream
     * problems are logged by the player itself (stalled / ended / HTTP error). */
    esp_log_level_set("transport_base", ESP_LOG_NONE);
    esp_log_level_set("HTTP_CLIENT", ESP_LOG_ERROR);
    vol_load();
    runtime_load();
    s_http_mu = xSemaphoreCreateBinary();  /* no priority inheritance: see http_lock_take() */
    if (s_http_mu) {
        xSemaphoreGive(s_http_mu);
    }
    s_play_q = xQueueCreate(24, sizeof(hls_buf_t *));
    if (!s_http_mu || !s_play_q) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(persist_task, "play_nvs", 3072, NULL, 2, &s_persist_task) != pdPASS) {
        ESP_LOGW(TAG, "playback persistence task unavailable");
        s_persist_task = NULL;
    }
    /* Internal DRAM is gone by boot — lwIP getaddrinfo then fails with thread_sem_init OOM. */
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(
        play_task, "play", 24576, NULL, NR_PRIO_AUDIO, NULL, NR_CORE_AUDIO,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        ok = xTaskCreatePinnedToCore(play_task, "play", 12288, NULL, NR_PRIO_AUDIO, NULL, NR_CORE_AUDIO);
    }
    if (ok != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ok = xTaskCreatePinnedToCoreWithCaps(
        fetch_task, "hls", 20480, NULL, NR_PRIO_NET, &s_fetch, NR_CORE_NET,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        ok = xTaskCreatePinnedToCore(fetch_task, "hls", 16384, NULL, NR_PRIO_NET, &s_fetch, NR_CORE_NET);
    }
    if (ok != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    if (usb_play_init() != ESP_OK) {
        ESP_LOGW(TAG, "usb player unavailable");
    }
    if (xTaskCreate(net_voice_task, "netvoice", 5120, NULL, 3, NULL) != pdPASS) {
        ESP_LOGW(TAG, "net voice task unavailable");
    }
    return ESP_OK;
}

/* public entry points: routing changes run under the audio output lock */
void player_i2s_claim(void)
{
    out_lock();
    i2s_claim_locked();
    out_unlock();
}

bool player_i2s_set_external(bool external)
{
    out_lock();
    bool r = i2s_set_external_locked(external);
    out_unlock();
    return r;
}
