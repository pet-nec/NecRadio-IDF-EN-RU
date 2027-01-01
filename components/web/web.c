#include "esp_memory_utils.h"
#include "crash_note.h"
#include "web.h"

#include "app_cores.h"
#include "app_features.h"
#include "board.h"
#include "btlink.h"
#include "dlna.h"
#include "fm.h"
#include "hwextra.h"
#include "clock.h"
#include "display.h"
#include "encoder.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "logo.h"
#include "player.h"
#include "radiobrowser.h"
#include "sdcard.h"
#include "settings.h"
#include "stations.h"
#include "touch.h"
#include "ui.h"
#include "wallpaper.h"
#include "wifi_sta.h"
#include "weather.h"
#include "mqttlink.h"
#include "nr_svc.h"
#include "yamusic.h"
#include "audius.h"
#include "jamendo.h"
#include "netupd.h"
#include "mdns_lite.h"
#include "nvs.h"
#include "esp_ota_ops.h"
#include "esp_app_format.h"

#include "lwip/sockets.h"
#include "nr_lang.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *TAG = "web";

extern const char MAIN_HTML[];
extern const char SETUP_HTML_EN[];
extern const char SETUP_HTML_RU[];
extern const char FAVICON_SVG[];
extern const uint8_t webbg_jpg_start[] asm("_binary_webbg_jpg_start");
extern const uint8_t webbg_jpg_end[] asm("_binary_webbg_jpg_end");
/* both web pages are embedded (data/main.html.gz = Russian, data/main_en.html.gz =
 * English); the kit language (g_kit.lang_en, NVS on universal update bins) picks one */
extern const uint8_t main_ru_gz_start[] asm("_binary_main_html_gz_start");
extern const uint8_t main_ru_gz_end[] asm("_binary_main_html_gz_end");
extern const uint8_t main_en_gz_start[] asm("_binary_main_en_html_gz_start");
extern const uint8_t main_en_gz_end[] asm("_binary_main_en_html_gz_end");
#define main_html_gz_start (g_kit.lang_en ? main_en_gz_start : main_ru_gz_start)
#define main_html_gz_end (g_kit.lang_en ? main_en_gz_end : main_ru_gz_end)

static httpd_handle_t s_httpd;
static bool s_setup_mode;
static uint8_t *s_bg_ram;
static size_t s_bg_len;
static const char *s_bg_type = "image/jpeg";
#define WEB_BG_MAX (180 * 1024)
static uint8_t *s_page_ram;
static size_t s_page_len;

static int clampi(int v, int lo, int hi)
{
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

static void url_decode(char *s)
{
    char *w = s;
    for (char *r = s; *r; r++) {
        if (*r == '+') {
            *w++ = ' ';
        } else if (*r == '%' && isxdigit((unsigned char)r[1]) && isxdigit((unsigned char)r[2])) {
            char hex[3] = {r[1], r[2], 0};
            *w++ = (char)strtol(hex, NULL, 16);
            r += 2;
        } else {
            *w++ = *r;
        }
    }
    *w = 0;
}

static bool query_get(httpd_req_t *req, const char *key, char *out, size_t n)
{
    if (!out || n == 0) {
        return false;
    }
    out[0] = 0;
    size_t qlen = httpd_req_get_url_query_len(req) + 1;
    if (qlen <= 1) {
        return false;
    }
    char *q = malloc(qlen);
    if (!q) {
        return false;
    }
    bool ok = false;
    if (httpd_req_get_url_query_str(req, q, qlen) == ESP_OK) {
        // value can be as long as the whole query (long stream + logo URLs): a fixed
        // 512-byte buffer made such values "missing"
        char *val = malloc(qlen);
        if (val && httpd_query_key_value(q, key, val, qlen) == ESP_OK) {
            url_decode(val);
            strlcpy(out, val, n);
            ok = true;
        }
        free(val);
    }
    free(q);
    return ok;
}

static int query_int(httpd_req_t *req, const char *key, int def)
{
    char v[32];
    if (!query_get(req, key, v, sizeof(v)) || !v[0]) {
        return def;
    }
    return atoi(v);
}

static esp_err_t send_chunks(httpd_req_t *req, const char *buf, size_t n);
/* send_sized() writes the status line itself, so httpd_resp_set_status() was lost and
 * every error went out as "200 OK" (OTA said "Update complete", chime test said ok).
 * All handlers run in the single httpd task: remember the status for this response. */
static const char *s_resp_status = NULL;
static void set_status(httpd_req_t *req, const char *status)
{
    s_resp_status = status;
    httpd_resp_set_status(req, status);
}

static esp_err_t send_sized(httpd_req_t *req, const char *type, const char *extra,
                            const char *body, size_t n);
static void tcp_nodelay(httpd_req_t *req);

/* Small replies (status, station list) go out with Content-Length.
 * Chunked encoding was leaving the last chunk unsent, so the browser waited forever. */
static esp_err_t send_text(httpd_req_t *req, const char *type, const char *body)
{
    httpd_resp_set_type(req, type);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (!body) {
        body = "";
    }
    size_t n = strlen(body);
    /* httpd_resp_send stalls for seconds while a stream holds the Wi-Fi task.
     * The direct chunked write used by the homepage stays under 100 ms. */
    return send_sized(req, type, NULL, body, n);
}

static esp_err_t send_ok(httpd_req_t *req)
{
    return send_text(req, "text/plain", "OK");
}

static void json_esc(const char *in, char *out, size_t n)
{
    size_t w = 0;
    if (!in) {
        out[0] = 0;
        return;
    }
    for (; *in && w + 2 < n; in++) {
        char c = *in;
        if (c == '"' || c == '\\') {
            if (w + 3 >= n) {
                break;
            }
            out[w++] = '\\';
            out[w++] = c;
        } else if ((unsigned char)c < 0x20) {
            continue;
        } else {
            out[w++] = c;
        }
    }
    out[w] = 0;
}

static void restart_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS((int)(intptr_t)arg));
    esp_restart();
}

static void schedule_restart(int ms)
{
    xTaskCreatePinnedToCore(restart_task, "rst", 2048, (void *)(intptr_t)ms, NR_PRIO_UI, NULL, NR_CORE_NET);
}

/* httpd stack and this buffer are internal DRAM. Wi-Fi DMA can transmit them.
 * One chunk is about one TCP segment so the station list is not dozens of writes. */
static char s_txram[1400];

/* httpd aborts the whole reply when send() returns EAGAIN once. The audio
 * TLS traffic fills the TCP window, so keep trying instead of dropping the page. */
static int web_send(httpd_handle_t hd, int fd, const char *buf, size_t len, int flags)
{
    (void)hd;
    size_t off = 0;
    int spins = 0;
    while (off < len) {
        int n = send(fd, buf + off, len - off, flags);
        if (n > 0) {
            off += (size_t)n;
            spins = 0;
            continue;
        }
        int err = errno;
        if (n == 0 || !(err == EAGAIN || err == EWOULDBLOCK || err == ENOMEM)) {
            ESP_LOGW(TAG, "send fail off=%u/%u errno=%d", (unsigned)off, (unsigned)len, err);
            errno = err;
            return -1;
        }
        if (++spins > 40) {
            ESP_LOGW(TAG, "send stalled %u/%u errno=%d", (unsigned)off, (unsigned)len, err);
            errno = err;
            return -1;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    return (int)off;
}

static void close_sock(int fd)
{
    if (fd >= 0 && s_httpd) {
        (void)httpd_sess_trigger_close(s_httpd, fd);
    }
    if (fd >= 0) {
        shutdown(fd, SHUT_RDWR);
    }
}

/* Blocking send() waits inside the TCP/IP task. Together with the audio
 * stream that fills the Wi-Fi TX queue, one browser (page + picture +
 * status at once) never returns and the only httpd task stays stuck. */
static int send_all_fd(int fd, const char *buf, size_t len)
{
    size_t off = 0;
    TickType_t t0 = xTaskGetTickCount();
    while (off < len) {
        int n = send(fd, buf + off, len - off, MSG_DONTWAIT);
        if (n > 0) {
            off += (size_t)n;
            continue;
        }
        int err = errno;
        if (n < 0 && (err == EAGAIN || err == EWOULDBLOCK || err == ENOMEM || err == ENOBUFS) &&
            (xTaskGetTickCount() - t0) < pdMS_TO_TICKS(1800)) {
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }
        ESP_LOGW(TAG, "send fail off=%u/%u errno=%d dma=%u free=%u",
                 (unsigned)off, (unsigned)len, err,
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        // abort (RST) instead of a graceful close: the FIN queued behind the unsent data
        // and the browser waited a minute for a page that never came
        struct linger lg = {.l_onoff = 1, .l_linger = 0};
        (void)setsockopt(fd, SOL_SOCKET, SO_LINGER, &lg, sizeof(lg));
        close_sock(fd);
        return -1;
    }
    return 0;
}

/* Content-Length via an internal bounce. A chunked page never sent the last
 * chunk, so the browser kept waiting. */
static esp_err_t send_sized(httpd_req_t *req, const char *type, const char *extra,
                            const char *body, size_t n)
{
    int fd = httpd_req_to_sockfd(req);
    if (fd < 0) {
        return ESP_FAIL;
    }
    int yes = 1;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(yes));
    int nb = 1;
    (void)lwip_ioctl(fd, FIONBIO, &nb);
    struct timeval tv = {.tv_sec = 0, .tv_usec = 50000};
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (!extra) {
        extra = "Cache-Control: no-store\r\n";
    }
    char hdr[300];
    const char *status = s_resp_status ? s_resp_status : "200 OK";
    s_resp_status = NULL;
    int hlen = snprintf(hdr, sizeof(hdr),
                        "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %u\r\n"
                        "%sConnection: close\r\n\r\n",
                        status, type, (unsigned)n, extra);
    if (hlen <= 0 || send_all_fd(fd, hdr, (size_t)hlen) != 0) {
        close_sock(fd);
        return ESP_FAIL;
    }
    while (n > 0) {
        size_t c = n > sizeof(s_txram) ? sizeof(s_txram) : n;
        memcpy(s_txram, body, c);
        if (send_all_fd(fd, s_txram, c) != 0) {
            close_sock(fd);
            return ESP_FAIL;
        }
        body += c;
        n -= c;
        if (n > 0) {
            vTaskDelay(pdMS_TO_TICKS(2));
        }
    }
    close_sock(fd);
    return ESP_OK;
}

static void tcp_nodelay(httpd_req_t *req)
{
    int fd = httpd_req_to_sockfd(req);
    if (fd < 0 || !s_httpd) {
        return;
    }
    struct timeval tv = {.tv_sec = 0, .tv_usec = 100000};
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    (void)httpd_sess_set_send_override(s_httpd, fd, web_send);
}

static esp_err_t send_chunks(httpd_req_t *req, const char *buf, size_t n)
{
    tcp_nodelay(req);
    while (n > 0) {
        size_t c = n > 512 ? 512 : n;
        memcpy(s_txram, buf, c);
        if (httpd_resp_send_chunk(req, s_txram, (ssize_t)c) != ESP_OK) {
            (void)httpd_resp_send_chunk(req, NULL, 0);
            return ESP_FAIL;
        }
        buf += c;
        n -= c;
    }
    return ESP_OK;
}

static esp_err_t handle_root(httpd_req_t *req)
{
    if (s_setup_mode) {
        return send_text(req, "text/html; charset=utf-8", g_kit.lang_en ? SETUP_HTML_EN : SETUP_HTML_RU);
    }
    const char *body = s_page_ram ? (const char *)s_page_ram : (const char *)main_html_gz_start;
    size_t n = s_page_len ? s_page_len : (size_t)(main_html_gz_end - main_html_gz_start);
    return send_sized(req, "text/html; charset=utf-8",
                      "Content-Encoding: gzip\r\nCache-Control: public, max-age=120\r\n", body, n);
}

static esp_err_t handle_setup_save(httpd_req_t *req)
{
    if (req->content_len <= 0 || req->content_len >= 512) {
        set_status(req, "400 Bad Request");
        return send_text(req, "text/plain", TR("Неверная форма", "Invalid form"));
    }
    char form[512];
    int got = 0;
    while (got < req->content_len) {
        int r = httpd_req_recv(req, form + got, (size_t)(req->content_len - got));
        if (r <= 0) {
            set_status(req, "400 Bad Request");
            return send_text(req, "text/plain", TR("Неполная форма", "Incomplete form"));
        }
        got += r;
    }
    form[got] = 0;
    // read the URL-ENCODED values first (up to 3x longer: %D0%9F...), then decode and
    // check the real length. Reading straight into ssid[33]/pass[65] cut long passwords
    // with special chars (wrong password saved) and Cyrillic SSIDs ("SSID required").
    char raw_ssid[200] = {0};
    char raw_pass[400] = {0};
    if (httpd_query_key_value(form, "ssid", raw_ssid, sizeof(raw_ssid)) != ESP_OK || !raw_ssid[0]) {
        set_status(req, "400 Bad Request");
        return send_text(req, "text/plain", TR("Нужен SSID", "SSID required"));
    }
    (void)httpd_query_key_value(form, "pass", raw_pass, sizeof(raw_pass));
    url_decode(raw_ssid);
    url_decode(raw_pass);
    if (strlen(raw_ssid) > 32 || strlen(raw_pass) > 63) {
        set_status(req, "400 Bad Request");
        return send_text(req, "text/plain", TR("SSID до 32 байт, пароль до 63", "SSID max 32 bytes, password max 63"));
    }
    char ssid[33] = {0};
    char pass[65] = {0};
    strlcpy(ssid, raw_ssid, sizeof(ssid));
    strlcpy(pass, raw_pass, sizeof(pass));
    esp_err_t err = wifi_sta_save(ssid, pass);
    if (err != ESP_OK) {
        set_status(req, "500 Internal Server Error");
        return send_text(req, "text/plain", esp_err_to_name(err));
    }
    esp_err_t sent = send_text(req, "text/html; charset=utf-8",
                               TR("<!doctype html><meta charset=utf-8><h2>WiFi сохранён</h2>"
                                  "<p>NecRadio перезагружается...</p>",
                                  "<!doctype html><meta charset=utf-8><h2>WiFi saved</h2>"
                                  "<p>NecRadio is rebooting...</p>"));
    schedule_restart(1200);
    return sent;
}

static esp_err_t handle_favicon(httpd_req_t *req)
{
    return send_sized(req, "image/svg+xml", "Cache-Control: public, max-age=86400\r\n",
                      FAVICON_SVG, strlen(FAVICON_SVG));
}

static bool web_bg_kind(const uint8_t *p, size_t n, const char **type)
{
    if (n >= 3 && p[0] == 0xFF && p[1] == 0xD8 && p[2] == 0xFF) {
        *type = "image/jpeg";
        return true;
    }
    if (n >= 8 && p[0] == 0x89 && p[1] == 'P' && p[2] == 'N' && p[3] == 'G') {
        *type = "image/png";
        return true;
    }
    return false;
}

static void web_bg_use(uint8_t *data, size_t n, const char *type)
{
    uint8_t *old = s_bg_ram;
    s_bg_ram = data;
    s_bg_len = n;
    s_bg_type = type ? type : "image/jpeg";
    if (old && old != data) {
        free(old);
    }
}

static bool web_bg_from_embedded(void)
{
    size_t n = (size_t)(webbg_jpg_end - webbg_jpg_start);
    uint8_t *buf = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        s_bg_ram = NULL;
        s_bg_len = 0;
        s_bg_type = "image/jpeg";
        return false;
    }
    memcpy(buf, webbg_jpg_start, n);
    web_bg_use(buf, n, "image/jpeg");
    return true;
}

/* Custom picture lives on the userdata partition so a later firmware flash keeps it. */
static const char *web_bg_dir(void)
{
    struct stat st;
    if (stat("/user", &st) == 0) {
        return "/user";
    }
    return "/spiffs";
}

static void web_bg_paths(char *img, size_t ni, char *tmp, size_t nt)
{
    const char *dir = web_bg_dir();
    snprintf(img, ni, "%s/webbg.img", dir);
    snprintf(tmp, nt, "%s/webbg.tmp", dir);
}

static bool web_bg_from_file(void)
{
    char path[40];
    char tmp[40];
    web_bg_paths(path, sizeof(path), tmp, sizeof(tmp));
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return false;
    }
    long n = ftell(f);
    if (n < 32 || n > WEB_BG_MAX || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return false;
    }
    uint8_t *buf = heap_caps_malloc((size_t)n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        fclose(f);
        return false;
    }
    fclose(f);
    const char *type = NULL;
    if (!web_bg_kind(buf, (size_t)n, &type)) {
        free(buf);
        return false;
    }
    web_bg_use(buf, (size_t)n, type);
    return true;
}

static esp_err_t handle_webbg(httpd_req_t *req)
{
    if (s_bg_ram && s_bg_len) {
        return send_sized(req, s_bg_type, "Cache-Control: no-cache\r\n",
                          (const char *)s_bg_ram, s_bg_len);
    }
    size_t n = (size_t)(webbg_jpg_end - webbg_jpg_start);
    return send_sized(req, "image/jpeg", "Cache-Control: no-cache\r\n",
                      (const char *)webbg_jpg_start, n);
}

