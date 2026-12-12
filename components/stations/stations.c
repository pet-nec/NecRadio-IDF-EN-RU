#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <sys/stat.h>
#include "stations.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_spiffs.h"
#include "nvs.h"
#include "nr_lang.h"

#include <unistd.h>

static const char *TAG = "stations";

extern const char preset_stations_txt_start[] asm("_binary_preset_stations_txt_start");
extern const char preset_stations_txt_end[] asm("_binary_preset_stations_txt_end");

typedef struct {
    char name[96];
    char url[384];
    char logo[256];
} station_t;

/* big lists live in PSRAM: internal RAM is needed by WiFi, lwIP and DMA */
EXT_RAM_BSS_ATTR static station_t s_st[STATIONS_MAX];
static int s_n;
static int s_cur;

/* The list is changed by the web server (add/del/logo/rescan), the USB host task (stick
 * plugged) and SD rescans at the same time: two appends could both pass s_n < MAX and
 * write past the array. All mutators run under one recursive lock; callers that do
 * several steps (drop SD entries + add them again) can hold it via stations_lock(). */
static SemaphoreHandle_t s_st_mu;
static portMUX_TYPE s_st_mu_init = portMUX_INITIALIZER_UNLOCKED;

void stations_lock(void)
{
    if (!s_st_mu) {
        SemaphoreHandle_t m = xSemaphoreCreateRecursiveMutex();
        portENTER_CRITICAL(&s_st_mu_init);
        if (!s_st_mu) {
            s_st_mu = m;
            m = NULL;
        }
        portEXIT_CRITICAL(&s_st_mu_init);
        if (m) {
            vSemaphoreDelete(m);
        }
    }
    xSemaphoreTakeRecursive(s_st_mu, portMAX_DELAY);
}

void stations_unlock(void)
{
    xSemaphoreGiveRecursive(s_st_mu);
}

static void sanitize_url(char *url)
{
    size_t n = strlen(url);
    while (n && (url[n - 1] == ' ' || url[n - 1] == '\r' || url[n - 1] == '\t')) {
        url[--n] = 0;
    }
    while (n >= 3 && strcmp(url + n - 3, "%20") == 0) {
        n -= 3;
        url[n] = 0;
        while (n && url[n - 1] == ' ') {
            url[--n] = 0;
        }
    }
}

static bool http_url(const char *s)
{
    return strncmp(s, "http://", 7) == 0 || strncmp(s, "https://", 8) == 0;
}

static bool skip_line(const char *s)
{
    return s[0] == 0 || s[0] == '#' || (s[0] == '/' && s[1] == '/');
}

/* stations.txt is one field per line and the loader skips lines starting with '#'
 * or '//': keep every field on one line and never start a name with those, otherwise
 * "#1 Hits" vanished on reload and all following stations shifted by one field. */
static void one_line(char *s)
{
    for (; *s; s++) {
        if (*s == '\r' || *s == '\n' || *s == '\t') {
            *s = ' ';
        }
    }
}

static void fill_st(station_t *e, const char *name, const char *url)
{
    char nm[sizeof(s_st[0].name)];
    if (name[0] == '#') {
        snprintf(nm, sizeof(nm), "â%s", name + 1);  // "#1 Hits" -> "No1 Hits" (U+2116)
    } else if (name[0] == '/' && name[1] == '/') {
        snprintf(nm, sizeof(nm), "|%s", name + 1);
    } else {
        strlcpy(nm, name, sizeof(nm));
    }
    one_line(nm);
    strlcpy(e->name, nm, sizeof(e->name));
    strlcpy(e->url, url, sizeof(e->url));
    one_line(e->url);
    sanitize_url(e->url);
}

static void append_st(const char *name, const char *url, const char *logo)
{
    if (!name[0] || !url[0] || s_n >= STATIONS_MAX) {
        return;
    }
    char nm[sizeof(s_st[0].name)];
    if (name[0] == '#') {
        snprintf(nm, sizeof(nm), "\xE2\x84\x96%s", name + 1);  // "#1 Hits" -> "No1 Hits" (U+2116)
    } else if (name[0] == '/' && name[1] == '/') {
        snprintf(nm, sizeof(nm), "|%s", name + 1);
    } else {
        strlcpy(nm, name, sizeof(nm));
    }
    one_line(nm);
    strlcpy(s_st[s_n].name, nm, sizeof(s_st[s_n].name));
    strlcpy(s_st[s_n].url, url, sizeof(s_st[s_n].url));
    one_line(s_st[s_n].url);
    sanitize_url(s_st[s_n].url);
    strlcpy(s_st[s_n].logo, logo ? logo : "", sizeof(s_st[s_n].logo));
    one_line(s_st[s_n].logo);
    s_n++;
}

