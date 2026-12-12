#include "clock.h"

#include "app_cores.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_sntp.h"
#include "nvs.h"
#include "nr_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "weather.h"
#include "nr_lang.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

static const char *TAG = "clock";

static bool s_synced;
static volatile int s_time_src; /* 0 none, 1 NTP, 2 set by hand (web) */

static void ntp_synced_cb(struct timeval *tv)
{
    (void)tv;
    s_synced = true;
    s_time_src = 1;
}
static char s_tz_posix[48] = "CET-1CEST,M3.5.0,M10.5.0/3";
static char s_tz_name[48] = "Europe/Rome";

static bool json_quoted(const char *j, const char *key, char *out, size_t n)
{
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\":\"", key);
    const char *p = strstr(j, pat);
    if (!p) {
        return false;
    }
    p += strlen(pat);
    size_t w = 0;
    while (*p && *p != '"' && w + 1 < n) {
        out[w++] = *p++;
    }
    out[w] = 0;
    return w > 0;
}

static bool json_int(const char *j, const char *key, int *out)
{
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    const char *p = strstr(j, pat);
    if (!p) {
        return false;
    }
    p += strlen(pat);
    *out = atoi(p);
    return true;
}

static bool json_float(const char *j, const char *key, float *out)
{
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    const char *p = strstr(j, pat);
    if (!p) return false;
    *out = strtof(p + strlen(pat), NULL);
    return true;
}

static int http_get(const char *url, char *buf, size_t cap)
{
    if (!buf || cap < 2) {
        return -1;
    }
    buf[0] = 0;
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 5000,
        .method = HTTP_METHOD_GET,
    };
    esp_http_client_handle_t h = esp_http_client_init(&cfg);
    if (!h) {
        return -1;
    }
    int n = -1;
    if (esp_http_client_open(h, 0) == ESP_OK) {
        (void)esp_http_client_fetch_headers(h);
        int got = esp_http_client_read_response(h, buf, (int)cap - 1);
        if (got >= 0) {
            buf[got] = 0;
            n = got;
        }
    }
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
    return n;
}

static void apply_tz(void)
{
    setenv("TZ", s_tz_posix, 1);
    tzset();
}

/* IANA name (from ip-api) -> POSIX rule with DST. Anything not listed falls back to the
 * current UTC offset in minutes (no DST, but half-hour zones like India stay right).
 * The old fallback was whole hours only and froze the summer offset (EET, US zones). */