static esp_err_t handle_status(httpd_req_t *req)
{
    settings_t *st = settings_get();
    int idx = player_index();
    char ip[24] = {0};
    char ssid[40] = {0};
    char name_esc[128];
    char logo_esc[280];
    wifi_sta_ip(ip, sizeof(ip));
    wifi_sta_ssid(ssid, sizeof(ssid));
    json_esc(stations_name(idx), name_esc, sizeof(name_esc));
    json_esc(logo_url(), logo_esc, sizeof(logo_esc));
    char ssid_esc[80];
    json_esc(ssid, ssid_esc, sizeof(ssid_esc));
    char tbuf[16];
    char dbuf[16];
    char tz_esc[64];
    clock_format_time(tbuf, sizeof(tbuf));
    clock_format_date(dbuf, sizeof(dbuf));
    json_esc(clock_tz_name(), tz_esc, sizeof(tz_esc));

    char title_esc[128];
    char artist_esc[128];
    char phone_esc[80];
    char btst_esc[40];
    json_esc(player_source() == SRC_BT ? bt_title() : player_title(), title_esc, sizeof(title_esc));
    json_esc(player_source() == SRC_BT ? bt_artist() : player_artist(), artist_esc, sizeof(artist_esc));
    json_esc(bt_phone(), phone_esc, sizeof(phone_esc));
    json_esc(bt_status_text(), btst_esc, sizeof(btst_esc));
    char fmfreq[16];
    char fmrds[24];
    char weather_esc[384];
    fm_freq_text(fmfreq, sizeof(fmfreq));
    json_esc(fm_rds(), fmrds, sizeof(fmrds));
    json_esc(weather_text(), weather_esc, sizeof(weather_esc));
    const char *codec = player_source() == SRC_FM ? "FM" :
                        (player_source() == SRC_BT ? "BT" :
                         (player_codec()[0] ? player_codec() : ""));
    char media[40];
    char media_esc[80];
    ui_media_label(media, sizeof(media), 0);
    json_esc(media, media_esc, sizeof(media_esc));
    char dbg_esc[256];
    json_esc(player_debug(), dbg_esc, sizeof(dbg_esc));
    /* track progress for the SD-USB / DLNA / Bluetooth tabs: ms, permille (-1 unknown) */
    int tpos = 0, tdur = 0, tpm = -1;
    if (player_source() == SRC_BT) {
        bt_track_pos(&tpos, &tdur);
        if (tdur > 0) {
            tpm = (int)((int64_t)tpos * 1000 / tdur);
        }
    } else {
        (void)player_track_pos(&tpos, &tdur, &tpm);
    }
    char *j = malloc(4096);
    if (!j) {
        return send_text(req, "application/json", "{}");
    }
    char crash_esc[520];
    json_esc(crash_note_text(), crash_esc, sizeof(crash_esc));
    snprintf(j, 4096,
             "{\"station\":\"%s\",\"playing\":%s,\"vol\":%d,\"buf\":%d,"
             "\"pos\":%d,\"dur\":%d,\"prog\":%d,\"ip\":\"%s\",\"title\":\"%s\","
             "\"artist\":\"%s\",\"codec\":\"%s\",\"media\":\"%s\",\"source\":\"%s\",\"fmEnabled\":%s,"
             "\"btEnabled\":%s,\"btPresent\":%s,\"btOn\":%s,\"btConnected\":%s,\"btPlaying\":%s,"
             "\"btPhone\":\"%s\",\"btTitle\":\"%s\",\"btArtist\":\"%s\",\"btStatus\":\"%s\","
             "\"fmPresent\":%s,\"fmOn\":%s,\"fmFreq\":\"%s\","
             "\"fmRds\":\"%s\",\"fmRssi\":%d,\"fmStereo\":%s,\"ssid\":\"%s\",\"rssi\":%d,"
             "\"time\":\"%s\",\"date\":\"%s\",\"tz\":\"%s\",\"debug\":\"%s\",\"lasthost\":\"\","
             "\"freeheap\":%u,\"freepsram\":%u,\"intFree\":%u,\"intMax\":%u,\"intMin\":%u,"
             "\"weatherText\":\"%s\",\"mqtt\":\"n/a\","
             "\"mqttErr\":\"\",\"logo\":\"%s\",\"alarmOn\":%s,\"alarmH\":%d,\"alarmM\":%d,"
             "\"alarmOffOn\":%s,\"alarmOffH\":%d,\"alarmOffM\":%d,\"saver\":%s,\"fw\":\"%s\","
             "\"sleep\":%d,\"crash\":\"%s\"}",
             name_esc,
             (player_is_playing() || bt_playing() || fm_is_on()) ? "true" : "false",
             player_volume(), player_buffer_percent(), tpos, tdur, tpm, ip, title_esc, artist_esc, codec, media_esc,
             player_source() == SRC_SD ? "sd" : (player_source() == SRC_DLNA ? "dlna" :
             player_source() == SRC_YANDEX ? "yandex" : player_source() == SRC_AUDIUS ? "audius" :
             player_source() == SRC_JAMENDO ? "jamendo" :
             (player_source() == SRC_FM ? "fm" : (player_source() == SRC_BT ? "bt" : "stream"))),
             KIT_FM ? "true" : "false", KIT_BT ? "true" : "false",
             bt_present() ? "true" : "false", bt_is_on() ? "true" : "false",
             bt_connected() ? "true" : "false", bt_playing() ? "true" : "false",
             phone_esc, title_esc, artist_esc, btst_esc,
             fm_present() ? "true" : "false", fm_is_on() ? "true" : "false", fmfreq, fmrds,
             fm_rssi(), fm_stereo() ? "true" : "false", ssid_esc,
             wifi_sta_rssi(), tbuf, dbuf, tz_esc, dbg_esc, (unsigned)esp_get_free_heap_size(),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL), weather_esc, logo_esc,
             st->alarm_on ? "true" : "false", st->alarm_h, st->alarm_m,
             st->alarm_off_on ? "true" : "false", st->alarm_off_h, st->alarm_off_m,
             ui_screensaver_on() ? "true" : "false", FW_VERSION, ui_sleep_left_s(), crash_esc);
    esp_err_t e = send_text(req, "application/json; charset=utf-8", j);
    free(j);
    return e;
}

/* names of the services in the web API, by nr_svc.h number */
static const char *const k_svc_name[NR_SVC_N] = {
    "stream", "sd", "fm", "bt", "dlna", "yandex", "audius", "jamendo", "mqtt"
};

/* number of a service, -1 = no such name */
static int svc_by_name(const char *name)
{
    for (int i = 0; i < NR_SVC_N; i++) {
        if (strcmp(name, k_svc_name[i]) == 0) {
            return i;
        }
    }
    return -1;
}

/* /api/features: modules chosen in the flasher (g_kit, so a universal update image reports
 * the kit stored in NVS) and "svc": the services switched on in the settings. The page
 * hides tabs and settings of everything that is false. */
static esp_err_t handle_features(httpd_req_t *req)
{
    char j[400];
    int k = snprintf(j, sizeof(j),
             "{\"fm\":%s,\"bt\":%s,\"sd\":%s,\"usb\":%s,\"ir\":%s,\"touch\":%s,\"enc\":%s,\"svc\":{",
             KIT_FM ? "true" : "false", KIT_BT ? "true" : "false",
             KIT_SD_USB ? "true" : "false", USB_HOST_ENABLED ? "true" : "false",
             KIT_IR ? "true" : "false", KIT_TOUCH ? "true" : "false",
             KIT_ENCODER ? "true" : "false");
    for (int i = 0; i < NR_SVC_N; i++) {
        k += snprintf(j + k, sizeof(j) - k, "%s\"%s\":%s", i ? "," : "", k_svc_name[i],
                      nr_svc_on(i) ? "true" : "false");
    }
    snprintf(j + k, sizeof(j) - k, "}}");
    return send_text(req, "application/json", j);
}

/* /api/svc?s=<service>&on=0|1: switch a service off / on, works at once; answers like
 * /api/features */
static esp_err_t handle_svc(httpd_req_t *req)
{
    char name[16] = {0};
    query_get(req, "s", name, sizeof(name));
    const int svc = svc_by_name(name);
    const int on = query_int(req, "on", -1);
    if (svc >= 0 && (on == 0 || on == 1) && nr_svc_on(svc) != (on == 1)) {
        if (on) {
            g_nr_svc_off &= ~(1u << svc);
        } else {
            g_nr_svc_off |= 1u << svc;
        }
        ESP_LOGI(TAG, "service %s %s", name, on ? "on" : "off");
        settings_save();
        if (svc == NR_SVC_MQTT) {
            mqtt_link_apply();
        } else {
            player_service_changed((play_source_t)svc);
        }
        ui_web_activity();
        ui_redraw();
    }
    return handle_features(req);
}

/* /api/heap: who uses internal RAM. Task stacks in internal RAM ("int":1) are the usual
 * suspects; hw = stack high-water mark (bytes never used). Also printed to the log. */
static esp_err_t handle_heap(httpd_req_t *req)
{
    char *j = heap_caps_malloc(6144, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!j) {
        return send_text(req, "application/json", "{}");
    }
    int w = snprintf(j, 6144,
                     "{\"intFree\":%u,\"intMax\":%u,\"intMin\":%u,\"dmaMax\":%u,\"psramFree\":%u,\"tasks\":[",
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    UBaseType_t cnt = uxTaskGetNumberOfTasks();
    TaskStatus_t *ts = heap_caps_malloc(sizeof(TaskStatus_t) * (cnt + 4), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ts) {
        UBaseType_t n = uxTaskGetSystemState(ts, cnt + 4, NULL);
        for (UBaseType_t i = 0; i < n && w > 0 && w < 6000; i++) {
            int in = !esp_ptr_external_ram(ts[i].pxStackBase);
            ESP_LOGI(TAG, "task %-16s prio %2u stack %s hw %u", ts[i].pcTaskName,
                     (unsigned)ts[i].uxCurrentPriority, in ? "INTERNAL" : "psram",
                     (unsigned)ts[i].usStackHighWaterMark);
            w += snprintf(j + w, 6144 - w, "%s{\"n\":\"%s\",\"int\":%d,\"hw\":%u}", i ? "," : "",
                          ts[i].pcTaskName, in, (unsigned)ts[i].usStackHighWaterMark);
        }
        free(ts);
    }
    if (w > 0 && w < 6140) {
        snprintf(j + w, 6144 - w, "]}");
    }
    esp_err_t e = send_text(req, "application/json", j);
    free(j);
    return e;
}

static esp_err_t handle_play(httpd_req_t *req)
{
    char idx[16];
    if (query_get(req, "idx", idx, sizeof(idx))) {
        player_play_index(atoi(idx));
    } else {
        player_play_index(stations_current());
    }
    ui_web_activity();
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_stop(httpd_req_t *req)
{
    player_stop();
    ui_web_activity();
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_wake(httpd_req_t *req)
{
    ui_web_activity();
    return send_ok(req);
}

static esp_err_t handle_srcpower(httpd_req_t *req)
{
    int on = query_int(req, "on", 1);
    char src[16] = {0};
    query_get(req, "src", src, sizeof(src));
    if (on && !nr_svc_on(svc_by_name(src))) {
        return send_ok(req); /* switched off in the settings */
    }
    if (!src[0] || strcmp(src, "any") == 0) {
        if (on) {
            if (!player_is_playing()) {
                player_source_power(player_source(), true);
            }
        } else {
            player_stop();
        }
    } else if (strcmp(src, "stream") == 0) {
        player_source_power(SRC_STREAM, on);
    } else if (strcmp(src, "sd") == 0) {
        player_source_power(SRC_SD, on);
    } else if (strcmp(src, "dlna") == 0) {
        if (on) {
            dlna_power(true);
            ui_enter_dlna();
        } else {
            dlna_power(false);
        }
    } else if (strcmp(src, "fm") == 0) {
        if (on) {
            fm_start();
            ui_enter_fm();
        } else {
            fm_stop();
        }
    } else if (strcmp(src, "bt") == 0) {
        if (on) {
            bt_link_start();
            ui_enter_bt();
        } else {
            bt_link_stop();
        }
    } else if (strcmp(src, "yandex") == 0) {
        player_source_power(SRC_YANDEX, on);
        if (on) {
            ui_enter_ya();
        }
    } else if (strcmp(src, "audius") == 0) {
        player_source_power(SRC_AUDIUS, on);
        if (on) {
            ui_enter_au();
        }
    } else if (strcmp(src, "jamendo") == 0) {
        player_source_power(SRC_JAMENDO, on);
        if (on) {
            ui_enter_ja();
        }
    }
    ui_web_activity();
    ui_redraw();
    return send_ok(req);
}

/* Yandex Music tab: /api/ya[?c=wave|pp|stop|next|prev|restart|like|login|cancel|logout]
 * [&i=<list index>][&token=...]; answers the state as JSON */
static esp_err_t handle_ya(httpd_req_t *req)
{
    char c[16];
    bool bad_token = false;
    if (query_get(req, "c", c, sizeof(c))) {
        if (!strcmp(c, "wave")) {
            ya_wave();
        } else if (!strcmp(c, "pp")) {
            ya_pp();
        } else if (!strcmp(c, "stop")) {
            ya_stop();
        } else if (!strcmp(c, "next")) {
            ya_next();
        } else if (!strcmp(c, "prev")) {
            ya_prev();
        } else if (!strcmp(c, "restart")) {
            ya_restart();
        } else if (!strcmp(c, "like")) {
            ya_like();
        } else if (!strcmp(c, "login")) {
            ya_login_start();
        } else if (!strcmp(c, "cancel")) {
            ya_login_cancel();
        } else if (!strcmp(c, "logout")) {
            ya_logout();
        }
        ui_web_activity();
        ui_redraw();
    }
    if (query_get(req, "i", c, sizeof(c))) {
        ya_play_at(atoi(c));
        ui_web_activity();
        ui_redraw();
    }
    char *tok = malloc(160);
    if (tok && query_get(req, "token", tok, 160)) {
        bad_token = !ya_set_token(tok);
    }
    if (tok) {
        memset(tok, 0, 160);
        free(tok);
    }
    const size_t cap = 16384; /* the track list */
    char *j = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!j) {
        return httpd_resp_send_500(req);
    }
    ya_status_json(j, cap - 20);
    if (bad_token) {
        size_t n = strlen(j);
        if (n > 2 && n < cap - 20) {
            strcpy(j + n - 1, ",\"badToken\":true}");
        }
    }
    esp_err_t e = send_text(req, "application/json", j);
    free(j);
    return e;
}

/* Audius tab: /api/au[?c=wave|fav|pp|stop|next|prev|restart|like][&g=<genre>][&q=<search>]
 * [&i=<queue index>][&host=<own API address, empty = automatic>]; answers the state as JSON */
static esp_err_t handle_au(httpd_req_t *req)
{
    char c[16];
    char *q = malloc(200);
    bool acted = false;
    bool bad_host = false;
    if (q && query_get(req, "host", q, 200)) {
        bad_host = !au_set_host(q);
        acted = true;
    } else if (query_get(req, "g", c, sizeof(c))) {
        au_set_genre(atoi(c));
        acted = true;
    } else if (q && query_get(req, "q", q, 200)) {
        au_search(q);
        acted = true;
    } else if (query_get(req, "i", c, sizeof(c))) {
        au_play_at(atoi(c));
        acted = true;
    } else if (query_get(req, "c", c, sizeof(c))) {
        acted = true;
        if (!strcmp(c, "wave")) {
            au_wave();
        } else if (!strcmp(c, "fav")) {
            au_favs();
        } else if (!strcmp(c, "pp")) {
            au_pp();
        } else if (!strcmp(c, "stop")) {
            au_stop();
        } else if (!strcmp(c, "next")) {
            au_next();
        } else if (!strcmp(c, "prev")) {
            au_prev();
        } else if (!strcmp(c, "restart")) {
            au_restart();
        } else if (!strcmp(c, "like")) {
            au_like();
        } else {
            acted = false;
        }
    }
    free(q);
    if (acted) {
        ui_web_activity();
        ui_redraw();
    }
    const size_t cap = 8192;
    char *j = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!j) {
        return httpd_resp_send_500(req);
    }
    au_status_json(j, cap);
    if (bad_host) {
        size_t n = strlen(j);
        if (n > 1 && n < cap - 20) {
            strcpy(j + n - 1, ",\"badHost\":true}");
        }
    }
    esp_err_t e = send_text(req, "application/json", j);
    free(j);
    return e;
}

/* Jamendo tab: /api/ja[?c=wave|fav|pp|stop|next|prev|restart|like][&g=<genre>][&cn=<country>][&q=<search>]
 * [&i=<queue index>][&cid=<client_id>]; answers the state as JSON */
static esp_err_t handle_ja(httpd_req_t *req)
{
    char c[16];
    char *q = malloc(100);
    bool acted = false;
    bool bad_cid = false;
    if (q && query_get(req, "cid", q, 100)) {
        bad_cid = !ja_set_client_id(q);
        acted = true;
    } else if (query_get(req, "g", c, sizeof(c))) {
        ja_set_genre(atoi(c));
        acted = true;
    } else if (query_get(req, "cn", c, sizeof(c))) {
        ja_set_country(atoi(c));
        acted = true;
    } else if (q && query_get(req, "q", q, 100)) {
        ja_search(q);
        acted = true;
    } else if (query_get(req, "i", c, sizeof(c))) {
        ja_play_at(atoi(c));
        acted = true;
    } else if (query_get(req, "c", c, sizeof(c))) {
        acted = true;
        if (!strcmp(c, "wave")) {
            ja_wave();
        } else if (!strcmp(c, "fav")) {
            ja_favs();
        } else if (!strcmp(c, "pp")) {
            ja_pp();
        } else if (!strcmp(c, "stop")) {
            ja_stop();
        } else if (!strcmp(c, "next")) {
            ja_next();
        } else if (!strcmp(c, "prev")) {
            ja_prev();
        } else if (!strcmp(c, "restart")) {
            ja_restart();
        } else if (!strcmp(c, "like")) {
            ja_like();
        } else {
            acted = false;
        }
    }
    free(q);
    if (acted) {
        ui_web_activity();
        ui_redraw();
    }
    const size_t cap = 8192;
    char *j = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!j) {
        return httpd_resp_send_500(req);
    }
    ja_status_json(j, cap);
    if (bad_cid) {
        size_t n = strlen(j);
        if (n > 1 && n < cap - 20) {
            strcpy(j + n - 1, ",\"badCid\":true}");
        }
    }
    esp_err_t e = send_text(req, "application/json", j);
    free(j);
    return e;
}