static void load_from_text(const char *text, size_t len)
{
    char line[384];
    size_t i = 0;
    char name[96] = {0};
    char url[384] = {0};
    int field = 0;

    s_n = 0;
    while (i <= len && s_n < STATIONS_MAX) {
        size_t k = 0;
        while (i < len && text[i] != '\n' && k + 1 < sizeof(line)) {
            line[k++] = text[i++];
        }
        if (i < len && text[i] == '\n') {
            i++;
        }
        line[k] = 0;
        if (k && line[k - 1] == '\r') {
            line[--k] = 0;
        }
        /* trim */
        char *s = line;
        while (*s == ' ' || *s == '\t') {
            s++;
        }
        size_t L = strlen(s);
        while (L && (s[L - 1] == ' ' || s[L - 1] == '\t')) {
            s[--L] = 0;
        }

        if (skip_line(s)) {
            if (field == 2) {
                append_st(name, url, "");
                field = 0;
            }
            if (i >= len) {
                break;
            }
            continue;
        }

        if (field == 0) {
            strlcpy(name, s, sizeof(name));
            field = 1;
        } else if (field == 1) {
            /* "mqtt:<request>": a station Home Assistant starts (player_play_index) */
            if (!http_url(s) && strncmp(s, "mqtt:", 5) != 0) {
                strlcpy(name, s, sizeof(name));
                field = 1;
                if (i >= len) {
                    break;
                }
                continue;
            }
            strlcpy(url, s, sizeof(url));
            field = 2;
        } else {
            char logo[256] = {0};
            if (strncmp(s, "logo:", 5) == 0) {
                strlcpy(logo, s + 5, sizeof(logo));
            } else if (http_url(s)) {
                strlcpy(logo, s, sizeof(logo));
            } else {
                append_st(name, url, "");
                strlcpy(name, s, sizeof(name));
                field = 1;
                if (i >= len) {
                    break;
                }
                continue;
            }
            append_st(name, url, logo);
            field = 0;
        }
        if (i >= len) {
            break;
        }
    }
    if (field == 2) {
        append_st(name, url, "");
    }
}

static bool load_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 64 * 1024) {
        fclose(f);
        return false;
    }
    char *buf = malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return false;
    }
    size_t n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[n] = 0;
    load_from_text(buf, n);
    free(buf);
    return s_n > 0;
}

/* Where the user's list lives. /spiffs is rewritten from data/ on every flash, so the
 * stations added by hand or from Find came back as the preset after each flashing.
 * /user is its own partition ("userdata") that flashing does not touch. */
static const char *s_dir = "/spiffs";
static void stations_save_locked(void);

static void st_path(char *out, size_t n, const char *name)
{
    snprintf(out, n, "%s/%s", s_dir, name);
}