static const struct {
    const char *iana;
    const char *posix;
} k_tz[] = {
    {"Europe/Rome", "CET-1CEST,M3.5.0,M10.5.0/3"},     {"Europe/Berlin", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Europe/Paris", "CET-1CEST,M3.5.0,M10.5.0/3"},    {"Europe/Madrid", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Europe/Amsterdam", "CET-1CEST,M3.5.0,M10.5.0/3"}, {"Europe/Brussels", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Europe/Vienna", "CET-1CEST,M3.5.0,M10.5.0/3"},   {"Europe/Zurich", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Europe/Warsaw", "CET-1CEST,M3.5.0,M10.5.0/3"},   {"Europe/Prague", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Europe/Budapest", "CET-1CEST,M3.5.0,M10.5.0/3"}, {"Europe/Stockholm", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Europe/Oslo", "CET-1CEST,M3.5.0,M10.5.0/3"},     {"Europe/Copenhagen", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Europe/Belgrade", "CET-1CEST,M3.5.0,M10.5.0/3"}, {"Europe/Bratislava", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Europe/Ljubljana", "CET-1CEST,M3.5.0,M10.5.0/3"}, {"Europe/Zagreb", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Europe/London", "GMT0BST,M3.5.0/1,M10.5.0"},     {"Europe/Dublin", "IST-1GMT0,M10.5.0,M3.5.0/1"},
    {"Europe/Lisbon", "WET0WEST,M3.5.0/1,M10.5.0"},
    {"Europe/Chisinau", "EET-2EEST,M3.5.0,M10.5.0/3"}, {"Europe/Bucharest", "EET-2EEST,M3.5.0/3,M10.5.0/4"},
    {"Europe/Kiev", "EET-2EEST,M3.5.0/3,M10.5.0/4"},   {"Europe/Kyiv", "EET-2EEST,M3.5.0/3,M10.5.0/4"},
    {"Europe/Athens", "EET-2EEST,M3.5.0/3,M10.5.0/4"}, {"Europe/Helsinki", "EET-2EEST,M3.5.0/3,M10.5.0/4"},
    {"Europe/Riga", "EET-2EEST,M3.5.0/3,M10.5.0/4"},   {"Europe/Vilnius", "EET-2EEST,M3.5.0/3,M10.5.0/4"},
    {"Europe/Tallinn", "EET-2EEST,M3.5.0/3,M10.5.0/4"}, {"Europe/Sofia", "EET-2EEST,M3.5.0/3,M10.5.0/4"},
    {"Europe/Kaliningrad", "EET-2"},                   {"Europe/Moscow", "MSK-3"},
    {"Europe/Simferopol", "MSK-3"},                    {"Europe/Kirov", "MSK-3"},
    {"Europe/Minsk", "<+03>-3"},                       {"Europe/Istanbul", "<+03>-3"},
    {"Europe/Samara", "<+04>-4"},                      {"Asia/Yekaterinburg", "<+05>-5"},
    {"Asia/Omsk", "<+06>-6"},                          {"Asia/Novosibirsk", "<+07>-7"},
    {"Asia/Krasnoyarsk", "<+07>-7"},                   {"Asia/Irkutsk", "<+08>-8"},
    {"Asia/Yakutsk", "<+09>-9"},                       {"Asia/Vladivostok", "<+10>-10"},
    {"Asia/Kolkata", "IST-5:30"},                      {"Asia/Tbilisi", "<+04>-4"},
    {"Asia/Yerevan", "<+04>-4"},                       {"Asia/Baku", "<+04>-4"},
    {"Asia/Almaty", "<+05>-5"},                        {"Asia/Tashkent", "<+05>-5"},
    {"America/New_York", "EST5EDT,M3.2.0,M11.1.0"},    {"America/Toronto", "EST5EDT,M3.2.0,M11.1.0"},
    {"America/Chicago", "CST6CDT,M3.2.0,M11.1.0"},     {"America/Denver", "MST7MDT,M3.2.0,M11.1.0"},
    {"America/Phoenix", "MST7"},                       {"America/Los_Angeles", "PST8PDT,M3.2.0,M11.1.0"},
};

/* "UTC+3", "UTC-5", "UTC+5:30" -> POSIX (sign inverted). false if not that form. */
static bool utc_name_posix(const char *name, char *out, size_t n)
{
    if (strncmp(name, "UTC", 3) != 0) {
        return false;
    }
    const char *p = name + 3;
    if (!*p) {
        strlcpy(out, "UTC0", n);
        return true;
    }
    if (*p != '+' && *p != '-') {
        return false;
    }
    int sign = (*p == '+') ? 1 : -1;
    int h = atoi(p + 1);
    int m = 0;
    const char *c = strchr(p, ':');
    if (c) {
        m = atoi(c + 1);
    }
    if (h < 0 || h > 14 || m < 0 || m > 59) {
        return false;
    }
    snprintf(out, n, "<%s>%c%d:%02d", name, sign > 0 ? '-' : '+', h, m);
    return true;
}

static const char *const k_utc_names[] = {
    "UTC-12", "UTC-11", "UTC-10", "UTC-9", "UTC-8", "UTC-7", "UTC-6", "UTC-5", "UTC-4", "UTC-3",
    "UTC-2", "UTC-1", "UTC", "UTC+1", "UTC+2", "UTC+3", "UTC+3:30", "UTC+4", "UTC+4:30", "UTC+5",
    "UTC+5:30", "UTC+5:45", "UTC+6", "UTC+7", "UTC+8", "UTC+9", "UTC+9:30", "UTC+10", "UTC+11",
    "UTC+12", "UTC+13", "UTC+14",
};

/* known zone name -> POSIX rule; false if unknown */
static bool tz_name_posix(const char *name, char *out, size_t n)
{
    if (!name || !name[0]) {
        return false;
    }
    for (size_t i = 0; i < sizeof(k_tz) / sizeof(k_tz[0]); i++) {
        if (strcmp(name, k_tz[i].iana) == 0) {
            strlcpy(out, k_tz[i].posix, n);
            return true;
        }
    }
    return utc_name_posix(name, out, n);
}

/* Manual zone from the web (wins over the IP guess) and the last zone found by IP
 * (used after a reboot without internet; it was always Rome before). */
static char s_tz_manual[48];
static volatile bool s_tz_resync;

typedef struct {
    const char *key;
    const char *val;
} tz_kv_t;

static void tz_nvs_write(void *p)
{
    const tz_kv_t *kv = (const tz_kv_t *)p;
    nvs_handle_t h;
    if (nvs_open("clock", NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_str(h, kv->key, kv->val ? kv->val : "");
    nvs_commit(h);
    nvs_close(h);
}

/* the clock task has a PSRAM stack: the write goes through nr_flash_call() */
static void tz_nvs_save(const char *key, const char *val)
{
    tz_kv_t kv = {.key = key, .val = val};
    nr_flash_call(tz_nvs_write, &kv);
}

static void tz_nvs_load(void)
{
    nvs_handle_t h;
    if (nvs_open("clock", NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    char name[48] = {0};
    char px[48] = {0};
    size_t len = sizeof(name);
    if (nvs_get_str(h, "tzManual", name, &len) == ESP_OK && tz_name_posix(name, px, sizeof(px))) {
        strlcpy(s_tz_manual, name, sizeof(s_tz_manual));
        strlcpy(s_tz_name, name, sizeof(s_tz_name));
        strlcpy(s_tz_posix, px, sizeof(s_tz_posix));
    } else {
        len = sizeof(name);
        size_t plen = sizeof(px);
        if (nvs_get_str(h, "tzAuto", name, &len) == ESP_OK && nvs_get_str(h, "tzAutoPx", px, &plen) == ESP_OK &&
            name[0] && px[0]) {
            strlcpy(s_tz_name, name, sizeof(s_tz_name));
            strlcpy(s_tz_posix, px, sizeof(s_tz_posix));
        }
    }
    nvs_close(h);
}

static void pick_tz(const char *tz, int offset)
{
    if (tz && tz[0]) {
        strlcpy(s_tz_name, tz, sizeof(s_tz_name));
        for (size_t i = 0; i < sizeof(k_tz) / sizeof(k_tz[0]); i++) {
            if (strcmp(tz, k_tz[i].iana) == 0) {
                strlcpy(s_tz_posix, k_tz[i].posix, sizeof(s_tz_posix));
                return;
            }
        }
    }
    /* POSIX sign is inverted: UTC+3 is "UTC-3". Keep the minutes (UTC+5:30 -> "UTC-5:30"). */
    int mins = offset / 60;
    char sign = mins >= 0 ? '-' : '+';
    if (mins < 0) {
        mins = -mins;
    }
    snprintf(s_tz_posix, sizeof(s_tz_posix), "UTC%c%d:%02d", sign, mins / 60, mins % 60);
}

static void sync_tz_from_ip(void)
{
    char *body = malloc(1536);
    if (!body) {
        return;
    }
    int n = http_get("http://ip-api.com/json", body, 1536);
    if (n > 0) {
        char tz[48] = {0};
        int offset = 3600;
        json_quoted(body, "timezone", tz, sizeof(tz));
        json_int(body, "offset", &offset);
        if (!s_tz_manual[0]) {
            char old_name[48], old_px[48];
            strlcpy(old_name, s_tz_name, sizeof(old_name));
            strlcpy(old_px, s_tz_posix, sizeof(old_px));
            pick_tz(tz, offset);
            if (strcmp(old_name, s_tz_name) != 0 || strcmp(old_px, s_tz_posix) != 0) {
                tz_nvs_save("tzAuto", s_tz_name);
                tz_nvs_save("tzAutoPx", s_tz_posix);
            }
        }
        float lat = 0, lon = 0;
        char city[64] = {0};
        if (json_float(body, "lat", &lat) && json_float(body, "lon", &lon)) {
            json_quoted(body, "city", city, sizeof(city));
            if (weather_set_auto_location(lat, lon, city)) {
                weather_request_fetch();
            }
        }
        ESP_LOGI(TAG, "tz %s posix %s%s", s_tz_name, s_tz_posix, s_tz_manual[0] ? " (manual)" : "");
    } else {
        ESP_LOGW(TAG, "ip-api failed, keep %s", s_tz_posix);
    }
    free(body);
}

static void start_sntp(void)
{
    apply_tz();
    if (esp_sntp_enabled()) {
        esp_sntp_restart();
        return;
    }
    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");
    sntp_set_time_sync_notification_cb(ntp_synced_cb);
    esp_sntp_init();
}

static void clock_task(void *arg)
{
    (void)arg;
    start_sntp();
    vTaskDelay(pdMS_TO_TICKS(200));
    sync_tz_from_ip();
    apply_tz();
    for (int i = 0; i < 40; i++) {
        if (esp_sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED) {
            s_synced = true;
            s_time_src = 1;
            ESP_LOGI(TAG, "NTP ok %s", s_tz_name);
            break;
        }
        time_t now = 0;
        time(&now);
        if (now > 1700000000) {
            s_synced = true;
            if (!s_time_src) {
                s_time_src = 1;  /* set by SNTP before its status was read */
            }
            ESP_LOGI(TAG, "time ok %ld", (long)now);
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    if (!s_synced) {
        ESP_LOGW(TAG, "NTP not ready yet");
    }
    TickType_t tz_at = xTaskGetTickCount();
    while (1) {
        if (!s_synced) {
            time_t now = 0;
            time(&now);
            if (now > 1700000000) {
                s_synced = true;
                if (!s_time_src) {
                    s_time_src = 1;
                }
            }
        }
        // re-read the zone once a day (the fallback offset changes with DST, IP may move)
        if (s_tz_resync || xTaskGetTickCount() - tz_at > pdMS_TO_TICKS(24UL * 3600UL * 1000UL)) {
            s_tz_resync = false;
            tz_at = xTaskGetTickCount();
            sync_tz_from_ip();
            apply_tz();
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

esp_err_t clock_start(void)
{
    tz_nvs_load();
    apply_tz();
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(
        clock_task, "clock", 8192, NULL, NR_PRIO_NET, NULL, NR_CORE_NET,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "task create failed");
        return ESP_FAIL;
    }
    return ESP_OK;
}

bool clock_synced(void)
{
    return s_synced;
}

static bool local_tm(struct tm *ti)
{
    time_t now = 0;
    time(&now);
    if (now < 1700000000) {
        return false;
    }
    localtime_r(&now, ti);
    return true;
}

bool clock_get_local(struct tm *ti)
{
    if (!ti) {
        return false;
    }
    return local_tm(ti);
}

bool clock_set_local(int y, int mo, int d, int hh, int mi, int s)
{
    if (y < 2020 || y > 2099 || mo < 1 || mo > 12 || d < 1 || d > 31) {
        return false;
    }
    if (hh < 0 || hh > 23 || mi < 0 || mi > 59 || s < 0 || s > 59) {
        return false;
    }
    struct tm ti = {0};
    ti.tm_year = y - 1900;
    ti.tm_mon = mo - 1;
    ti.tm_mday = d;
    ti.tm_hour = hh;
    ti.tm_min = mi;
    ti.tm_sec = s;
    ti.tm_isdst = -1;
    time_t t = mktime(&ti);
    if (t < (time_t)1700000000) {
        return false;
    }
    struct timeval tv = {.tv_sec = t, .tv_usec = 0};
    if (settimeofday(&tv, NULL) != 0) {
        return false;
    }
    s_synced = true;
    s_time_src = 2;
    ESP_LOGI(TAG, "manual %04d-%02d-%02d %02d:%02d:%02d", y, mo, d, hh, mi, s);
    return true;
}

int clock_second(void)
{
    struct tm ti;
    if (!local_tm(&ti)) {
        return -1;
    }
    return ti.tm_sec;
}

int clock_minute_of_day(void)
{
    struct tm ti;
    if (!local_tm(&ti)) {
        return -1;
    }
    return ti.tm_hour * 60 + ti.tm_min;
}

static volatile bool s_show_sec = true;

void clock_set_show_seconds(bool on)
{
    s_show_sec = on;
}

bool clock_show_seconds(void)
{
    return s_show_sec;
}

void clock_format_time(char *buf, size_t n)
{
    if (!buf || n < 9) {
        return;
    }
    struct tm ti;
    if (!local_tm(&ti)) {
        strlcpy(buf, s_show_sec ? "--:--:--" : "--:--", n);
        return;
    }
    if (s_show_sec) {
        snprintf(buf, n, "%02d:%02d:%02d", ti.tm_hour, ti.tm_min, ti.tm_sec);
    } else {
        snprintf(buf, n, "%02d:%02d", ti.tm_hour, ti.tm_min);
    }
}

void clock_format_hm(char *buf, size_t n)
{
    if (!buf || n < 6) {
        return;
    }
    struct tm ti;
    if (!local_tm(&ti)) {
        strlcpy(buf, "--:--", n);
        return;
    }
    snprintf(buf, n, "%02d:%02d", ti.tm_hour, ti.tm_min);
}

void clock_format_date(char *buf, size_t n)
{
    if (!buf || n < 11) {
        return;
    }
    struct tm ti;
    if (!local_tm(&ti)) {
        strlcpy(buf, "--.--.----", n);
        return;
    }
    snprintf(buf, n, "%02d.%02d.%04d", ti.tm_mday, ti.tm_mon + 1, ti.tm_year + 1900);
}

void clock_format_weekday(char *buf, size_t n)
{
    const char *names[] = {
        TR("Воскресенье", "Sunday"), TR("Понедельник", "Monday"), TR("Вторник", "Tuesday"),
        TR("Среда", "Wednesday"), TR("Четверг", "Thursday"), TR("Пятница", "Friday"),
        TR("Суббота", "Saturday")
    };
    if (!buf || n == 0) {
        return;
    }
    struct tm ti;
    if (!local_tm(&ti) || ti.tm_wday < 0 || ti.tm_wday > 6) {
        strlcpy(buf, "", n);
        return;
    }
    strlcpy(buf, names[ti.tm_wday], n);
}

void clock_format_weekday_short(char *buf, size_t n)
{
    const char *names[] = {TR("вс.", "Sun"), TR("пн.", "Mon"), TR("вт.", "Tue"), TR("ср.", "Wed"),
                                  TR("чт.", "Thu"), TR("пт.", "Fri"), TR("сб.", "Sat")};
    if (!buf || n == 0) {
        return;
    }
    struct tm ti;
    if (!local_tm(&ti) || ti.tm_wday < 0 || ti.tm_wday > 6) {
        strlcpy(buf, "", n);
        return;
    }
    strlcpy(buf, names[ti.tm_wday], n);
}

int clock_wday_bit(void)
{
    struct tm ti;
    if (!local_tm(&ti)) {
        return -1;
    }
    if (ti.tm_wday == 0) {
        return 6;
    }
    return ti.tm_wday - 1;
}

int clock_day_minute_key(void)
{
    struct tm ti;
    if (!local_tm(&ti)) {
        return -1;
    }
    return ti.tm_yday * 1440 + ti.tm_hour * 60 + ti.tm_min;
}

const char *clock_tz_name(void)
{
    return s_tz_name;
}

int clock_source(void)
{
    return s_time_src;
}

bool clock_tz_is_manual(void)
{
    return s_tz_manual[0] != 0;
}

int clock_tz_count(void)
{
    return (int)(sizeof(k_tz) / sizeof(k_tz[0]) + sizeof(k_utc_names) / sizeof(k_utc_names[0]));
}

const char *clock_tz_at(int i)
{
    int nk = (int)(sizeof(k_tz) / sizeof(k_tz[0]));
    if (i < 0) {
        return NULL;
    }
    if (i < nk) {
        return k_tz[i].iana;
    }
    i -= nk;
    if (i < (int)(sizeof(k_utc_names) / sizeof(k_utc_names[0]))) {
        return k_utc_names[i];
    }
    return NULL;
}

/* name = "" or "auto": back to the IP guess (applied now from the last saved one). */
bool clock_set_tz(const char *name)
{
    if (!name || !name[0] || strcmp(name, "auto") == 0) {
        s_tz_manual[0] = 0;
        tz_nvs_save("tzManual", "");
        strlcpy(s_tz_name, "Europe/Rome", sizeof(s_tz_name));
        strlcpy(s_tz_posix, "CET-1CEST,M3.5.0,M10.5.0/3", sizeof(s_tz_posix));
        tz_nvs_load();     /* last zone found by IP, if any */
        s_tz_resync = true; /* and ask ip-api again soon */
        apply_tz();
        ESP_LOGI(TAG, "tz auto (%s)", s_tz_name);
        return true;
    }
    char px[48];
    if (!tz_name_posix(name, px, sizeof(px))) {
        return false;
    }
    strlcpy(s_tz_manual, name, sizeof(s_tz_manual));
    strlcpy(s_tz_name, name, sizeof(s_tz_name));
    strlcpy(s_tz_posix, px, sizeof(s_tz_posix));
    tz_nvs_save("tzManual", name);
    apply_tz();
    ESP_LOGI(TAG, "tz manual %s posix %s", s_tz_name, s_tz_posix);
    return true;
}