static esp_err_t handle_next(httpd_req_t *req)
{
    player_play_index(stations_step(1));
    ui_web_activity();
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_prev(httpd_req_t *req)
{
    player_play_index(stations_step(-1));
    ui_web_activity();
    ui_redraw();
    return send_ok(req);
}

/* Transport buttons of the SD-USB / DLNA tabs: /srcact?src=sd|dlna&a=play|stop|next|prev.
 * PLAY/PAUSE switches to that source when another one is active, otherwise it pauses /
 * resumes from the same place; STOP/NEXT/PREV act only while that source is the current
 * one (never touch the radio from these tabs). */
static esp_err_t handle_srcact(httpd_req_t *req)
{
    char src[8] = {0};
    char a[8] = {0};
    query_get(req, "src", src, sizeof(src));
    query_get(req, "a", a, sizeof(a));
    play_source_t want = strcmp(src, "dlna") == 0 ? SRC_DLNA : SRC_SD;
    bool cur = player_source() == want;
    if (strcmp(a, "play") == 0) {
        if (!cur) {
            if (want == SRC_DLNA) {
                dlna_power(true);
            } else {
                player_source_power(SRC_SD, true);
            }
        } else {
            ui_remote(UI_RC_PLAYPAUSE);
        }
    } else if (cur && strcmp(a, "stop") == 0) {
        ui_remote(UI_RC_STOP);
    } else if (cur && strcmp(a, "next") == 0) {
        ui_remote(UI_RC_NEXT);
    } else if (cur && strcmp(a, "prev") == 0) {
        ui_remote(UI_RC_PREV);
    }
    ui_web_activity();
    return send_ok(req);
}

static esp_err_t handle_vol(httpd_req_t *req)
{
    char v[16], d[16];
    if (query_get(req, "v", v, sizeof(v))) {
        player_set_volume(atoi(v));
    } else if (query_get(req, "d", d, sizeof(d))) {
        if (strcmp(d, "up") == 0) {
            player_set_volume(player_volume() + 5);
        } else if (strcmp(d, "down") == 0) {
            player_set_volume(player_volume() - 5);
        }
    }
    if (bt_is_on()) {
        bt_set_volume(player_volume());
    }
    ui_web_activity();
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_stations(httpd_req_t *req)
{
    int n = stations_count();
    size_t cap = (size_t)n * 900 + 32;  // one entry can be ~810 bytes (long URL + logo)
    char *j = malloc(cap);
    if (!j) {
        return send_text(req, "application/json", "[]");
    }
    size_t w = 0;
    w += (size_t)snprintf(j + w, cap - w, "[");
    int cur = player_index();
    bool playing = player_is_playing();
    for (int i = 0; i < n && w + 256 < cap; i++) {
        char ne[128], ue[400], le[280];
        json_esc(stations_name(i), ne, sizeof(ne));
        json_esc(stations_url(i), ue, sizeof(ue));
        json_esc(stations_logo(i), le, sizeof(le));
        int m = snprintf(j + w, cap - w,
                         "%s{\"idx\":%d,\"name\":\"%s\",\"url\":\"%s\",\"logo\":\"%s\","
                         "\"current\":%s,\"playing\":%s}",
                         i ? "," : "", i, ne, ue, le, i == cur ? "true" : "false",
                         (i == cur && playing) ? "true" : "false");
        if (m < 0 || (size_t)m >= cap - w) break;  // never let w run past cap
        w += (size_t)m;
    }
    snprintf(j + w, cap - w, "]");
    esp_err_t e = send_text(req, "application/json", j);
    free(j);
    return e;
}

static esp_err_t handle_add(httpd_req_t *req)
{
    char name[96], url[384], logo[256];
    query_get(req, "name", name, sizeof(name));
    query_get(req, "url", url, sizeof(url));
    if (!query_get(req, "logo", logo, sizeof(logo))) {
        logo[0] = 0;
    }
    stations_add(name, url, logo);
    ui_redraw();
    return send_ok(req);
}

/* Manage: edit name + stream URL */
static esp_err_t handle_stedit(httpd_req_t *req)
{
    char name[96], url[384];
    int idx = query_int(req, "idx", -1);
    if (!query_get(req, "name", name, sizeof(name)) || !query_get(req, "url", url, sizeof(url)) ||
        !stations_edit(idx, name, url)) {
        set_status(req, "400 Bad Request");
        return send_text(req, "text/plain", TR("Неверная станция", "bad station"));
    }
    player_station_edited(idx);
    ui_redraw();
    return send_ok(req);
}

/* Manage: move station 'from' to position 'to' */
static esp_err_t handle_stmove(httpd_req_t *req)
{
    int from = query_int(req, "from", -1);
    int to = query_int(req, "to", -1);
    if (!stations_move(from, to)) {
        set_status(req, "400 Bad Request");
        return send_text(req, "text/plain", TR("Неверное перемещение", "bad move"));
    }
    player_station_moved(from, to);
    settings_t *s = settings_get();
    int al = stations_moved_index(s->alarm_st, from, to);
    if (al != s->alarm_st) {
        s->alarm_st = al;  /* the alarm keeps its station */
        settings_save_alarm();
    }
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_del(httpd_req_t *req)
{
    int idx = query_int(req, "idx", -1);
    if (stations_del(idx)) {
        player_station_deleted(idx);
    }
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_setlogo(httpd_req_t *req)
{
    char logo[256];
    if (!query_get(req, "logo", logo, sizeof(logo))) {
        logo[0] = 0;
    }
    if (!stations_set_logo(query_int(req, "idx", -1), logo)) {
        return send_text(req, "text/plain", TR("ОШИБКА", "ERROR"));
    }
    logo_request();
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_resetpreset(httpd_req_t *req)
{
    stations_reset_preset();
    send_ok(req);
    schedule_restart(1000);
    return ESP_OK;
}

static esp_err_t handle_importstations(httpd_req_t *req)
{
    int len = req->content_len;
    if (len <= 0 || len > 64 * 1024) {
        set_status(req, "400 Bad Request");
        return send_text(req, "text/plain", TR("Неверный размер", "bad size"));
    }
    char *buf = heap_caps_malloc((size_t)len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        buf = malloc((size_t)len + 1);
    }
    if (!buf) {
        set_status(req, "500 Internal Server Error");
        return send_text(req, "text/plain", TR("Нет памяти", "no mem"));
    }
    int got = 0;
    while (got < len) {
        int r = httpd_req_recv(req, buf + got, (size_t)(len - got));
        if (r <= 0) {
            free(buf);
            set_status(req, "400 Bad Request");
            return send_text(req, "text/plain", TR("Файл не полностью", "short"));
        }
        got += r;
    }
    buf[got] = 0;
    int n = stations_import_text(buf, (size_t)got);
    free(buf);
    if (n <= 0) {
        set_status(req, "400 Bad Request");
        return send_text(req, "text/plain", TR("В файле нет станций", "no stations in file"));
    }
    if (player_source() == SRC_STREAM && player_is_playing()) {
        player_play_index(0);
    }
    logo_request();
    ui_redraw();
    char out[16];
    snprintf(out, sizeof(out), "%d", n);
    return send_text(req, "text/plain", out);
}

/* /api/sleep?min=N: sleep timer (0 = off); without min only the state */
static esp_err_t handle_sleep(httpd_req_t *req)
{
    char v[8];
    if (query_get(req, "min", v, sizeof(v)) && v[0]) {
        ui_sleep_set(clampi(atoi(v), 0, 720));
    }
    char j[32];
    snprintf(j, sizeof(j), "{\"left\":%d}", ui_sleep_left_s());
    return send_text(req, "application/json", j);
}

/* ---- saved Wi-Fi networks ---- */
static esp_err_t handle_wifilist(httpd_req_t *req)
{
    wifi_saved_t w[5];
    int n = wifi_saved_list(w, 5);
    char j[512];
    int k = snprintf(j, sizeof(j), "[");
    for (int i = 0; i < n && k < (int)sizeof(j) - 100; i++) {
        char esc[80];
        json_esc(w[i].ssid, esc, sizeof(esc));
        k += snprintf(j + k, sizeof(j) - k, "%s{\"slot\":%d,\"ssid\":\"%s\",\"cur\":%s}", i ? "," : "",
                      w[i].slot, esc, w[i].current ? "true" : "false");
    }
    snprintf(j + k, sizeof(j) - k, "]");
    return send_text(req, "application/json; charset=utf-8", j);
}

static esp_err_t handle_wifiadd(httpd_req_t *req)
{
    char ssid[33], pass[65];
    if (!query_get(req, "ssid", ssid, sizeof(ssid)) || !ssid[0]) {
        set_status(req, "400 Bad Request");
        return send_text(req, "text/plain", TR("Нет имени сети", "no SSID"));
    }
    if (!query_get(req, "pass", pass, sizeof(pass))) {
        pass[0] = 0;
    }
    esp_err_t e = wifi_saved_add(ssid, pass);
    if (e == ESP_ERR_NO_MEM) {
        set_status(req, "400 Bad Request");
        return send_text(req, "text/plain", TR("Уже 5 сетей: удалите одну", "5 networks saved: delete one"));
    }
    if (e != ESP_OK) {
        set_status(req, "500 Internal Server Error");
        return send_text(req, "text/plain", esp_err_to_name(e));
    }
    return send_ok(req);
}

static esp_err_t handle_wifidel(httpd_req_t *req)
{
    esp_err_t e = wifi_saved_del(query_int(req, "slot", -1));
    if (e != ESP_OK) {
        set_status(req, "400 Bad Request");
        return send_text(req, "text/plain", esp_err_to_name(e));
    }
    return send_ok(req);
}

/* ---- settings backup: every NVS namespace of the radio + the station list ----
 * Text file: "NECRADIO-BACKUP 1", then "N <ns> <key> <type> <value>" lines (numbers in
 * decimal, strings and blobs in hex), then "STATIONS" and the station list as exported.
 * The flasher's board/pin record ("kit") and system namespaces are left out: a backup
 * from one board can be restored on another one. */
static bool backup_ns_ok(const char *ns)
{
    return strcmp(ns, "kit") != 0 && strncmp(ns, "nvs.", 4) != 0 && strcmp(ns, "phy") != 0 &&
           strcmp(ns, "otadata") != 0;
}

static int hex_put(char *out, int cap, const uint8_t *p, size_t n)
{
    static const char hx[] = "0123456789abcdef";
    int k = 0;
    for (size_t i = 0; i < n && k + 2 < cap; i++) {
        out[k++] = hx[p[i] >> 4];
        out[k++] = hx[p[i] & 15];
    }
    out[k] = 0;
    return k;
}

static esp_err_t handle_backup(httpd_req_t *req)
{
    const int cap = 96 * 1024;
    char *buf = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *val = heap_caps_malloc(4096, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf || !val) {
        free(buf);
        free(val);
        set_status(req, "500 Internal Server Error");
        return send_text(req, "text/plain", TR("Нет памяти", "no mem"));
    }
    int k = snprintf(buf, cap, "NECRADIO-BACKUP 1\n# fw %s\n", FW_VERSION);
    nvs_iterator_t it = NULL;
    esp_err_t e = nvs_entry_find(NVS_DEFAULT_PART_NAME, NULL, NVS_TYPE_ANY, &it);
    while (e == ESP_OK && it && k < cap - 9000) {
        nvs_entry_info_t info;
        nvs_entry_info(it, &info);
        if (backup_ns_ok(info.namespace_name)) {
            nvs_handle_t h;
            if (nvs_open(info.namespace_name, NVS_READONLY, &h) == ESP_OK) {
                char line[96];
                int ok = 1;
                const char *t = NULL;
                long long num = 0;
                size_t n = 4096;
                switch (info.type) {
                case NVS_TYPE_U8: { uint8_t x; ok = nvs_get_u8(h, info.key, &x) == ESP_OK; num = x; t = "u8"; break; }
                case NVS_TYPE_I8: { int8_t x; ok = nvs_get_i8(h, info.key, &x) == ESP_OK; num = x; t = "i8"; break; }
                case NVS_TYPE_U16: { uint16_t x; ok = nvs_get_u16(h, info.key, &x) == ESP_OK; num = x; t = "u16"; break; }
                case NVS_TYPE_I16: { int16_t x; ok = nvs_get_i16(h, info.key, &x) == ESP_OK; num = x; t = "i16"; break; }
                case NVS_TYPE_U32: { uint32_t x; ok = nvs_get_u32(h, info.key, &x) == ESP_OK; num = x; t = "u32"; break; }
                case NVS_TYPE_I32: { int32_t x; ok = nvs_get_i32(h, info.key, &x) == ESP_OK; num = x; t = "i32"; break; }
                case NVS_TYPE_U64: { uint64_t x; ok = nvs_get_u64(h, info.key, &x) == ESP_OK; num = (long long)x; t = "u64"; break; }
                case NVS_TYPE_I64: { int64_t x; ok = nvs_get_i64(h, info.key, &x) == ESP_OK; num = x; t = "i64"; break; }
                case NVS_TYPE_STR: ok = nvs_get_str(h, info.key, (char *)val, &n) == ESP_OK; t = "str"; if (ok && n) n--; break;
                case NVS_TYPE_BLOB: ok = nvs_get_blob(h, info.key, val, &n) == ESP_OK; t = "blob"; break;
                default: ok = 0; break;
                }
                if (ok && t) {
                    snprintf(line, sizeof(line), "N %s %s %s ", info.namespace_name, info.key, t);
                    k += snprintf(buf + k, cap - k, "%s", line);
                    if (!strcmp(t, "str") || !strcmp(t, "blob")) {
                        k += hex_put(buf + k, cap - k, val, n);
                        k += snprintf(buf + k, cap - k, "\n");
                    } else {
                        k += snprintf(buf + k, cap - k, "%lld\n", num);
                    }
                }
                nvs_close(h);
            }
        }
        e = nvs_entry_next(&it);
    }
    nvs_release_iterator(it);
    free(val);
    k += snprintf(buf + k, cap - k, "STATIONS\n");
    if (k < cap - 1024) {
        int sn = stations_export_text(buf + k, cap - k - 1);
        if (sn > 0) {
            k += sn;
        }
    }
    esp_err_t r = send_sized(req, "text/plain; charset=utf-8",
                             "Content-Disposition: attachment; filename=\"necradio-backup.txt\"\r\n"
                             "Cache-Control: no-store\r\n",
                             buf, (size_t)k);
    free(buf);
    return r;
}

static int hex_val(int c)
{
    return (c >= '0' && c <= '9') ? c - '0' : ((c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1);
}

static esp_err_t handle_restore(httpd_req_t *req)
{
    int len = req->content_len;
    if (len <= 20 || len > 96 * 1024) {
        set_status(req, "400 Bad Request");
        return send_text(req, "text/plain", TR("Неверный размер", "bad size"));
    }
    char *buf = heap_caps_malloc((size_t)len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *val = heap_caps_malloc(4096, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf || !val) {
        free(buf);
        free(val);
        set_status(req, "500 Internal Server Error");
        return send_text(req, "text/plain", TR("Нет памяти", "no mem"));
    }
    int got = 0;
    while (got < len) {
        int r = httpd_req_recv(req, buf + got, (size_t)(len - got));
        if (r <= 0) {
            free(buf);
            free(val);
            set_status(req, "400 Bad Request");
            return send_text(req, "text/plain", TR("Файл не полностью", "short"));
        }
        got += r;
    }
    buf[got] = 0;
    if (strncmp(buf, "NECRADIO-BACKUP 1", 17) != 0) {
        free(buf);
        free(val);
        set_status(req, "400 Bad Request");
        return send_text(req, "text/plain", TR("Это не файл копии NecRadio", "not a NecRadio backup"));
    }
    int keys = 0;
    char *stations = NULL;
    char *line = buf;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) {
            *nl = 0;
        }
        size_t ll = strlen(line);
        if (ll && line[ll - 1] == '\r') {
            line[ll - 1] = 0;
        }
        if (!strcmp(line, "STATIONS")) {
            stations = nl ? nl + 1 : NULL;
            break;
        }
        char ns[16], key[16], type[8];
        int pos = 0;
        if (sscanf(line, "N %15s %15s %7s %n", ns, key, type, &pos) == 3 && pos > 0 && backup_ns_ok(ns)) {
            const char *v = line + pos;
            nvs_handle_t h;
            if (nvs_open(ns, NVS_READWRITE, &h) == ESP_OK) {
                esp_err_t e = ESP_FAIL;
                long long num = strtoll(v, NULL, 10);
                if (!strcmp(type, "u8")) e = nvs_set_u8(h, key, (uint8_t)num);
                else if (!strcmp(type, "i8")) e = nvs_set_i8(h, key, (int8_t)num);
                else if (!strcmp(type, "u16")) e = nvs_set_u16(h, key, (uint16_t)num);
                else if (!strcmp(type, "i16")) e = nvs_set_i16(h, key, (int16_t)num);
                else if (!strcmp(type, "u32")) e = nvs_set_u32(h, key, (uint32_t)strtoull(v, NULL, 10));
                else if (!strcmp(type, "i32")) e = nvs_set_i32(h, key, (int32_t)num);
                else if (!strcmp(type, "u64")) e = nvs_set_u64(h, key, (uint64_t)strtoull(v, NULL, 10));
                else if (!strcmp(type, "i64")) e = nvs_set_i64(h, key, (int64_t)num);
                else if (!strcmp(type, "str") || !strcmp(type, "blob")) {
                    size_t n = 0;
                    for (const char *c = v; c[0] && c[1] && n < 4095; c += 2) {
                        int hi = hex_val(c[0]), lo = hex_val(c[1]);
                        if (hi < 0 || lo < 0) {
                            break;
                        }
                        val[n++] = (uint8_t)(hi << 4 | lo);
                    }
                    if (!strcmp(type, "str")) {
                        val[n] = 0;
                        e = nvs_set_str(h, key, (const char *)val);
                    } else {
                        e = nvs_set_blob(h, key, val, n);
                    }
                }
                if (e == ESP_OK) {
                    keys++;
                }
                nvs_commit(h);
                nvs_close(h);
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    int st = 0;
    if (stations && *stations) {
        st = stations_import_text(stations, strlen(stations));
    }
    free(buf);
    free(val);
    char out[96];
    snprintf(out, sizeof(out), TR("Восстановлено: настроек %d, станций %d. Перезагрузка...",
                                  "Restored: %d settings, %d stations. Rebooting..."), keys, st > 0 ? st : 0);
    send_text(req, "text/plain; charset=utf-8", out);
    schedule_restart(1500);  /* every module reads its settings again */
    return ESP_OK;
}

static esp_err_t handle_savepreset(httpd_req_t *req)
{
    if (!stations_save_as_preset()) {
        set_status(req, "500 Internal Server Error");
        return send_text(req, "text/plain", TR("Не удалось сохранить", "Save failed"));
    }
    char *buf = heap_caps_malloc(48 * 1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        buf = malloc(48 * 1024);
    }
    if (!buf) {
        return send_ok(req);
    }
    int n = stations_export_text(buf, 48 * 1024);
    esp_err_t e = send_sized(req, "text/plain; charset=utf-8",
                             "Content-Disposition: attachment; filename=\"preset_stations.txt\"\r\n"
                             "Cache-Control: no-store\r\n",
                             buf, (size_t)n);
    free(buf);
    return e;
}

static esp_err_t handle_wifisave(httpd_req_t *req)
{
    char ssid[33], pass[65];
    query_get(req, "ssid", ssid, sizeof(ssid));
    if (!query_get(req, "pass", pass, sizeof(pass))) {
        pass[0] = 0;
    }
    if (!ssid[0]) {
        return send_text(req, "text/plain", TR("ОШИБКА", "ERROR"));
    }
    wifi_sta_save(ssid, pass);
    send_text(req, "text/html; charset=utf-8", TR("<h1>Сохранено! Перезагрузка...</h1>", "<h1>Saved! Rebooting...</h1>"));
    schedule_restart(1500);
    return ESP_OK;
}

static esp_err_t handle_wifireset(httpd_req_t *req)
{
    wifi_sta_erase();
    send_text(req, "text/html; charset=utf-8", TR("<h1>Перезагрузка в режим настройки...</h1>", "<h1>Rebooting into Setup Mode...</h1>"));
    schedule_restart(1500);
    return ESP_OK;
}

static esp_err_t handle_settings(httpd_req_t *req)
{
    settings_t *s = settings_get();
    char url_esc[400];
    json_esc(s->autoplay_url, url_esc, sizeof(url_esc));
#if defined(I2S_HAS_INTERNAL)
    const char *i2s_ext_avail = KIT_EXT_DAC ? "true" : "false";
#else
    const char *i2s_ext_avail = "false";
#endif
    char j[1600];  /* the autoplay URL alone can take 400 */
    snprintf(j, sizeof(j),
             "{\"autoplay\":%s,\"autoplayStation\":%d,\"autoplaySrc\":%d,\"autoplayUrl\":\"%s\","
             "\"bootHello\":%s,\"hourChime\":%s,\"i2sExtAvail\":%s,\"i2sExt\":%s,"
             "\"touchUi\":%s,\"touchRot\":%d,\"dispRot180\":%s,\"touchMx\":%s,\"encSwap\":%s,"
             "\"screensaver\":%s,\"saverClock\":%d,\"saverWx\":%d,\"saverCover\":%s,\"scrollWx\":%s,\"scrollTrack\":%s,\"fmVu\":%s,"
             "\"brightness\":%d,\"bass\":%d,\"mid\":%d,\"treble\":%d,\"loudness\":%s,"
             "\"agc\":%s,\"bal\":%d,\"soft\":%s,\"sdMode\":%d,\"fw\":\"%s\"}",
             s->autoplay ? "true" : "false", s->autoplay_st, s->autoplay_src, url_esc,
             s->boot_hello ? "true" : "false", s->hour_chime ? "true" : "false",
             i2s_ext_avail, s->i2s_ext ? "true" : "false", s->touch_ui ? "true" : "false",
             (int)(s->touch_rot & 3), s->disp_rot180 ? "true" : "false",
             s->touch_mx ? "true" : "false", s->enc_swap ? "true" : "false",
             s->screensaver ? "true" : "false", s->saver_clock_s, s->saver_wx_s,
             s->saver_cover ? "true" : "false", s->scroll_wx ? "true" : "false",
             s->scroll_track ? "true" : "false", s->fm_vu ? "true" : "false", s->brightness, s->bass, s->mid, s->treble,
             s->loudness ? "true" : "false", s->agc ? "true" : "false", s->balance,
             s->soft_start ? "true" : "false", s->sd_mode, FW_VERSION);
    return send_text(req, "application/json", j);
}

static esp_err_t handle_savesettings(httpd_req_t *req)
{
    settings_t *s = settings_get();
    char tmp[384];
    if (query_get(req, "sdMode", tmp, sizeof(tmp)) && tmp[0]) {
        s->sd_mode = clampi(atoi(tmp), SD_MODE_LOOP, SD_MODE_NEXT_DIR);
        sd_set_play_mode(s->sd_mode);
    }
    if (query_get(req, "autoplay", tmp, sizeof(tmp))) {
        s->autoplay = atoi(tmp) == 1;
    }
    if (query_get(req, "station", tmp, sizeof(tmp))) {
        s->autoplay_st = atoi(tmp);
    }
    if (query_get(req, "src", tmp, sizeof(tmp))) {
        if (strcmp(tmp, "fm") == 0) {
            s->autoplay_src = SRC_FM;
        } else if (strcmp(tmp, "bt") == 0) {
            s->autoplay_src = SRC_BT;
        } else if (strcmp(tmp, "sd") == 0) {
            s->autoplay_src = SRC_SD;
            if (query_get(req, "sdpath", s->autoplay_url, sizeof(s->autoplay_url))) {
            }
        } else if (strcmp(tmp, "yandex") == 0) {
            s->autoplay_src = SRC_YANDEX;
        } else if (strcmp(tmp, "audius") == 0) {
            s->autoplay_src = SRC_AUDIUS;
        } else if (strcmp(tmp, "jamendo") == 0) {
            s->autoplay_src = SRC_JAMENDO;
        } else if (strcmp(tmp, "dlna") == 0) {
            s->autoplay_src = SRC_DLNA;
            if (player_source() == SRC_DLNA && player_last_url()[0]) {
                strlcpy(s->autoplay_url, player_last_url(), sizeof(s->autoplay_url));
            }
        } else {
            s->autoplay_src = SRC_STREAM;
        }
    }
    if (query_get(req, "bootHello", tmp, sizeof(tmp))) {
        s->boot_hello = atoi(tmp) == 1;
    }
    if (query_get(req, "hourChime", tmp, sizeof(tmp))) {
        s->hour_chime = atoi(tmp) == 1;
    }
    if (query_get(req, "i2sExt", tmp, sizeof(tmp))) {
        bool ext = atoi(tmp) == 1;
        if (ext == s->i2s_ext || player_i2s_set_external(ext)) {
            s->i2s_ext = ext;
        }
    }
    if (query_get(req, "touchUi", tmp, sizeof(tmp))) {
        s->touch_ui = atoi(tmp) == 1;
        if (!KIT_TOUCH) {
            s->touch_ui = false;
        }
        display_set_touch_ui(s->touch_ui);
        ESP_LOGI(TAG, "touchUi=%d", s->touch_ui);
    }
    if (query_get(req, "touchRot", tmp, sizeof(tmp))) {
        s->touch_rot = (uint8_t)(atoi(tmp) & 3);
        touch_set_rot_q(s->touch_rot);
    }
    if (query_get(req, "dispRot180", tmp, sizeof(tmp))) {
        s->disp_rot180 = atoi(tmp) == 1;
        display_set_rot180(s->disp_rot180);
    }
    if (query_get(req, "touchMx", tmp, sizeof(tmp))) {
        s->touch_mx = atoi(tmp) == 1;
        touch_set_mirror_x(s->touch_mx);
    }
    if (query_get(req, "encSwap", tmp, sizeof(tmp))) {
        s->enc_swap = atoi(tmp) == 1;
        encoder_set_swap(s->enc_swap);
    }
    if (query_get(req, "saverClock", tmp, sizeof(tmp))) {
        s->saver_clock_s = clampi(atoi(tmp), 5, 3600);
    }
    if (query_get(req, "saverWx", tmp, sizeof(tmp))) {
        s->saver_wx_s = clampi(atoi(tmp), 0, 600);
    }
    if (query_get(req, "saverCover", tmp, sizeof(tmp))) {
        s->saver_cover = atoi(tmp) == 1;
    }
    if (query_get(req, "screensaver", tmp, sizeof(tmp))) {
        s->screensaver = atoi(tmp) == 1;
        ui_set_screensaver(s->screensaver);
    }
    if (query_get(req, "scrollWx", tmp, sizeof(tmp))) {
        s->scroll_wx = atoi(tmp) == 1;
        weather_set_ticker_enabled(s->scroll_wx);
    }
    if (query_get(req, "scrollTrack", tmp, sizeof(tmp))) {
        s->scroll_track = atoi(tmp) == 1;
    }
    if (query_get(req, "fmVu", tmp, sizeof(tmp))) {
        s->fm_vu = atoi(tmp) == 1;
    }
    settings_save();
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_brightness(httpd_req_t *req)
{
    settings_t *s = settings_get();
    s->brightness = clampi(query_int(req, "val", s->brightness), 10, 100);
    display_set_brightness(s->brightness);
    settings_save();
    return send_ok(req);
}

static esp_err_t handle_tone(httpd_req_t *req)
{
    settings_t *s = settings_get();
    s->bass = query_int(req, "bass", s->bass);
    s->mid = query_int(req, "mid", s->mid);
    s->treble = query_int(req, "treble", s->treble);
    if (s->bass < -12) s->bass = -12;
    if (s->bass > 6) s->bass = 6;
    if (s->mid < -12) s->mid = -12;
    if (s->mid > 6) s->mid = 6;
    if (s->treble < -12) s->treble = -12;
    if (s->treble > 6) s->treble = 6;
    player_set_tone(s->bass, s->mid, s->treble);
    int loud = query_int(req, "loud", -1);  /* optional: 0/1 = loudness off/on */
    if (loud == 0 || loud == 1) {
        s->loudness = loud == 1;
        player_set_loudness(s->loudness);
    }
    int agc = query_int(req, "agc", -1);  /* optional: auto volume off/on */
    if (agc == 0 || agc == 1) {
        s->agc = agc == 1;
        player_set_agc(s->agc);
    }
    int soft = query_int(req, "soft", -1);  /* optional: soft start off/on */
    if (soft == 0 || soft == 1) {
        s->soft_start = soft == 1;
        player_set_soft_start(s->soft_start);
    }
    char bal[8];
    if (query_get(req, "bal", bal, sizeof(bal)) && bal[0]) {  /* optional: -10..10 */
        s->balance = clampi(atoi(bal), -10, 10);
        player_set_balance(s->balance);
    }
    settings_save();
    return send_ok(req);
}

static esp_err_t handle_hourchime(httpd_req_t *req)
{
    int hour = clock_minute_of_day() / 60;
    if (hour < 7) {
        hour = 7;
    }
    if (hour > 21) {
        hour = 21;
    }
    if (!player_play_hour_chime(hour)) {
        set_status(req, "404 Not Found");
        return send_text(req, "text/plain", TR("Нет файла", "NO FILE"));
    }
    return send_ok(req);
}

static esp_err_t handle_weather(httpd_req_t *req)
{
    bool manual = false;
    float lat = 0, lon = 0;
    int provider = 0;
    char city_raw[64] = {0}, key_raw[80] = {0};
    weather_get_config(&manual, &lat, &lon, city_raw, sizeof(city_raw),
                       &provider, key_raw, sizeof(key_raw));
    char city[80], key[96], text[384];
    json_esc(city_raw, city, sizeof(city));
    json_esc(key_raw, key, sizeof(key));
    json_esc(weather_text(), text, sizeof(text));
    char j[768];
    snprintf(j, sizeof(j),
             "{\"manual\":%s,\"lat\":%.4f,\"lon\":%.4f,\"city\":\"%s\",\"provider\":%d,"
             "\"owmkey\":\"%s\",\"text\":\"%s\"}",
             manual ? "true" : "false", (double)lat, (double)lon, city,
             provider, key, text);
    return send_text(req, "application/json", j);
}

static esp_err_t handle_saveweather(httpd_req_t *req)
{
    settings_t *s = settings_get();
    char tmp[80];
    if (query_get(req, "manual", tmp, sizeof(tmp))) {
        s->wx_manual = atoi(tmp) == 1;
    }
    if (query_get(req, "lat", tmp, sizeof(tmp)) && tmp[0]) {
        s->wx_lat = strtof(tmp, NULL);
    }
    if (query_get(req, "lon", tmp, sizeof(tmp)) && tmp[0]) {
        s->wx_lon = strtof(tmp, NULL);
    }
    query_get(req, "city", s->wx_city, sizeof(s->wx_city));
    if (query_get(req, "provider", tmp, sizeof(tmp))) {
        s->wx_provider = clampi(atoi(tmp), 0, 5);
    }
    query_get(req, "owmkey", s->wx_owm, sizeof(s->wx_owm));
    settings_save_weather();
    weather_configure(s->wx_manual, s->wx_lat, s->wx_lon, s->wx_city,
                      s->wx_provider, s->wx_owm);
    weather_request_fetch();
    return send_ok(req);
}

static char *clock_json(void)
{
    settings_t *s = settings_get();
    struct tm ti;
    int syn = clock_get_local(&ti);
    char prefix[704];
    snprintf(prefix, sizeof(prefix),
             "{\"alarmOn\":%s,\"alarmH\":%d,\"alarmM\":%d,\"alarmVol\":%d,\"alarmSt\":%d,"
             "\"alarmDays\":%d,\"alarmOffOn\":%s,\"alarmOffH\":%d,\"alarmOffM\":%d,"
             "\"chimeOn\":%s,\"chimeFrom\":%d,\"chimeTo\":%d,\"chimeVol\":%d,"
             "\"tz\":\"%s\",\"tzManual\":%s,\"clockSec\":%s,"
             "\"synced\":%s,\"timeSrc\":%d,\"y\":%d,\"mo\":%d,\"d\":%d,\"hh\":%d,\"mm\":%d,\"ss\":%d,",
             s->alarm_on ? "true" : "false", s->alarm_h, s->alarm_m, s->alarm_vol, s->alarm_st,
             s->alarm_days, s->alarm_off_on ? "true" : "false", s->alarm_off_h, s->alarm_off_m,
             s->hour_chime ? "true" : "false", s->chime_from, s->chime_to, s->chime_vol,
             clock_tz_name(), clock_tz_is_manual() ? "true" : "false", s->clock_sec ? "true" : "false",
             syn ? "true" : "false", syn ? clock_source() : 0,
             syn ? ti.tm_year + 1900 : 0,
             syn ? ti.tm_mon + 1 : 0,
             syn ? ti.tm_mday : 0,
             syn ? ti.tm_hour : 0,
             syn ? ti.tm_min : 0,
             syn ? ti.tm_sec : 0);
    return rb_clock_json(prefix);
}

/* Last ~12 KB of the log, readable at /api/log — the serial console is not always there
 * (USB host builds, radio far from the PC). */
#define LOG_RING_SZ (12 * 1024)
static char *s_log_ring;
static size_t s_log_head;
static bool s_log_wrapped;
static portMUX_TYPE s_log_mux = portMUX_INITIALIZER_UNLOCKED;
static vprintf_like_t s_log_prev;

static int log_tap(const char *fmt, va_list ap)
{
    if (s_log_ring) {
        char line[192];
        va_list ap2;
        va_copy(ap2, ap);
        int n = vsnprintf(line, sizeof(line), fmt, ap2);
        va_end(ap2);
        if (n > (int)sizeof(line) - 1) {
            n = (int)sizeof(line) - 1;
        }
        if (n > 0) {
            portENTER_CRITICAL(&s_log_mux);
            for (int i = 0; i < n; i++) {
                s_log_ring[s_log_head++] = line[i];
                if (s_log_head >= LOG_RING_SZ) {
                    s_log_head = 0;
                    s_log_wrapped = true;
                }
            }
            portEXIT_CRITICAL(&s_log_mux);
        }
    }
    return s_log_prev ? s_log_prev(fmt, ap) : vprintf(fmt, ap);
}

static void log_tap_install(void)
{
    if (s_log_ring) {
        return;
    }
    s_log_ring = heap_caps_calloc(1, LOG_RING_SZ, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_log_ring) {
        s_log_prev = esp_log_set_vprintf(log_tap);
    }
}

static esp_err_t handle_log(httpd_req_t *req)
{
    if (!s_log_ring) {
        return send_text(req, "text/plain", TR("Лог выключен", "log off"));
    }
    char *out = heap_caps_malloc(LOG_RING_SZ + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!out) {
        return send_text(req, "text/plain", TR("Нет памяти", "no mem"));
    }
    size_t n = 0;
    portENTER_CRITICAL(&s_log_mux);
    if (s_log_wrapped) {
        memcpy(out, s_log_ring + s_log_head, LOG_RING_SZ - s_log_head);
        n = LOG_RING_SZ - s_log_head;
    }
    memcpy(out + n, s_log_ring, s_log_head);
    n += s_log_head;
    portEXIT_CRITICAL(&s_log_mux);
    out[n] = 0;
    esp_err_t e = send_sized(req, "text/plain; charset=utf-8", "Cache-Control: no-store\r\n", out, n);
    heap_caps_free(out);
    return e;
}

static esp_err_t handle_clock(httpd_req_t *req)
{
    char *j = clock_json();
    if (!j) {
        return send_text(req, "application/json", "{}");
    }
    esp_err_t e = send_text(req, "application/json; charset=utf-8", j);
    free(j);
    return e;
}

/* zones for the Clock tab list: ["Europe/Rome", ..., "UTC+3", ...] */
static esp_err_t handle_tzlist(httpd_req_t *req)
{
    int n = clock_tz_count();
    size_t cap = (size_t)n * 28 + 16;
    char *j = malloc(cap);
    if (!j) {
        return send_text(req, "application/json", "[]");
    }
    size_t o = 0;
    j[o++] = '[';
    for (int i = 0; i < n && o + 40 < cap; i++) {
        const char *z = clock_tz_at(i);
        if (!z) {
            continue;
        }
        o += (size_t)snprintf(j + o, cap - o, "%s\"%s\"", (o > 1) ? "," : "", z);
    }
    j[o++] = ']';
    j[o] = 0;
    esp_err_t e = send_text(req, "application/json", j);
    free(j);
    return e;
}

static esp_err_t handle_tzset(httpd_req_t *req)
{
    char name[48] = {0};
    query_get(req, "name", name, sizeof(name));
    if (!clock_set_tz(name)) {
        set_status(req, "400 Bad Request");
        return send_text(req, "text/plain", TR("Неизвестный часовой пояс", "unknown zone"));
    }
    ui_redraw();
    return handle_clock(req);
}

/* Settings: XPT2046 4-point calibration. do=start shows the crosses on the radio,
 * do=reset goes back to the default mapping; always answers the state. */
static esp_err_t handle_touchcal(httpd_req_t *req)
{
    char act[12] = {0};
    query_get(req, "do", act, sizeof(act));
    if (!strcmp(act, "start")) {
        touch_calibrate_request();
    } else if (!strcmp(act, "reset")) {
        touch_calibrate_reset();
    }
    char j[96];
    snprintf(j, sizeof(j), "{\"supported\":%s,\"calibrated\":%s}", touch_calibration_supported() ? "true" : "false",
             touch_is_calibrated() ? "true" : "false");
    return send_text(req, "application/json", j);
}

static esp_err_t handle_clockset(httpd_req_t *req)
{
    int y = query_int(req, "y", 0);
    int mo = query_int(req, "mo", 0);
    int d = query_int(req, "d", 0);
    int hh = query_int(req, "hh", 0);
    int mm = query_int(req, "mm", 0);
    int ss = query_int(req, "ss", 0);
    if (!clock_set_local(y, mo, d, hh, mm, ss)) {
        set_status(req, "400 Bad Request");
        return send_text(req, "text/plain", TR("Неверное время", "bad time"));
    }
    ui_redraw();
    return handle_clock(req);
}

static esp_err_t handle_alarmsave(httpd_req_t *req)
{
    settings_t *s = settings_get();
    s->alarm_on = query_int(req, "on", s->alarm_on) == 1;
    s->alarm_h = clampi(query_int(req, "h", s->alarm_h), 0, 23);
    s->alarm_m = clampi(query_int(req, "m", s->alarm_m), 0, 59);
    s->alarm_vol = clampi(query_int(req, "vol", s->alarm_vol), 5, 100);
    s->alarm_st = query_int(req, "st", s->alarm_st);
    s->alarm_days = query_int(req, "days", s->alarm_days);
    s->alarm_off_on = query_int(req, "offon", s->alarm_off_on) == 1;
    s->alarm_off_h = clampi(query_int(req, "oh", s->alarm_off_h), 0, 23);
    s->alarm_off_m = clampi(query_int(req, "om", s->alarm_off_m), 0, 59);
    s->chime_from = clampi(query_int(req, "chf", s->chime_from), 0, 23);
    s->chime_to = clampi(query_int(req, "cht", s->chime_to), 0, 23);
    int chv = query_int(req, "chv", -1);  /* time signal volume, 0 = auto */
    if (chv >= 0) {
        player_set_chime_vol(chv);
        s->chime_vol = player_chime_vol();
    }
    int chon = query_int(req, "chon", -1);
    if (chon == 0 || chon == 1) {
        s->hour_chime = chon == 1;
        settings_save();  /* the on/off switch lives with the other settings */
    }
    int csec = query_int(req, "sec", -1);  /* Clock tab: show seconds */
    if (csec == 0 || csec == 1) {
        s->clock_sec = csec == 1;
        clock_set_show_seconds(s->clock_sec);
        settings_save();
        ui_redraw();
    }
    settings_save_alarm();
    return send_ok(req);
}

static esp_err_t handle_rbsearch(httpd_req_t *req)
{
    char country[48] = {0}, tag[48] = {0}, q[96] = {0};
    query_get(req, "country", country, sizeof(country));
    query_get(req, "tag", tag, sizeof(tag));
    if (country[0] || tag[0]) {
        rb_request_filter(country, tag);
    } else if (httpd_req_get_url_query_len(req) > 0) {
        char cat[12];
        if (query_get(req, "cat", cat, sizeof(cat))) {
            rb_request_cat(atoi(cat));
        } else {
            query_get(req, "q", q, sizeof(q));
            rb_request(q);
        }
    } else {
        rb_request("");
    }
    return send_ok(req);
}

static esp_err_t handle_rbpage(httpd_req_t *req)
{
    rb_page(query_int(req, "d", 1));
    return send_ok(req);
}

static esp_err_t handle_rbmark(httpd_req_t *req)
{
    rb_toggle_mark(query_int(req, "i", -1));
    return handle_clock(req);
}

static esp_err_t handle_rbadd(httpd_req_t *req)
{
    int n = rb_add_marked();
    char buf[16];
    snprintf(buf, sizeof(buf), "%d", n);
    return send_text(req, "text/plain", buf);
}

static esp_err_t handle_mqttstatus(httpd_req_t *req)
{
    char j[384];
    mqtt_link_status_json(j, sizeof(j));
    return send_text(req, "application/json", j);
}

static esp_err_t handle_mqttsave(httpd_req_t *req)
{
    settings_t *s = settings_get();
    if (!query_get(req, "broker", s->mqtt_broker, sizeof(s->mqtt_broker))) {
        return send_text(req, "text/plain", TR("ОШИБКА", "ERROR"));
    }
    s->mqtt_port = query_int(req, "port", 1883);
    if (s->mqtt_port == 0) {
        s->mqtt_port = 1883;
    }
    query_get(req, "user", s->mqtt_user, sizeof(s->mqtt_user));
    query_get(req, "pass", s->mqtt_pass, sizeof(s->mqtt_pass));
    settings_save_mqtt();
    mqtt_link_apply();
    return send_ok(req);
}

static esp_err_t handle_mqttdiscovery(httpd_req_t *req)
{
    if (!mqtt_link_publish_discovery()) {
        return send_text(req, "text/plain", TR("MQTT не подключён!", "MQTT not connected!"));
    }
    return send_ok(req);
}

/* for the FM tab wiring hint: what the board's own audio output is */
#if defined(I2S_HAS_INTERNAL)
#define FM_AMP_NAME "ns4168"
#else
#define FM_AMP_NAME "pcm5102"
#endif

static esp_err_t handle_fm(httpd_req_t *req)
{
    if (httpd_req_get_url_query_len(req) > 0) {
        int rds = query_int(req, "rds", -1);  /* FM tab switch */
        if (rds == 0 || rds == 1) {
            settings_get()->fm_rds = rds == 1;
            settings_save();
            fm_set_rds(rds == 1);
            ui_redraw();
        }
        int wo = query_int(req, "wifioff", -1);  /* FM tab: Wi-Fi off while FM plays */
        if (wo == 0 || wo == 1) {
            settings_get()->fm_wifi_off = wo == 1;
            settings_save();
            fm_set_wifi_off(wo == 1);
            ui_redraw();
        }
    }
    char freq[16];
    char rds[24];
    fm_freq_text(freq, sizeof(freq));
    json_esc(fm_rds(), rds, sizeof(rds));
    char *j = malloc(2048);
    if (!j) {
        return send_text(req, "application/json", "{}");
    }
    int n = snprintf(j, 2048,
                     "{\"present\":%s,\"on\":%s,\"scanning\":%s,\"freq\":\"%s\","
                     "\"freqRaw\":%d,\"rds\":\"%s\",\"rssi\":%d,\"stereo\":%s,\"vol\":%d,"
                     "\"favIndex\":%d,\"rdsOn\":%s,\"wifiOff\":%s,"
                     "\"board\":\"%s\",\"sda\":%d,\"scl\":%d,\"amp\":\"%s\",\"fpI2s\":%s,"
                     "\"din\":%d,\"bclk\":%d,\"lrc\":%d,\"scan\":[",
                     fm_present() ? "true" : "false", fm_is_on() ? "true" : "false",
                     fm_scanning() ? "true" : "false", freq, fm_freq(), rds, fm_rssi(),
                     fm_stereo() ? "true" : "false", player_volume(), fm_fav_index(),
                     fm_rds_enabled() ? "true" : "false", fm_wifi_off_enabled() ? "true" : "false", BOARD_NAME, FM_SDA, FM_SCL, FM_AMP_NAME,
                     KIT_FM_I2S_OUT ? "true" : "false", FM_I2S_DIN, (int)I2S_BCLK_INT, (int)I2S_LRC_INT);
    for (int i = 0; i < fm_scan_count() && n < 1900; i++) {
        n += snprintf(j + n, 2048 - (size_t)n, "%s%d", i ? "," : "", fm_scan_freq(i));
    }
    n += snprintf(j + n, 2048 - (size_t)n, "],\"favs\":[");
    for (int i = 0; i < fm_fav_count() && n < 1900; i++) {
        char ne[24];
        json_esc(fm_fav_name(i), ne, sizeof(ne));
        n += snprintf(j + n, 2048 - (size_t)n, "%s{\"f\":%d,\"n\":\"%s\"}", i ? "," : "",
                      fm_fav_freq(i), ne);
    }
    snprintf(j + n, 2048 - (size_t)n, "]}");
    esp_err_t e = send_text(req, "application/json; charset=utf-8", j);
    free(j);
    return e;
}

static esp_err_t handle_fmon(httpd_req_t *req)
{
    fm_start();
    ui_enter_fm();
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_fmoff(httpd_req_t *req)
{
    fm_stop();
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_fmtune(httpd_req_t *req)
{
    if (httpd_req_get_url_query_len(req) > 0) {
        char freq[16], step[16];
        if (query_get(req, "freq", freq, sizeof(freq))) {
            int raw = atoi(freq);
            if (raw < 200) {
                raw = (int)(atof(freq) * 100.0);
            }
            if (!fm_is_on() && fm_present()) {
                fm_start();
            }
            fm_set_freq(raw);
        } else if (query_get(req, "step", step, sizeof(step))) {
            if (!fm_is_on() && fm_present()) {
                fm_start();
            }
            fm_tune_by(atoi(step));
        }
    }
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_fmseek(httpd_req_t *req)
{
    char d[12] = {0};
    query_get(req, "d", d, sizeof(d));
    fm_seek(strcmp(d, "down") == 0 ? -1 : 1);
    ui_enter_fm();
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_fmscan(httpd_req_t *req)
{
    fm_scan_start();
    ui_enter_fm();
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_fmstar(httpd_req_t *req)
{
    fm_fav_add();
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_fmfav(httpd_req_t *req)
{
    fm_fav_tune(query_int(req, "i", 0));
    ui_enter_fm();
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_fmfavdel(httpd_req_t *req)
{
    fm_fav_del(query_int(req, "i", -1));
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_fmscango(httpd_req_t *req)
{
    fm_scan_tune(query_int(req, "i", 0));
    ui_enter_fm();
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_bt(httpd_req_t *req)
{
    char phone[80], title[128], artist[128], st[40], audio[160], ae[180];
    json_esc(bt_phone(), phone, sizeof(phone));
    json_esc(bt_title(), title, sizeof(title));
    json_esc(bt_artist(), artist, sizeof(artist));
    json_esc(bt_status_text(), st, sizeof(st));
    player_bt_audio_info(audio, sizeof(audio));
    json_esc(audio, ae, sizeof(ae));
    char j[900];
    snprintf(j, sizeof(j),
             "{\"present\":%s,\"on\":%s,\"connected\":%s,\"playing\":%s,"
             "\"phone\":\"%s\",\"title\":\"%s\",\"artist\":\"%s\",\"status\":\"%s\",\"vol\":%d,"
             "\"audio\":\"%s\"}",
             bt_present() ? "true" : "false", bt_is_on() ? "true" : "false",
             bt_connected() ? "true" : "false", bt_playing() ? "true" : "false",
             phone, title, artist, st, player_volume(), ae);
    return send_text(req, "application/json; charset=utf-8", j);
}

static esp_err_t handle_bton(httpd_req_t *req)
{
    bt_link_start();
    ui_enter_bt();
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_btoff(httpd_req_t *req)
{
    bt_link_stop();
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_btcmd(httpd_req_t *req)
{
    char c[12] = {0};
    query_get(req, "c", c, sizeof(c));
    for (char *p = c; *p; p++) {
        *p = (char)toupper((unsigned char)*p);
    }
    if (strcmp(c, "PLAY") == 0 || strcmp(c, "PAUSE") == 0 || strcmp(c, "STOP") == 0 ||
        strcmp(c, "NEXT") == 0 || strcmp(c, "PREV") == 0) {
        bt_avrcp(c);
    }
    return send_ok(req);
}

static esp_err_t handle_sdlist(httpd_req_t *req)
{
    int n = sd_file_count();
    size_t cap = (size_t)n * 240 + 160;
    if (cap < 64) {
        cap = 64;
    }
    char *j = malloc(cap);
    if (!j) {
        return send_text(req, "application/json", "{\"path\":\"\",\"items\":[]}");
    }
    char where[96];
    char where_esc[128];
    sd_browse_label(where, sizeof(where));
    json_esc(where, where_esc, sizeof(where_esc));
    int w = snprintf(j, cap, "{\"path\":\"%s\",\"items\":[", where_esc);
    if (w < 0 || (size_t)w >= cap) {
        free(j);
        return send_text(req, "application/json", "{\"path\":\"\",\"items\":[]}");
    }
    int play = sd_playing_index();
    for (int i = 0; i < n; i++) {
        char name_esc[128];
        char path_esc[200];
        json_esc(sd_file_title(i), name_esc, sizeof(name_esc));
        json_esc(sd_file_path(i), path_esc, sizeof(path_esc));
        int m = snprintf(j + w, cap - (size_t)w,
                         "%s{\"idx\":%d,\"name\":\"%s\",\"path\":\"%s\",\"playing\":%s,\"usb\":%s,\"dir\":%s}",
                         i ? "," : "", i, name_esc, path_esc,
                         (player_is_sd() && i == play) ? "true" : "false",
                         sd_file_is_usb(i) ? "true" : "false",
                         sd_file_is_dir(i) ? "true" : "false");
        if (m < 0 || (size_t)m >= cap - (size_t)w) {
            break;
        }
        w += m;
    }
    if ((size_t)w + 3 < cap) {
        memcpy(j + w, "]}", 3);
    }
    esp_err_t e = send_text(req, "application/json; charset=utf-8", j);
    free(j);
    return e;
}

static esp_err_t handle_sdopen(httpd_req_t *req)
{
    int idx = query_int(req, "idx", -1);
    if (!sd_open(idx)) {
        set_status(req, "400 Bad Request");
        return send_text(req, "text/plain", TR("Это не папка", "Not a folder"));
    }
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_sdrescan(httpd_req_t *req)
{
    if (!sd_available()) {
        sd_init();
    }
    if (sd_available()) {
        sd_scan();
        sd_rebuild_stations();
    }
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_sddelete(httpd_req_t *req)
{
    if (!sd_available()) {
        set_status(req, "500 Internal Server Error");
        return send_text(req, "text/plain", TR("SD-карта недоступна", "SD card not available"));
    }
    int idx = query_int(req, "idx", -1);
    if (idx < 0 || idx >= sd_file_count()) {
        set_status(req, "400 Bad Request");
        return send_text(req, "text/plain", TR("Неверный индекс", "Invalid index"));
    }
    if (player_is_sd() && idx == sd_playing_index()) {
        player_stop();
    }
    if (!sd_delete(idx)) {
        set_status(req, "500 Internal Server Error");
        return send_text(req, "text/plain", TR("Не удалось удалить файл", "Failed to delete file"));
    }
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_playsd(httpd_req_t *req)
{
    int idx = query_int(req, "idx", -1);
    if (idx >= 0) {
        player_play_sd(idx);
        ui_redraw();
    }
    return send_ok(req);
}

/* USB host MSC runs at a lower priority on the same core as httpd. A write
 * from this task used to wait inside SCSI while the host task could not run,
 * and the web task hung. The writer below runs at NR_PRIO_NET.
 *
 * Internal RAM is down to ~10 KB while a stream plays. The upload used to take
 * ~26 KB of it (four 4 KB buffers + an 8 KB task stack per upload): a 500 at
 * best, a Wi-Fi/lwIP panic and reboot at worst. Now every buffer is in PSRAM and
 * the writer is one long-lived task with a PSRAM stack. PSRAM is safe here: the
 * MSC driver copies each block into its own DMA buffer, and the writer never
 * touches SPI flash (the only thing a PSRAM stack must avoid). */
enum { UP_IO = 4096, UP_WAIT_MS = 8000 };
enum { UP_OP_OPEN = 1, UP_OP_WRITE = 2, UP_OP_CLOSE = 3 };

typedef struct {
    int n;
    int op; /* UP_OP_WRITE: s_up_rx[0..n) */
} up_op_t;

static QueueHandle_t s_up_q;
static SemaphoreHandle_t s_up_ack;
static FILE *s_up_f;
static uint8_t *s_up_buf; /* stdio buffer of s_up_f */
static uint8_t *s_up_rx;
static char s_up_path[192];
static volatile int s_up_err;
static volatile int s_up_stuck;
static bool s_up_task;

static void *up_alloc(size_t n)
{
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(n);
}

static int up_wait_ack(void)
{
    if (xSemaphoreTake(s_up_ack, pdMS_TO_TICKS(UP_WAIT_MS)) == pdTRUE) {
        return 1;
    }
    s_up_stuck = 1;
    return 0;
}

static void up_open(void)
{
    sd_fs_lock();
    s_up_f = fopen(s_up_path, "wb");
    if (!s_up_f || setvbuf(s_up_f, (char *)s_up_buf, _IOFBF, UP_IO) != 0) {
        if (s_up_f) {
            fclose(s_up_f);
            s_up_f = NULL;
            unlink(s_up_path);
        }
        s_up_err = 2;
        sd_fs_unlock();
        return;
    }
    s_up_err = 0;
}

static void up_close(void)
{
    if (!s_up_f) {
        return;
    }
    if (s_up_err == 0 && fflush(s_up_f) != 0) {
        s_up_err = 1;
    }
    if (s_up_err == 0 && fsync(fileno(s_up_f)) != 0) {
        s_up_err = 1;
    }
    if (fclose(s_up_f) != 0) {
        s_up_err = 1;
    }
    s_up_f = NULL;
    if (s_up_err) {
        unlink(s_up_path);
    }
    sd_fs_unlock();
}

static void usb_writer(void *arg)
{
    (void)arg;
    for (;;) {
        up_op_t op;
        if (xQueueReceive(s_up_q, &op, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (op.op == UP_OP_OPEN) {
            up_open();
        } else if (op.op == UP_OP_CLOSE) {
            up_close();
        } else if (op.op == UP_OP_WRITE && s_up_f && s_up_err == 0 && op.n > 0 &&
                   fwrite(s_up_rx, 1, (size_t)op.n, s_up_f) != (size_t)op.n) {
            s_up_err = 1;
        }
        xSemaphoreGive(s_up_ack);
    }
}

/* Buffers, queue and writer task are made once and kept. */
static bool up_ready(void)
{
    if (!s_up_buf) {
        s_up_buf = up_alloc(UP_IO);
    }
    if (!s_up_rx) {
        s_up_rx = up_alloc(UP_IO);
    }
    if (!s_up_q) {
        s_up_q = xQueueCreate(1, sizeof(up_op_t));
    }
    if (!s_up_ack) {
        s_up_ack = xSemaphoreCreateBinary();
    }
    if (!s_up_buf || !s_up_rx || !s_up_q || !s_up_ack) {
        return false;
    }
    if (!s_up_task) {
        s_up_task = xTaskCreatePinnedToCoreWithCaps(usb_writer, "usbwr", 8192, NULL, NR_PRIO_NET, NULL,
                                                    NR_CORE_NET, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS;
        if (!s_up_task) {
            s_up_task = xTaskCreatePinnedToCore(usb_writer, "usbwr", 6144, NULL, NR_PRIO_NET, NULL,
                                                NR_CORE_NET) == pdPASS;
        }
    }
    return s_up_task;
}

/* Send one op to the writer and wait until it is done. */
static bool up_call(int op, int n)
{
    up_op_t m = {.n = n, .op = op};
    return xQueueSend(s_up_q, &m, pdMS_TO_TICKS(UP_WAIT_MS)) == pdTRUE && up_wait_ack();
}

static int parse_upload_name(const char *hdr, char *out, size_t n)
{
    const char *p = strstr(hdr, "filename=\"");
    if (!p) {
        p = strstr(hdr, "filename=");
        if (!p) {
            return 0;
        }
        p += 9;
        if (*p == '"') {
            p++;
        }
    } else {
        p += 10;
    }
    char tmp[160];
    size_t w = 0;
    while (*p && *p != '"' && *p != '\r' && *p != ';' && w + 1 < sizeof(tmp)) {
        tmp[w++] = *p++;
    }
    while (w > 0 && ((unsigned char)tmp[w - 1] & 0xC0) == 0x80) {
        w--;
    }
    if (w > 0 && ((unsigned char)tmp[w - 1] & 0xC0) == 0xC0) {
        w--;
    }
    tmp[w] = 0;
    url_decode(tmp);
    const char *base = strrchr(tmp, '/');
    if (!base) {
        base = strrchr(tmp, '\\');
    }
    base = base ? base + 1 : tmp;
    if (!base[0] || !strcmp(base, ".") || !strcmp(base, "..")) {
        return 0;
    }
    strlcpy(out, base, n);
    return 1;
}

/* Read at most *left bytes. A socket timeout is retried, then reported.
 * Never asks for a byte past Content-Length. */
static int upload_recv(httpd_req_t *req, char *buf, size_t cap, int *left)
{
    if (*left <= 0) {
        return 0;
    }
    size_t want = cap < (size_t)*left ? cap : (size_t)*left;
    for (int attempt = 0; attempt < 3; attempt++) {
        int r = httpd_req_recv(req, buf, want);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (r <= 0) {
            return r;
        }
        *left -= r;
        return r;
    }
    return HTTPD_SOCK_ERR_TIMEOUT;
}

/* Read and drop the rest of the body, so the browser gets the reply instead of a reset. */
static void upload_drain(httpd_req_t *req, uint8_t *scratch, int *left)
{
    while (scratch && left && *left > 0) {
        int r = upload_recv(req, (char *)scratch, UP_IO, left);
        if (r <= 0) {
            break;
        }
    }
}

static esp_err_t upload_fail(httpd_req_t *req, uint8_t *scratch, int *left, const char *status,
                             const char *msg)
{
    upload_drain(req, scratch, left);
    set_status(req, status);
    return send_text(req, "text/plain", msg);
}

static esp_err_t handle_sdupload(httpd_req_t *req)
{
    if (s_up_stuck) {
        set_status(req, "503 Service Unavailable");
        return send_text(req, "text/plain",
                         TR("Прошлая запись на USB ещё не закончилась. Перезагрузите радио.",
                            "Previous USB write is still stuck. Restart the radio."));
    }
    if (!sd_available()) {
        set_status(req, "500 Internal Server Error");
        return send_text(req, "text/plain", TR("SD-карта недоступна", "SD card not available"));
    }
    const char *mnt = sd_write_mount();
    if (!mnt) {
        set_status(req, "500 Internal Server Error");
        return send_text(req, "text/plain", TR("Нет диска", "No disk mounted"));
    }
    int left = req->content_len;
    if (left <= 0 || left > 32 * 1024 * 1024) {
        set_status(req, "400 Bad Request");
        return send_text(req, "text/plain", TR("Пустой или слишком большой запрос", "empty or too large"));
    }
    uint8_t *scratch = up_alloc(UP_IO);
    char *hdr = up_alloc(1536);
    if (!scratch || !hdr) {
        ESP_LOGW(TAG, "upload: no RAM for buffers (psram %u int %u)",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        free(scratch);
        free(hdr);
        set_status(req, "500 Internal Server Error");
        return send_text(req, "text/plain", TR("Нет памяти", "Out of memory"));
    }
    int hn = 0;
    int found = 0;
    int preamble = 0; /* file bytes already read past the header, sitting at hdr[preamble] */
    while (left > 0 && hn < 1535 && !found) {
        int r = upload_recv(req, (char *)scratch, 256, &left);
        if (r <= 0) {
            free(scratch);
            free(hdr);
            set_status(req, "408 Request Timeout");
            return send_text(req, "text/plain", TR("Таймаут приёма заголовка", "Header receive timed out"));
        }
        int copy = r;
        if (hn + copy > 1535) {
            copy = 1535 - hn;
        }
        memcpy(hdr + hn, scratch, (size_t)copy);
        hn += copy;
        hdr[hn] = 0;
        char *end = strstr(hdr, "\r\n\r\n");
        if (end) {
            found = 1;
            preamble = (int)((end + 4) - hdr);
        }
    }
    char name[160] = {0};
    if (!found || !parse_upload_name(hdr, name, sizeof(name))) {
        esp_err_t err = upload_fail(req, scratch, &left, "400 Bad Request",
                                    TR("Не удалось разобрать имя файла", "Could not parse the file name"));
        free(scratch);
        free(hdr);
        return err;
    }
    /* File bytes end at CRLF + the opening boundary line. A bare "\r\n--" also
     * occurs inside MP3 frames, so the whole boundary is required. */
    char marker[180];
    int mlen = 0;
    {
        const char *eol = strstr(hdr, "\r\n");
        int bl = eol ? (int)(eol - hdr) : 0;
        if (bl <= 2 || bl > (int)sizeof(marker) - 3) {
            esp_err_t err = upload_fail(req, scratch, &left, "400 Bad Request",
                                       TR("Неверная граница multipart", "bad multipart boundary"));
            free(scratch);
            free(hdr);
            return err;
        }
        marker[0] = '\r';
        marker[1] = '\n';
        memcpy(marker + 2, hdr, (size_t)bl);
        mlen = bl + 2;
    }
    if (sd_music_vfs(name, s_up_path, sizeof(s_up_path)) != ESP_OK) {
        esp_err_t err = upload_fail(req, scratch, &left, "400 Bad Request",
                                    TR("Недопустимое имя файла", "Invalid file name"));
        free(scratch);
        free(hdr);
        return err;
    }
    char note[96];
    snprintf(note, sizeof(note), "USB upload %.80s", s_up_path);
    crash_note_set(note);
    sd_upload_set_busy(true);
    player_quiesce_storage();
    if (!up_ready()) {
        ESP_LOGW(TAG, "upload: writer not ready (psram %u int %u)",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        sd_upload_set_busy(false);
        crash_note_clear();
        esp_err_t err = upload_fail(req, scratch, &left, "500 Internal Server Error",
                                    TR("Не удалось запустить запись", "Could not start the writer"));
        free(scratch);
        free(hdr);
        return err;
    }
    s_up_err = 0;
    if (!up_call(UP_OP_OPEN, 0) || s_up_err) {
        ESP_LOGW(TAG, "upload: open %s failed err=%d stuck=%d", s_up_path, s_up_err, s_up_stuck);
        sd_upload_set_busy(false);
        crash_note_clear();
        if (!s_up_stuck) {
            upload_drain(req, scratch, &left);
        }
        free(scratch);
        free(hdr);
        set_status(req, s_up_stuck ? "504 Gateway Timeout" : "500 Internal Server Error");
        return send_text(req, "text/plain",
                         s_up_stuck ? TR("Запись на USB не ответила (таймаут)", "USB write timed out")
                                    : TR("Не удалось создать файл на USB. Нужен FAT32.",
                                         "Could not create the file on the USB stick. It must be FAT32."));
    }
    uint8_t *hold = up_alloc((size_t)mlen + UP_IO);
    if (!hold) {
        s_up_err = 1; /* close deletes the empty file */
        (void)up_call(UP_OP_CLOSE, 0);
        sd_upload_set_busy(false);
        crash_note_clear();
        esp_err_t err = upload_fail(req, scratch, &left, "500 Internal Server Error",
                                    TR("Нет памяти", "Out of memory"));
        free(scratch);
        free(hdr);
        return err;
    }
    int holdn = 0;
    if (preamble >= 0 && preamble < hn) {
        holdn = hn - preamble;
        if (holdn > mlen + UP_IO) {
            holdn = mlen + UP_IO;
        }
        if (holdn > 0) {
            memcpy(hold, hdr + preamble, (size_t)holdn);
        }
    }
    free(hdr);
    hdr = NULL;
    bool cut_done = false;
    bool feed_err = false;
    int64_t t0 = esp_timer_get_time();
    int total = 0;
    while (!cut_done && !feed_err && !s_up_err && (left > 0 || holdn > 0)) {
        if (left > 0 && holdn < mlen) {
            int r = upload_recv(req, (char *)scratch, UP_IO, &left);
            if (r <= 0) {
                feed_err = true;
                break;
            }
            if (holdn + r > mlen + UP_IO) {
                feed_err = true;
                break;
            }
            memcpy(hold + holdn, scratch, (size_t)r);
            holdn += r;
        } else if (left > 0 && holdn <= mlen + UP_IO - 1) {
            int space = mlen + UP_IO - holdn;
            int r = upload_recv(req, (char *)scratch, (size_t)space > UP_IO ? UP_IO : (size_t)space, &left);
            if (r <= 0) {
                feed_err = true;
                break;
            }
            memcpy(hold + holdn, scratch, (size_t)r);
            holdn += r;
        }
        int cut = -1;
        for (int i = 0; i + mlen <= holdn; i++) {
            if (hold[i] == '\r' && memcmp(hold + i, marker, (size_t)mlen) == 0) {
                cut = i;
                break;
            }
        }
        int wr = (cut >= 0) ? cut : (left > 0 ? holdn - (mlen - 1) : holdn);
        if (cut >= 0) {
            cut_done = true;
        }
        if (wr < 0) {
            wr = 0;
        }
        int off = 0;
        while (off < wr && !feed_err && !s_up_err) {
            int n = wr - off > UP_IO ? UP_IO : wr - off;
            memcpy(s_up_rx, hold + off, (size_t)n);
            if (!up_call(UP_OP_WRITE, n)) {
                feed_err = true;
                break;
            }
            off += n;
            total += n;
        }
        if (cut_done) {
            holdn = 0;
        } else {
            holdn -= wr;
            if (holdn > 0) {
                memmove(hold, hold + wr, (size_t)holdn);
            }
        }
        if (!cut_done && left == 0) {
            break;
        }
    }
    free(hold);
    if (!s_up_stuck) {
        if (!cut_done && !feed_err && !s_up_err) {
            feed_err = true; /* body ended without the closing boundary: drop the partial file */
        }
        if (feed_err) {
            s_up_err = s_up_err ? s_up_err : 1;
        }
        if (!up_call(UP_OP_CLOSE, 0)) {
            feed_err = true;
        }
    }
    while (left > 0 && !s_up_stuck) {
        int r = upload_recv(req, (char *)scratch, UP_IO, &left);
        if (r <= 0) {
            break;
        }
    }
    free(scratch);
    sd_upload_set_busy(false);
    int ms = (int)((esp_timer_get_time() - t0) / 1000);
    ESP_LOGI(TAG, "upload %s -> %s: %d B in %d ms err=%d feed=%d stuck=%d",
             name, s_up_path, total, ms, s_up_err, feed_err, s_up_stuck);
    if (s_up_stuck) {
        set_status(req, "504 Gateway Timeout");
        return send_text(req, "text/plain",
                         TR("Запись на USB не ответила. Радио можно перезагрузить.",
                            "USB write did not answer. Restart the radio if uploads stay stuck."));
    }
    if (feed_err || s_up_err) {
        crash_note_clear();
        set_status(req, feed_err ? "408 Request Timeout" : "500 Internal Server Error");
        return send_text(req, "text/plain",
                         feed_err ? TR("Таймаут приёма файла", "Timed out while receiving the file")
                                  : TR("Ошибка записи на USB (FAT32? место?)",
                                       "USB write failed (FAT32? disk full?)"));
    }
    crash_note_clear();
    sd_scan();
    sd_rebuild_stations();
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_dlna(httpd_req_t *req)
{
    char st[80];
    json_esc(dlna_status(), st, sizeof(st));
    char *j = malloc(4096);
    if (!j) {
        return send_text(req, "application/json", "{}");
    }
    int n = snprintf(j, 4096,
                     "{\"searching\":%s,\"busy\":%s,\"servers\":%s,\"status\":\"%s\","
                     "\"srv\":%d,\"idx\":%d,\"saved\":[",
                     dlna_searching() ? "true" : "false", dlna_busy() ? "true" : "false",
                     dlna_on_servers() ? "true" : "false", st, dlna_server_index(),
                     dlna_item_index());
    for (int i = 0; i < dlna_saved_count() && n < 3900; i++) {
        char ue[200];
        json_esc(dlna_saved_url(i), ue, sizeof(ue));
        n += snprintf(j + n, 4096 - (size_t)n, "%s{\"idx\":%d,\"url\":\"%s\"}", i ? "," : "", i, ue);
    }
    n += snprintf(j + n, 4096 - (size_t)n, "],\"list\":[");
    int cnt = dlna_list_count();
    for (int i = 0; i < cnt && n < 3900; i++) {
        char ne[80];
        json_esc(dlna_row_name(i), ne, sizeof(ne));
        n += snprintf(j + n, 4096 - (size_t)n,
                      "%s{\"idx\":%d,\"name\":\"%s\",\"folder\":%s,\"playing\":%s}", i ? "," : "", i,
                      ne, dlna_row_folder(i) ? "true" : "false",
                      dlna_row_playing(i) ? "true" : "false");
    }
    snprintf(j + n, 4096 - (size_t)n, "]}");
    esp_err_t e = send_text(req, "application/json; charset=utf-8", j);
    free(j);
    return e;
}

static esp_err_t handle_dlnascan(httpd_req_t *req)
{
    dlna_start_search();
    ui_enter_dlna();
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_dlnaopen(httpd_req_t *req)
{
    dlna_enter(query_int(req, "idx", 0));
    ui_enter_dlna();
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_dlnaup(httpd_req_t *req)
{
    dlna_go_up();
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_dlnaplay(httpd_req_t *req)
{
    dlna_play(query_int(req, "idx", 0));
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_dlnaadd(httpd_req_t *req)
{
    char u[160] = {0};
    query_get(req, "url", u, sizeof(u));
    if (!u[0]) {
        return send_text(req, "text/plain", TR("Пустой запрос", "empty"));
    }
    dlna_add_manual(u);
    ui_enter_dlna();
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_dlnadel(httpd_req_t *req)
{
    dlna_delete_saved(query_int(req, "idx", -1));
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_plain_ok(httpd_req_t *req)
{
    return send_ok(req);
}

static const uint8_t *find_mem(const uint8_t *hay, size_t hn, const uint8_t *ne, size_t nn)
{
    if (nn == 0 || hn < nn) {
        return NULL;
    }
    for (size_t i = 0; i + nn <= hn; i++) {
        if (memcmp(hay + i, ne, nn) == 0) {
            return hay + i;
        }
    }
    return NULL;
}

static esp_err_t handle_bgupload(httpd_req_t *req)
{
    int len = req->content_len;
    if (len <= 0 || len > 250000) {
        return send_text(req, "text/plain", TR("PNG слишком большой или пустой (макс. 200 КБ)", "PNG too big or empty (max 200KB)"));
    }
    uint8_t *buf = heap_caps_malloc((size_t)len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        return send_text(req, "text/plain", TR("Нет памяти", "NOMEM"));
    }
    int got = 0;
    while (got < len) {
        int r = httpd_req_recv(req, (char *)buf + got, (size_t)(len - got));
        if (r <= 0) {
            free(buf);
            return send_text(req, "text/plain", TR("Ошибка загрузки", "Upload error"));
        }
        got += r;
    }
    const uint8_t *body = find_mem(buf, (size_t)got, (const uint8_t *)"\r\n\r\n", 4);
    if (!body) {
        free(buf);
        return send_text(req, "text/plain", TR("Не удалось декодировать", "decode failed"));
    }
    body += 4;
    size_t body_n = (size_t)((buf + got) - body);
    const uint8_t *end = body + body_n;
    for (const uint8_t *p = end; p > body + 8; p--) {
        if (p[-4] == '\r' && p[-3] == '\n' && p[-2] == '-' && p[-1] == '-') {
            end = p - 4;
            break;
        }
    }
    size_t n = (size_t)(end - body);
    if (n < 33 || n > 200000) {
        free(buf);
        // keep the current wallpaper: a rejected upload used to delete it
        set_status(req, "400 Bad Request");
        return send_text(req, "text/plain", TR("PNG слишком большой или пустой (макс. 200 КБ)", "PNG too big or empty (max 200KB)"));
    }
    // write a temp file and swap: a partial write (SPIFFS full) left a corrupt bg.png
    FILE *f = fopen("/spiffs/bg.tmp", "wb");
    if (!f) {
        free(buf);
        set_status(req, "500 Internal Server Error");
        return send_text(req, "text/plain", TR("Ошибка записи", "write failed"));
    }
    size_t wr = fwrite(body, 1, n, f);
    int cl = fclose(f);
    free(buf);
    if (wr != (size_t)n || cl != 0) {
        unlink("/spiffs/bg.tmp");
        set_status(req, "500 Internal Server Error");
        return send_text(req, "text/plain", TR("Ошибка записи (SPIFFS заполнен?)", "write failed (SPIFFS full?)"));
    }
    unlink("/spiffs/bg.png");
    rename("/spiffs/bg.tmp", "/spiffs/bg.png");
    wallpaper_load();
    ui_redraw();
    return send_text(req, "text/plain", wallpaper_ready() ? "OK" : TR("Не удалось декодировать", "decode failed"));
}

static esp_err_t handle_bgdelete(httpd_req_t *req)
{
    wallpaper_clear();
    ui_redraw();
    return send_ok(req);
}

static esp_err_t handle_webbgupload(httpd_req_t *req)
{
    int len = req->content_len;
    if (len <= 0 || len > WEB_BG_MAX + 8000) {
        return send_text(req, "text/plain", TR("Файл больше 180 КБ", "File larger than 180 KB"));
    }
    uint8_t *buf = heap_caps_malloc((size_t)len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        return send_text(req, "text/plain", TR("Нет памяти", "NOMEM"));
    }
    int got = 0;
    while (got < len) {
        int r = httpd_req_recv(req, (char *)buf + got, (size_t)(len - got));
        if (r <= 0) {
            free(buf);
            return send_text(req, "text/plain", TR("Ошибка загрузки", "Upload error"));
        }
        got += r;
    }
    const uint8_t *body = find_mem(buf, (size_t)got, (const uint8_t *)"\r\n\r\n", 4);
    if (!body) {
        free(buf);
        return send_text(req, "text/plain", TR("Не разобрать файл", "Cannot parse the file"));
    }
    body += 4;
    const uint8_t *end = buf + got;
    for (const uint8_t *p = end; p > body + 8; p--) {
        if (p[-4] == '\r' && p[-3] == '\n' && p[-2] == '-' && p[-1] == '-') {
            end = p - 4;
            break;
        }
    }
    size_t n = (size_t)(end - body);
    const char *type = NULL;
    if (n < 32 || n > WEB_BG_MAX || !web_bg_kind(body, n, &type)) {
        free(buf);
        set_status(req, "400 Bad Request");
        return send_text(req, "text/plain", TR("Нужен JPG или PNG, до 180 КБ", "JPG or PNG needed, up to 180 KB"));
    }
    char path[40];
    char tmp[40];
    web_bg_paths(path, sizeof(path), tmp, sizeof(tmp));
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        free(buf);
        set_status(req, "500 Internal Server Error");
        return send_text(req, "text/plain", TR("Не записать", "Cannot write"));
    }
    size_t wr = fwrite(body, 1, n, f);
    int cl = fclose(f);
    free(buf);
    if (wr != n || cl != 0) {
        unlink(tmp);
        set_status(req, "500 Internal Server Error");
        return send_text(req, "text/plain", TR("Не хватило места", "Not enough space"));
    }
    unlink(path);
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        set_status(req, "500 Internal Server Error");
        return send_text(req, "text/plain", TR("Не записать", "Cannot write"));
    }
    if (!web_bg_from_file()) {
        return send_text(req, "text/plain", TR("Файл сохранён, но не открылся", "File saved but could not be opened"));
    }
    return send_text(req, "text/plain", "OK");
}

static esp_err_t handle_webbgreset(httpd_req_t *req)
{
    char path[40];
    char tmp[40];
    web_bg_paths(path, sizeof(path), tmp, sizeof(tmp));
    unlink(path);
    unlink(tmp);
    web_bg_from_embedded();
    return send_ok(req);
}

static esp_err_t send_ir_json(httpd_req_t *req)
{
    char *j = heap_caps_malloc(4096, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!j) {
        return send_text(req, "application/json", "{\"hw\":false,\"maps\":[]}");
    }
    ir_status_json(j, 4096);
    esp_err_t e = send_text(req, "application/json", j);
    free(j);
    return e;
}

static esp_err_t handle_ir(httpd_req_t *req)
{
    return send_ir_json(req);
}

static esp_err_t handle_irlearn(httpd_req_t *req)
{
    ir_set_learn(query_int(req, "on", 0) != 0);
    return send_ir_json(req);
}

static esp_err_t handle_irbind(httpd_req_t *req)
{
    char act[32];
    if (!query_get(req, "act", act, sizeof(act))) {
        set_status(req, "400 Bad Request");
        return send_text(req, "application/json", "{\"ok\":false}");
    }
    uint16_t addr = (uint16_t)query_int(req, "addr", 0);
    uint8_t cmd = (uint8_t)query_int(req, "cmd", 0);
    if (!ir_bind(addr, cmd, act)) {
        set_status(req, "400 Bad Request");
        return send_text(req, "application/json", "{\"ok\":false}");
    }
    return send_ir_json(req);
}

/* ---- firmware update from a LAN folder (netupd.c) ---- */
static esp_err_t send_upd_json(httpd_req_t *req)
{
    const size_t cap = 2048; /* release message: up to 700 bytes */
    char *j = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!j) {
        return send_text(req, "application/json", "{}");
    }
    netupd_json(j, cap);
    esp_err_t e = send_text(req, "application/json", j);
    heap_caps_free(j);
    return e;
}

static esp_err_t handle_upd(httpd_req_t *req)
{
    return send_upd_json(req);
}

static esp_err_t handle_updset(httpd_req_t *req)
{
    char url[256];
    query_get(req, "url", url, sizeof(url));
    netupd_set_url(url);
    return send_upd_json(req);
}

static esp_err_t handle_updcheck(httpd_req_t *req)
{
    netupd_check_now();
    return send_upd_json(req);
}

static esp_err_t handle_updinstall(httpd_req_t *req)
{
    if (!netupd_install()) {
        set_status(req, "409 Conflict");
    }
    return send_upd_json(req);
}

static esp_err_t handle_irdel(httpd_req_t *req)
{
    ir_delete(query_int(req, "i", -1));
    return send_ir_json(req);
}

static esp_err_t handle_update(httpd_req_t *req)
{
    player_stop();

    const esp_partition_t *dst = esp_ota_get_next_update_partition(NULL);
    if (!dst) {
        set_status(req, "500 Internal Server Error");
        return send_text(req, "text/plain", TR("Ошибка обновления! Нужны два OTA-раздела", "Update failed! Dual OTA partition required"));
    }
    int left = req->content_len;
    if (left <= 0) {
        set_status(req, "400 Bad Request");
        return send_text(req, "text/plain", TR("Пустой запрос", "empty"));
    }
    /* a multipart wrapper adds well under 4 KB; anything bigger does not fit the slot
     * (an old-layout radio getting a 5 MB-layout image): say so before writing */
    if ((size_t)left > dst->size + 4096) {
        set_status(req, "413 Payload Too Large");
        return send_text(req, "text/plain",
                         TR("Прошивка больше раздела памяти. Нужна однократная перепрошивка по USB: " NETUPD_FLASHER_URL,
                            "Firmware is larger than the slot. Reflash once over USB: " NETUPD_FLASHER_URL));
    }

    esp_ota_handle_t ota = 0;
    esp_err_t err = esp_ota_begin(dst, OTA_WITH_SEQUENTIAL_WRITES, &ota);
    if (err != ESP_OK) {
        set_status(req, "500 Internal Server Error");
        return send_text(req, "text/plain", esp_err_to_name(err));
    }

    /* Browser FormData wraps the .bin. Writing that wrapper breaks esp_ota_end.
     * Raw POST (Content-Type: application/octet-stream) starts at magic 0xE9. */
    char tmp[1024];
    int hn = 0;
    int raw = 0;
    int mp = 0;
    while (left > 0 && hn < (int)sizeof(tmp) - 1) {
        int r = httpd_req_recv(req, tmp + hn, 1);
        if (r <= 0) {
            esp_ota_abort(ota);
            set_status(req, "400 Bad Request");
            return send_text(req, "text/plain", TR("Неполная прошивка", "Incomplete firmware"));
        }
        left -= r;
        hn += r;
        if (hn >= 1 && (uint8_t)tmp[0] == 0xE9) {
            raw = 1;
            break;
        }
        if (hn >= 4 && memcmp(tmp + hn - 4, "\r\n\r\n", 4) == 0) {
            mp = 1;
            break;
        }
    }

    if (raw) {
        if (esp_ota_write(ota, tmp, (size_t)hn) != ESP_OK) {
            esp_ota_abort(ota);
            set_status(req, "500 Internal Server Error");
            return send_text(req, "text/plain", TR("Ошибка записи OTA", "OTA write failed"));
        }
        while (left > 0) {
            int want = left > (int)sizeof(tmp) ? (int)sizeof(tmp) : left;
            int r = httpd_req_recv(req, tmp, (size_t)want);
            if (r <= 0) {
                esp_ota_abort(ota);
                set_status(req, "400 Bad Request");
                return send_text(req, "text/plain", TR("Неполная прошивка", "Incomplete firmware"));
            }
            if (esp_ota_write(ota, tmp, (size_t)r) != ESP_OK) {
                esp_ota_abort(ota);
                set_status(req, "500 Internal Server Error");
                return send_text(req, "text/plain", TR("Ошибка записи OTA", "OTA write failed"));
            }
            left -= r;
        }
    } else if (mp) {
        char marker[136];
        int mlen = 0;
        tmp[hn] = 0;
        const char *eol = strstr(tmp, "\r\n");
        int bl = eol ? (int)(eol - tmp) : 0;
        if (bl <= 2 || bl > (int)sizeof(marker) - 3) {
            esp_ota_abort(ota);
            set_status(req, "400 Bad Request");
            return send_text(req, "text/plain", TR("Неверная граница multipart", "bad multipart boundary"));
        }
        marker[0] = '\r';
        marker[1] = '\n';
        memcpy(marker + 2, tmp, (size_t)bl);
        mlen = bl + 2;

        static uint8_t buf[1024];
        static uint8_t hold[1024 + 136];
        int holdn = 0;
        int done = 0;
        int saw_magic = 0;
        while (left > 0 && !done) {
            int want = left > (int)sizeof(buf) ? (int)sizeof(buf) : left;
            int r = httpd_req_recv(req, (char *)buf, (size_t)want);
            if (r <= 0) {
                esp_ota_abort(ota);
                set_status(req, "400 Bad Request");
                return send_text(req, "text/plain", TR("Неполная прошивка", "Incomplete firmware"));
            }
            left -= r;
            memcpy(hold + holdn, buf, (size_t)r);
            int tot = holdn + r;
            int cut = -1;
            for (int i = 0; i + mlen <= tot; i++) {
                if (hold[i] == '\r' && memcmp(hold + i, marker, (size_t)mlen) == 0) {
                    cut = i;
                    break;
                }
            }
            int wr = (cut >= 0) ? cut : tot - (mlen - 1);
            if (wr < 0) {
                wr = 0;
            }
            if (cut >= 0) {
                done = 1;
            }
            if (wr > 0) {
                uint8_t *p = hold;
                int n = wr;
                if (!saw_magic) {
                    int k = 0;
                    while (k < n && p[k] != 0xE9) {
                        k++;
                    }
                    if (k >= n) {
                        n = 0;
                    } else {
                        p += k;
                        n -= k;
                        saw_magic = 1;
                    }
                }
                if (n > 0 && esp_ota_write(ota, p, (size_t)n) != ESP_OK) {
                    esp_ota_abort(ota);
                    set_status(req, "500 Internal Server Error");
                    return send_text(req, "text/plain", TR("Ошибка записи OTA", "OTA write failed"));
                }
            }
            holdn = done ? 0 : tot - wr;
            memmove(hold, hold + wr, (size_t)holdn);
        }
        while (left > 0) {
            int r = httpd_req_recv(req, tmp, left > (int)sizeof(tmp) ? sizeof(tmp) : (size_t)left);
            if (r <= 0) {
                break;
            }
            left -= r;
        }
        if (!saw_magic) {
            esp_ota_abort(ota);
            set_status(req, "400 Bad Request");
            return send_text(req, "text/plain", TR("Это не образ ESP", "not an ESP image"));
        }
    } else {
        esp_ota_abort(ota);
        set_status(req, "400 Bad Request");
        return send_text(req, "text/plain", TR("Это не образ ESP", "not an ESP image"));
    }

    if (esp_ota_end(ota) != ESP_OK || esp_ota_set_boot_partition(dst) != ESP_OK) {
        set_status(req, "500 Internal Server Error");
        return send_text(req, "text/plain", TR("Ошибка завершения OTA", "OTA finalize failed"));
    }
    esp_err_t sent = send_text(req, "text/plain", "OK");
    schedule_restart(1200);
    return sent;
}

static const httpd_uri_t k_uris[] = {
    {.uri = "/", .method = HTTP_GET, .handler = handle_root},
    {.uri = "/save", .method = HTTP_POST, .handler = handle_setup_save},
    {.uri = "/webbg.jpg", .method = HTTP_GET, .handler = handle_webbg},
    {.uri = "/favicon.svg", .method = HTTP_GET, .handler = handle_favicon},
    {.uri = "/favicon.ico", .method = HTTP_GET, .handler = handle_favicon},
    {.uri = "/status", .method = HTTP_GET, .handler = handle_status},
    {.uri = "/wake", .method = HTTP_GET, .handler = handle_wake},
    {.uri = "/api/heap", .method = HTTP_GET, .handler = handle_heap},
    {.uri = "/api/features", .method = HTTP_GET, .handler = handle_features},
    {.uri = "/api/svc", .method = HTTP_GET, .handler = handle_svc},
    {.uri = "/play", .method = HTTP_GET, .handler = handle_play},
    {.uri = "/stop", .method = HTTP_GET, .handler = handle_stop},
    {.uri = "/srcpower", .method = HTTP_GET, .handler = handle_srcpower},
    {.uri = "/next", .method = HTTP_GET, .handler = handle_next},
    {.uri = "/prev", .method = HTTP_GET, .handler = handle_prev},
    {.uri = "/srcact", .method = HTTP_GET, .handler = handle_srcact},
    {.uri = "/vol", .method = HTTP_GET, .handler = handle_vol},
    {.uri = "/api/stations", .method = HTTP_GET, .handler = handle_stations},
    {.uri = "/add", .method = HTTP_GET, .handler = handle_add},
    {.uri = "/del", .method = HTTP_GET, .handler = handle_del},
    {.uri = "/setlogo", .method = HTTP_GET, .handler = handle_setlogo},
    {.uri = "/resetpreset", .method = HTTP_GET, .handler = handle_resetpreset},
    {.uri = "/savepreset", .method = HTTP_GET, .handler = handle_savepreset},
    {.uri = "/importstations", .method = HTTP_POST, .handler = handle_importstations},
    {.uri = "/wifisave", .method = HTTP_GET, .handler = handle_wifisave},
    {.uri = "/wifireset", .method = HTTP_GET, .handler = handle_wifireset},
    {.uri = "/api/wifilist", .method = HTTP_GET, .handler = handle_wifilist},
    {.uri = "/api/wifiadd", .method = HTTP_GET, .handler = handle_wifiadd},
    {.uri = "/api/wifidel", .method = HTTP_GET, .handler = handle_wifidel},
    {.uri = "/api/sleep", .method = HTTP_GET, .handler = handle_sleep},
    {.uri = "/api/backup", .method = HTTP_GET, .handler = handle_backup},
    {.uri = "/api/restore", .method = HTTP_POST, .handler = handle_restore},
    {.uri = "/api/settings", .method = HTTP_GET, .handler = handle_settings},
    {.uri = "/api/savesettings", .method = HTTP_GET, .handler = handle_savesettings},
    {.uri = "/api/brightness", .method = HTTP_GET, .handler = handle_brightness},
    {.uri = "/api/tone", .method = HTTP_GET, .handler = handle_tone},
    {.uri = "/api/hourchime", .method = HTTP_GET, .handler = handle_hourchime},
    {.uri = "/api/weather", .method = HTTP_GET, .handler = handle_weather},
    {.uri = "/api/saveweather", .method = HTTP_GET, .handler = handle_saveweather},
    {.uri = "/api/clock", .method = HTTP_GET, .handler = handle_clock},
    {.uri = "/api/log", .method = HTTP_GET, .handler = handle_log},
    {.uri = "/api/ya", .method = HTTP_GET, .handler = handle_ya},
    {.uri = "/api/au", .method = HTTP_GET, .handler = handle_au},
    {.uri = "/api/ja", .method = HTTP_GET, .handler = handle_ja},
    {.uri = "/api/touchcal", .method = HTTP_GET, .handler = handle_touchcal},
    {.uri = "/api/tzlist", .method = HTTP_GET, .handler = handle_tzlist},
    {.uri = "/api/tzset", .method = HTTP_GET, .handler = handle_tzset},
    {.uri = "/stedit", .method = HTTP_GET, .handler = handle_stedit},
    {.uri = "/stmove", .method = HTTP_GET, .handler = handle_stmove},
    {.uri = "/api/clockset", .method = HTTP_GET, .handler = handle_clockset},
    {.uri = "/api/alarmsave", .method = HTTP_GET, .handler = handle_alarmsave},
    {.uri = "/api/rbsearch", .method = HTTP_GET, .handler = handle_rbsearch},
    {.uri = "/api/rbpage", .method = HTTP_GET, .handler = handle_rbpage},
    {.uri = "/api/rbmark", .method = HTTP_GET, .handler = handle_rbmark},
    {.uri = "/api/rbadd", .method = HTTP_GET, .handler = handle_rbadd},
    {.uri = "/mqttstatus", .method = HTTP_GET, .handler = handle_mqttstatus},
    {.uri = "/mqttsave", .method = HTTP_GET, .handler = handle_mqttsave},
    {.uri = "/mqttdiscovery", .method = HTTP_GET, .handler = handle_mqttdiscovery},
    {.uri = "/api/fm", .method = HTTP_GET, .handler = handle_fm},
    {.uri = "/fm", .method = HTTP_GET, .handler = handle_fmtune},
    {.uri = "/fmseek", .method = HTTP_GET, .handler = handle_fmseek},
    {.uri = "/fmon", .method = HTTP_GET, .handler = handle_fmon},
    {.uri = "/fmoff", .method = HTTP_GET, .handler = handle_fmoff},
    {.uri = "/fmscan", .method = HTTP_GET, .handler = handle_fmscan},
    {.uri = "/fmstar", .method = HTTP_GET, .handler = handle_fmstar},
    {.uri = "/fmfav", .method = HTTP_GET, .handler = handle_fmfav},
    {.uri = "/fmfavdel", .method = HTTP_GET, .handler = handle_fmfavdel},
    {.uri = "/fmscango", .method = HTTP_GET, .handler = handle_fmscango},
    {.uri = "/api/bt", .method = HTTP_GET, .handler = handle_bt},
    {.uri = "/bton", .method = HTTP_GET, .handler = handle_bton},
    {.uri = "/btoff", .method = HTTP_GET, .handler = handle_btoff},
    {.uri = "/btcmd", .method = HTTP_GET, .handler = handle_btcmd},
    {.uri = "/api/sdlist", .method = HTTP_GET, .handler = handle_sdlist},
    {.uri = "/sdopen", .method = HTTP_GET, .handler = handle_sdopen},
    {.uri = "/sdrescan", .method = HTTP_GET, .handler = handle_sdrescan},
    {.uri = "/sddelete", .method = HTTP_GET, .handler = handle_sddelete},
    {.uri = "/playsd", .method = HTTP_GET, .handler = handle_playsd},
    {.uri = "/sdupload", .method = HTTP_POST, .handler = handle_sdupload},
    {.uri = "/api/dlna", .method = HTTP_GET, .handler = handle_dlna},
    {.uri = "/dlnascan", .method = HTTP_GET, .handler = handle_dlnascan},
    {.uri = "/dlnaopen", .method = HTTP_GET, .handler = handle_dlnaopen},
    {.uri = "/dlnaup", .method = HTTP_GET, .handler = handle_dlnaup},
    {.uri = "/dlnaplay", .method = HTTP_GET, .handler = handle_dlnaplay},
    {.uri = "/dlnaadd", .method = HTTP_GET, .handler = handle_dlnaadd},
    {.uri = "/dlnadel", .method = HTTP_GET, .handler = handle_dlnadel},
    {.uri = "/bgupload", .method = HTTP_POST, .handler = handle_bgupload},
    {.uri = "/bgdelete", .method = HTTP_GET, .handler = handle_bgdelete},
    {.uri = "/webbgupload", .method = HTTP_POST, .handler = handle_webbgupload},
    {.uri = "/webbgreset", .method = HTTP_GET, .handler = handle_webbgreset},
    {.uri = "/api/ir", .method = HTTP_GET, .handler = handle_ir},
    {.uri = "/api/irlearn", .method = HTTP_GET, .handler = handle_irlearn},
    {.uri = "/api/irbind", .method = HTTP_GET, .handler = handle_irbind},
    {.uri = "/api/irdel", .method = HTTP_GET, .handler = handle_irdel},
    {.uri = "/update", .method = HTTP_POST, .handler = handle_update},
    {.uri = "/api/upd", .method = HTTP_GET, .handler = handle_upd},
    {.uri = "/api/updset", .method = HTTP_GET, .handler = handle_updset},
    {.uri = "/api/updcheck", .method = HTTP_GET, .handler = handle_updcheck},
    {.uri = "/api/updinstall", .method = HTTP_GET, .handler = handle_updinstall},
};

static void preload_pages(void)
{
    if (!web_bg_from_file()) {
        web_bg_from_embedded();
    }
    s_page_len = (size_t)(main_html_gz_end - main_html_gz_start);
    s_page_ram = heap_caps_malloc(s_page_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_page_ram) {
        memcpy(s_page_ram, main_html_gz_start, s_page_len);
    } else {
        s_page_len = 0;
    }
}

/* ---- setup portal: captive DNS + redirect, so phones open the page by themselves and do
 * not drop the "no internet" network. Every DNS A query is answered with 192.168.4.1. */
static void captive_dns_task(void *arg)
{
    (void)arg;
    int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s < 0) {
        ESP_LOGE(TAG, "dns socket");
        vTaskDelete(NULL);
        return;
    }
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (bind(s, (struct sockaddr *)&a, sizeof(a)) != 0) {
        ESP_LOGE(TAG, "dns bind");
        close(s);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "captive DNS on :53");
    uint8_t b[512];
    for (;;) {
        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        int n = recvfrom(s, b, sizeof(b) - 16, 0, (struct sockaddr *)&from, &fl);
        if (n < 12 || (b[2] & 0x80) || b[4] != 0 || b[5] == 0) {
            continue;  /* not a query / no question */
        }
        int q = 12;
        while (q < n && b[q] != 0) {
            if ((b[q] & 0xC0) != 0) {
                q = n;  /* compressed name in a query: give up */
                break;
            }
            q += b[q] + 1;
        }
        if (q + 5 > n) {
            continue;
        }
        q += 1;  /* zero label */
        uint16_t qtype = (uint16_t)((b[q] << 8) | b[q + 1]);
        q += 4;  /* qtype + qclass */
        b[2] = 0x84 | (b[2] & 0x01);  /* response, authoritative, keep RD */
        b[3] = 0x80;                  /* RA, no error */
        b[4] = 0; b[5] = 1;           /* one question */
        b[6] = 0; b[7] = 0;
        b[8] = 0; b[9] = 0;
        b[10] = 0; b[11] = 0;
        int len = q;
        if (qtype == 1 /* A */) {
            static const uint8_t ans[16] = {0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 192, 168, 4, 1};
            memcpy(b + len, ans, sizeof(ans));
            len += sizeof(ans);
            b[7] = 1;
        }
        sendto(s, b, len, 0, (struct sockaddr *)&from, fl);
    }
}

static esp_err_t captive_redirect(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}

static void captive_start(void)
{
    static bool started;
    if (started) {
        return;
    }
    started = true;
    /* setup mode only: nothing else runs, so the stack comes from the heap then */
    if (xTaskCreatePinnedToCore(captive_dns_task, "capdns", 3584, NULL, 3, NULL, tskNO_AFFINITY) != pdPASS) {
        ESP_LOGE(TAG, "captive DNS task: no RAM");
    }
    httpd_register_err_handler(s_httpd, HTTPD_404_NOT_FOUND, captive_redirect);
}

esp_err_t web_start(bool setup_mode)
{
    log_tap_install();
    s_setup_mode = setup_mode;
    if (!setup_mode) {
        rb_start();
        preload_pages();
    }
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = 80;
    cfg.max_uri_handlers = sizeof(k_uris) / sizeof(k_uris[0]) + 4 + 8; /* + DLNA renderer */
    cfg.stack_size = 8192;
    /* One server task. 3 sockets dropped a plain GET while an upload was open. */
    cfg.max_open_sockets = 7;
    /* Stack must be internal: response headers live there, and Wi-Fi DMA
     * stalls forever on a PSRAM pointer. I2S DMA is small enough that 8 KB fits. */
    cfg.task_caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    cfg.task_priority = NR_PRIO_WEB;
    cfg.core_id = NR_CORE_WEB;
    cfg.lru_purge_enable = true;
    cfg.recv_wait_timeout = 8;
    cfg.send_wait_timeout = 10;
    esp_err_t err = httpd_start(&s_httpd, &cfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "httpd internal stack fail %s (int %u), psram stack",
                 esp_err_to_name(err), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        cfg.task_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
        cfg.core_id = tskNO_AFFINITY;
        err = httpd_start(&s_httpd, &cfg);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd start failed %s (int heap %u)", esp_err_to_name(err),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        return ESP_FAIL;
    }
    for (size_t i = 0; i < sizeof(k_uris) / sizeof(k_uris[0]); i++) {
        httpd_register_uri_handler(s_httpd, &k_uris[i]);
    }
    if (setup_mode) {
        captive_start();  /* phones: "sign in to network" opens the setup page */
    } else {
        netupd_start();
        mdns_lite_start();  /* http://necradio.local/ */
        if (dlna_renderer_start(s_httpd) != ESP_OK) {
            ESP_LOGW(TAG, "DLNA renderer not started");
        }
    }
    ESP_LOGI(TAG, "http:// on :80  %u routes int=%u dma=%u",
             (unsigned)(sizeof(k_uris) / sizeof(k_uris[0])),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA));
    return ESP_OK;
}