static esp_err_t stations_init_locked(void)
{
    esp_vfs_spiffs_conf_t conf = {
        .base_path = "/spiffs",
        .partition_label = "spiffs",
        .max_files = 8,
        .format_if_mount_failed = true,
    };
    esp_err_t err = esp_vfs_spiffs_register(&conf);
    esp_vfs_spiffs_conf_t uconf = {
        .base_path = "/user",
        .partition_label = "userdata",
        .max_files = 4,
        .format_if_mount_failed = true,  /* first boot: empty partition gets formatted */
    };
    esp_err_t uerr = esp_vfs_spiffs_register(&uconf);
    if (uerr == ESP_OK) {
        s_dir = "/user";
    } else {
        ESP_LOGW(TAG, "userdata partition: %s (list kept in /spiffs, lost on reflash)",
                 esp_err_to_name(uerr));
    }
    if (err == ESP_OK || uerr == ESP_OK) {
        struct stat stt;
        char txt[40], tmp[40];
        st_path(txt, sizeof(txt), "stations.txt");
        st_path(tmp, sizeof(tmp), "stations.tmp");
        if (stat(txt, &stt) != 0 && stat(tmp, &stt) == 0) {
            rename(tmp, txt);  // power cut during save
        }
        if (load_file(txt)) {
            ESP_LOGI(TAG, "loaded %d from %s", s_n, txt);
        } else if (uerr == ESP_OK && err == ESP_OK && load_file("/spiffs/stations.txt")) {
            ESP_LOGI(TAG, "loaded %d from old /spiffs/stations.txt, moving to %s", s_n, txt);
            stations_save_locked();
        } else if (err == ESP_OK && load_file("/spiffs/preset_stations.txt")) {
            ESP_LOGI(TAG, "loaded %d from preset_stations.txt", s_n);
        }
    } else {
        ESP_LOGW(TAG, "SPIFFS mount: %s (using firmware preset)", esp_err_to_name(err));
    }

    if (s_n == 0) {
        size_t n = (size_t)(preset_stations_txt_end - preset_stations_txt_start);
        load_from_text(preset_stations_txt_start, n);
        ESP_LOGI(TAG, "loaded %d from firmware preset (data/preset_stations.txt)", s_n);
        if ((err == ESP_OK || uerr == ESP_OK) && s_n > 0) {
            stations_save_locked();
        }
    }

    for (int i = 0; i < s_n; i++) {
        ESP_LOGI(TAG, "  %d %s  %s", i, s_st[i].name, s_st[i].url);
    }
    return s_n > 0 ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t stations_init(void)
{
    stations_lock();
    esp_err_t r = stations_init_locked();
    stations_unlock();
    return r;
}

int stations_count(void)
{
    return s_n;
}

int stations_current(void)
{
    return s_cur;
}

const char *stations_name(int idx)
{
    if (idx < 0 || idx >= s_n) {
        return "";
    }
    return s_st[idx].name;
}

const char *stations_url(int idx)
{
    if (idx < 0 || idx >= s_n) {
        return "";
    }
    return s_st[idx].url;
}

const char *stations_logo(int idx)
{
    if (idx < 0 || idx >= s_n) {
        return "";
    }
    return s_st[idx].logo;
}

static bool write_station_list(FILE *f, int with_header)
{
    if (with_header) {
        if (fprintf(f, TR("# 1. название станции\n# 2. URL потока\n# 3. URL логотипа (пусто, если нет)\n",
           "# 1. station name\n# 2. stream URL\n# 3. logo URL (empty if none)\n")) < 0) {
            return false;
        }
    }
    for (int i = 0; i < s_n; i++) {
        if (strncmp(s_st[i].url, "sd:", 3) == 0) {
            continue;
        }
        const char *logo = http_url(s_st[i].logo) ? s_st[i].logo : "";
        if (fprintf(f, "%s\n%s\n%s\n", s_st[i].name, s_st[i].url, logo) < 0) {
            return false;
        }
    }
    return true;
}

static bool write_station_path(const char *txt, const char *tmp, int with_header)
{
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        return false;
    }
    bool ok = write_station_list(f, with_header);
    if (fclose(f) != 0) {
        ok = false;
    }
    if (!ok) {
        remove(tmp);
        return false;
    }
    remove(txt);
    return rename(tmp, txt) == 0;
}

static void stations_save_locked(void)
{
    char txt[48], tmp[48];
    st_path(txt, sizeof(txt), "stations.txt");
    st_path(tmp, sizeof(tmp), "stations.tmp");
    if (!write_station_path(txt, tmp, 0)) {
        ESP_LOGE(TAG, "save stations.txt failed");
    }
}

int stations_export_text(char *buf, int cap)
{
    if (!buf || cap < 64) {
        return 0;
    }
    stations_lock();
    int w = snprintf(buf, cap, TR("# 1. название станции\n# 2. URL потока\n# 3. URL логотипа (пусто, если нет)\n",
           "# 1. station name\n# 2. stream URL\n# 3. logo URL (empty if none)\n"));
    for (int i = 0; i < s_n && w > 0 && w < cap - 8; i++) {
        if (strncmp(s_st[i].url, "sd:", 3) == 0) {
            continue;
        }
        const char *logo = http_url(s_st[i].logo) ? s_st[i].logo : "";
        w += snprintf(buf + w, (size_t)(cap - w), "%s\n%s\n%s\n", s_st[i].name, s_st[i].url, logo);
    }
    stations_unlock();
    if (w < 0 || w >= cap) {
        buf[cap - 1] = 0;
        return cap - 1;
    }
    return w;
}

int stations_import_text(const char *text, size_t len)
{
    if (!text || len == 0 || len > 64 * 1024) {
        return -1;
    }
    stations_lock();
    int old_n = s_n;
    int old_cur = s_cur;
    station_t *bak = heap_caps_malloc(sizeof(s_st), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!bak) {
        bak = malloc(sizeof(s_st));
    }
    if (!bak) {
        stations_unlock();
        return -1;
    }
    memcpy(bak, s_st, sizeof(s_st));
    load_from_text(text, len);
    if (s_n <= 0) {
        memcpy(s_st, bak, sizeof(s_st));
        s_n = old_n;
        s_cur = old_cur;
        free(bak);
        stations_unlock();
        return -1;
    }
    for (int i = 0; i < old_n && s_n < STATIONS_MAX; i++) {
        if (strncmp(bak[i].url, "sd:", 3) == 0) {
            s_st[s_n++] = bak[i];
        }
    }
    s_cur = 0;
    stations_save_locked();
    int n = s_n;
    free(bak);
    stations_unlock();
    ESP_LOGI(TAG, "imported %d stations from file", n);
    return n;
}

bool stations_save_as_preset(void)
{
    stations_lock();
    char txt[48], tmp[48];
    st_path(txt, sizeof(txt), "preset_stations.txt");
    st_path(tmp, sizeof(tmp), "preset.tmp");
    bool ok = write_station_path(txt, tmp, 1);
    if (ok && strcmp(s_dir, "/spiffs") != 0) {
        write_station_path("/spiffs/preset_stations.txt", "/spiffs/preset.tmp", 1);
    }
    stations_unlock();
    if (ok) {
        ESP_LOGI(TAG, "saved %d stations as preset", s_n);
    } else {
        ESP_LOGE(TAG, "save preset failed");
    }
    return ok;
}

void stations_save(void)
{
    stations_lock();
    stations_save_locked();
    stations_unlock();
}

static void stations_drop_sd_locked(void)
{
    int w = 0;
    for (int i = 0; i < s_n; i++) {
        if (strncmp(s_st[i].url, "sd:", 3) == 0) {
            continue;
        }
        if (w != i) {
            s_st[w] = s_st[i];
        }
        w++;
    }
    s_n = w;
    if (s_cur >= s_n) {
        s_cur = s_n ? s_n - 1 : 0;
    }
}

void stations_drop_sd(void)
{
    stations_lock();
    stations_drop_sd_locked();
    stations_unlock();
}

static bool stations_add_nosave_locked(const char *name, const char *url, const char *logo)
{
    if (!name || !url || !name[0] || !url[0] || s_n >= STATIONS_MAX) {
        return false;
    }
    append_st(name, url, logo ? logo : "");
    return true;
}

bool stations_add_nosave(const char *name, const char *url, const char *logo)
{
    stations_lock();
    bool r = stations_add_nosave_locked(name, url, logo);
    stations_unlock();
    return r;
}

static bool stations_add_locked(const char *name, const char *url, const char *logo)
{
    if (!stations_add_nosave(name, url, logo)) {
        return false;
    }
    stations_save();
    return true;
}

bool stations_add(const char *name, const char *url, const char *logo)
{
    stations_lock();
    bool r = stations_add_locked(name, url, logo);
    stations_unlock();
    return r;
}

static bool stations_del_locked(int idx)
{
    if (idx < 0 || idx >= s_n) {
        return false;
    }
    for (int i = idx; i < s_n - 1; i++) {
        s_st[i] = s_st[i + 1];
    }
    s_n--;
    if (idx < s_cur) {
        s_cur--;  // same station stays current
    } else if (s_cur >= s_n) {
        s_cur = s_n ? s_n - 1 : 0;
    }
    stations_save();
    return true;
}

bool stations_del(int idx)
{
    stations_lock();
    bool r = stations_del_locked(idx);
    stations_unlock();
    return r;
}

static bool stations_set_logo_locked(int idx, const char *logo)
{
    if (idx < 0 || idx >= s_n) {
        return false;
    }
    strlcpy(s_st[idx].logo, logo ? logo : "", sizeof(s_st[idx].logo));
    stations_save();
    return true;
}

bool stations_set_logo(int idx, const char *logo)
{
    stations_lock();
    bool r = stations_set_logo_locked(idx, logo);
    stations_unlock();
    return r;
}

static void stations_reset_preset_locked(void)
{
    char st[48], pr[48];
    st_path(st, sizeof(st), "stations.txt");
    st_path(pr, sizeof(pr), "preset_stations.txt");
    unlink(st);
    s_n = 0;
    s_cur = 0;
    if (load_file(pr)) {
        ESP_LOGI(TAG, "reset: %d from saved preset %s", s_n, pr);
    } else if (load_file("/spiffs/preset_stations.txt")) {
        ESP_LOGI(TAG, "reset: %d from SPIFFS preset", s_n);
    } else {
        size_t n = (size_t)(preset_stations_txt_end - preset_stations_txt_start);
        load_from_text(preset_stations_txt_start, n);
        ESP_LOGI(TAG, "reset: %d from firmware preset", s_n);
    }
    if (s_n > 0) {
        stations_save();
    }
}

void stations_reset_preset(void)
{
    stations_lock();
    stations_reset_preset_locked();
    stations_unlock();
}

bool stations_is_stream(int idx)
{
    if (idx < 0 || idx >= s_n) {
        return false;
    }
    return strncmp(s_st[idx].url, "sd:", 3) != 0;
}

int stations_boot_index(void)
{
    nvs_handle_t nvs;
    if (nvs_open("necradio", NVS_READONLY, &nvs) == ESP_OK) {
        int32_t src = -1, st = -1;
        nvs_get_i32(nvs, "lastSrc", &src);
        nvs_get_i32(nvs, "lastSt", &st);
        char url[384] = {0};
        size_t n = sizeof(url);
        nvs_get_str(nvs, "lastUrl", url, &n);
        nvs_close(nvs);

        if (url[0]) {
            for (int i = 0; i < s_n; i++) {
                if (stations_is_stream(i) && strcmp(s_st[i].url, url) == 0) {
                    s_cur = i;
                    ESP_LOGI(TAG, "boot lastUrl %s", s_st[i].name);
                    return i;
                }
            }
        }
        if (src == 0 && st >= 0 && st < s_n && stations_is_stream(st)) {
            s_cur = st;
            ESP_LOGI(TAG, "boot lastSt %d %s", st, s_st[st].name);
            return st;
        }
    }
    for (int i = 0; i < s_n; i++) {
        if (stations_is_stream(i)) {
            s_cur = i;
            return i;
        }
    }
    s_cur = 0;
    return 0;
}

int stations_step(int dir)
{
    if (s_n <= 0) {
        return 0;
    }
    int i = s_cur;
    for (int n = 0; n < s_n; n++) {
        i = (i + dir + s_n) % s_n;
        if (stations_is_stream(i)) {
            s_cur = i;
            return i;
        }
    }
    return s_cur;
}

void stations_remember(int idx)
{
    if (idx < 0 || idx >= s_n) {
        return;
    }
    s_cur = idx;
    /* Do not nvs_commit here: flash write + QSPI flush on tap brownout-resets the S3. */
}

/* Web "Manage": change name and stream URL of one station (logo untouched). */
bool stations_edit(int idx, const char *name, const char *url)
{
    if (!name || !url) {
        return false;
    }
    char nm[sizeof(s_st[0].name)];
    char u[sizeof(s_st[0].url)];
    strlcpy(nm, name, sizeof(nm));
    strlcpy(u, url, sizeof(u));
    one_line(nm);
    one_line(u);
    if (!nm[0] || !u[0]) {
        return false;
    }
    stations_lock();
    bool ok = idx >= 0 && idx < s_n;
    if (ok) {
        fill_st(&s_st[idx], nm, u);
        stations_save();
    }
    stations_unlock();
    return ok;
}

/* Index of station i after moving 'from' to position 'to' (others shift by one). */
int stations_moved_index(int i, int from, int to)
{
    if (i == from) {
        return to;
    }
    if (from < to && i > from && i <= to) {
        return i - 1;
    }
    if (to < from && i >= to && i < from) {
        return i + 1;
    }
    return i;
}

/* Web "Manage": put station 'from' at position 'to'; the current one stays current. */
bool stations_move(int from, int to)
{
    stations_lock();
    bool ok = from >= 0 && from < s_n && to >= 0 && to < s_n && from != to;
    if (ok) {
        station_t tmp = s_st[from];
        if (from < to) {
            memmove(&s_st[from], &s_st[from + 1], (size_t)(to - from) * sizeof(station_t));
        } else {
            memmove(&s_st[to + 1], &s_st[to], (size_t)(from - to) * sizeof(station_t));
        }
        s_st[to] = tmp;
        s_cur = stations_moved_index(s_cur, from, to);
        stations_save();
    }
    stations_unlock();
    return ok;
}
