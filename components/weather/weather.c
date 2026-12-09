#include "weather.h"

#include "app_cores.h"
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "player.h"
#include "wifi_sta.h"
#include "nr_lang.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define WX_REFRESH_MS (10 * 60 * 1000)
#define WX_RETRY_MS   (60 * 1000)
#define WX_LOCK_WAIT_MS (60 * 1000)
#define WX_BODY_MAX   (96 * 1024)

static const char *TAG = "weather";

typedef struct {
    bool manual;
    float lat;
    float lon;
    int provider;
    char city[64];
    char key[80];
} wx_config_t;

typedef struct {
    uint8_t *buf;
    size_t len;
    size_t cap;
} wx_body_t;

static wx_config_t s_cfg;
static weather_data_t s_data = {.wind_deg = -1};  /* .text: weather_start() */
static SemaphoreHandle_t s_mu;
static TaskHandle_t s_task;
static volatile bool s_need_fetch;
static volatile bool s_ticker_enabled = true;

const char *weather_wmo_text(int code)
{
    if (code == 0) return TR("Ясно", "Clear");
    if (code == 1) return TR("Преимущественно ясно", "Mostly clear");
    if (code == 2) return TR("Переменная облачность", "Partly cloudy");
    if (code == 3) return TR("Пасмурно", "Overcast");
    if (code == 45 || code == 48) return TR("Туман", "Fog");
    if (code >= 51 && code <= 57) return TR("Морось", "Drizzle");
    if (code >= 61 && code <= 67) return TR("Дождь", "Rain");
    if (code >= 71 && code <= 77) return TR("Снег", "Snow");
    if (code >= 80 && code <= 82) return TR("Ливень", "Showers");
    if (code >= 85 && code <= 86) return TR("Снегопад", "Snowfall");
    if (code >= 95 && code <= 99) return TR("Гроза", "Thunderstorm");
    return TR("Погода", "Weather");
}

static int round_i(float v)
{
    return (int)(v + (v >= 0 ? 0.5f : -0.5f));
}

static bool contains_ci(const char *s, const char *needle)
{
    if (!s || !needle) return false;
    size_t n = strlen(needle);
    for (; *s; s++) {
        size_t i = 0;
        while (i < n && s[i] &&
               tolower((unsigned char)s[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == n) return true;
    }
    return false;
}

static int text_to_wmo(const char *s)
{
    if (contains_ci(s, "thunder") || strstr(s, "гроз") || contains_ci(s, "tsrain")) return 95;
    if (contains_ci(s, "snow") || strstr(s, "снег") || contains_ci(s, "sleet")) return 71;
    if (contains_ci(s, "shower") || strstr(s, "лив") || contains_ci(s, "heavyrain")) return 80;
    if (contains_ci(s, "rain") || strstr(s, "дожд") || contains_ci(s, "drizzle") || strstr(s, "морось")) return 61;
    if (contains_ci(s, "fog") || contains_ci(s, "mist") || strstr(s, "туман")) return 45;
    if (contains_ci(s, "overcast") || strstr(s, "пасмур") || contains_ci(s, "cloudy") || strstr(s, "облач")) return 3;
    if (contains_ci(s, "partly") || strstr(s, "перемен") || contains_ci(s, "fair")) return 2;
    if (contains_ci(s, "clear") || contains_ci(s, "sunny") || strstr(s, "ясно")) return 0;
    return 2;
}

static int owm_to_wmo(int id)
{
    if (id == 800) return 0;
    if (id == 801) return 1;
    if (id == 802) return 2;
    if (id == 803 || id == 804) return 3;
    if (id >= 200 && id < 300) return 95;
    if (id >= 300 && id < 400) return 51;
    if (id == 511) return 66;
    if (id >= 500 && id < 520) return 61;
    if (id >= 520 && id < 600) return 80;
    if (id >= 600 && id < 620) return 71;
    if (id >= 620 && id < 700) return 85;
    if (id >= 700 && id < 800) return 45;
    return 2;
}

static void build_advice(weather_data_t *d)
{
    int i = d->day_n >= 2 ? 1 : 0;
    const char *when = i ? TR("Завтра", "Tomorrow") : TR("Сегодня", "Today");
    int code = d->day_n > i ? d->day_code[i] : d->code;
    float tmin = d->day_n > i ? d->day_tmin[i] : d->temp;
    float tmax = d->day_n > i ? d->day_tmax[i] : d->temp;
    float pr = d->day_n > i ? d->day_precip[i] : 0;
    int pop = d->day_n > i ? d->day_pop[i] : 0;
    float wind = d->day_n > i ? d->day_wind[i] : d->wind;
    bool rain = (code >= 51 && code <= 67) || (code >= 80 && code <= 82);
    bool snow = (code >= 71 && code <= 77) || (code >= 85 && code <= 86);
    bool ice = tmin <= 1.5f && tmax >= -1.0f && (rain || snow || pr > 0.2f);
    if (code >= 95) snprintf(d->advice, sizeof(d->advice), TR("%s гроза. Лучше не планировать долгие прогулки.", "%s: thunderstorms. Better not plan long walks."), when);
    else if (snow && pr >= 4) snprintf(d->advice, sizeof(d->advice), TR("%s сильный снегопад. Лучше общественный транспорт.", "%s: heavy snow. Public transport is a better choice."), when);
    else if (ice) snprintf(d->advice, sizeof(d->advice), TR("%s возможен гололёд. Обувь с протектором, лучше общественный транспорт.",
                                                       "%s: icy roads possible. Shoes with a good grip, or public transport."), when);
    else if (snow) snprintf(d->advice, sizeof(d->advice), TR("%s снег. Выходите заранее, дороги будут скользкие.", "%s: snow. Leave early, the roads will be slippery."), when);
    else if (rain || pop >= 50) snprintf(d->advice, sizeof(d->advice), TR("%s не выходите без зонта - ожидается дождь.", "%s: take an umbrella - rain is expected."), when);
    else if (wind >= 45) snprintf(d->advice, sizeof(d->advice), TR("%s сильный ветер. Осторожнее на улице.", "%s: strong wind. Take care outside."), when);
    else if (code == 45 || code == 48) snprintf(d->advice, sizeof(d->advice), TR("%s туман. За рулём снизьте скорость.", "%s: fog. Drive slower."), when);
    else if (tmax >= 30) snprintf(d->advice, sizeof(d->advice), TR("%s жарко. Вода с собой и головной убор.", "%s: hot. Take water and a hat."), when);
    else if (tmin <= -15) snprintf(d->advice, sizeof(d->advice), TR("%s очень холодно. Одевайтесь теплее.", "%s: very cold. Dress warmly."), when);
    else if (code <= 1 && tmax >= 12 && tmax <= 26) snprintf(d->advice, sizeof(d->advice), TR("%s хорошая погода, можно гулять.", "%s: nice weather for a walk."), when);
    else snprintf(d->advice, sizeof(d->advice), TR("%s %s, %d...%d°C.", "%s: %s, %d...%d°C."), when, weather_wmo_text(code), round_i(tmin), round_i(tmax));
}

static const char *wind_compass(int deg)
{
    const char *p[] = {TR("С", "N"), TR("СВ", "NE"), TR("В", "E"), TR("ЮВ", "SE"),
                              TR("Ю", "S"), TR("ЮЗ", "SW"), TR("З", "W"), TR("СЗ", "NW")};
    if (deg < 0) return "";
    deg %= 360;
    if (deg < 0) deg += 360;
    int i = (deg + 23) / 45;
    if (i >= 8) i = 0;
    return p[i];
}

static int compass_name_deg(const char *s)
{
    if (!s) return -1;
    if (strcmp(s, "N") == 0) return 0;
    if (strcmp(s, "NE") == 0) return 45;
    if (strcmp(s, "E") == 0) return 90;
    if (strcmp(s, "SE") == 0) return 135;
    if (strcmp(s, "S") == 0) return 180;
    if (strcmp(s, "SW") == 0) return 225;
    if (strcmp(s, "W") == 0) return 270;
    if (strcmp(s, "NW") == 0) return 315;
    return -1;
}

/* wttr.in arrow points where the wind blows. The name is the opposite side. */
static int wttr_arrow_deg(const char *s)
{
    static const struct { const char *a; int deg; } t[] = {
        {"↓", 0}, {"↙", 45}, {"←", 90}, {"↖", 135},
        {"↑", 180}, {"↗", 225}, {"→", 270}, {"↘", 315},
    };
    if (!s) return -1;
    while (*s == ' ') s++;
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        size_t n = strlen(t[i].a);
        if (strncmp(s, t[i].a, n) == 0) return t[i].deg;
    }
    return -1;
}

static void build_text(weather_data_t *d)
{
    const char *dir = wind_compass(d->wind_deg);
    if (dir[0]) {
        snprintf(d->text, sizeof(d->text),
                 TR("%s  %d°C  ощущается %d°C  влажность %d%%  ветер %d м/с %s  %s",
                    "%s  %d°C  feels like %d°C  humidity %d%%  wind %d m/s %s  %s"),
                 d->desc[0] ? d->desc : weather_wmo_text(d->code), round_i(d->temp),
                 round_i(d->feels), d->humidity, round_i(d->wind / 3.6f), dir, d->city);
    } else {
        snprintf(d->text, sizeof(d->text),
                 TR("%s  %d°C  ощущается %d°C  влажность %d%%  ветер %d м/с  %s",
                    "%s  %d°C  feels like %d°C  humidity %d%%  wind %d m/s  %s"),
                 d->desc[0] ? d->desc : weather_wmo_text(d->code), round_i(d->temp),
                 round_i(d->feels), d->humidity, round_i(d->wind / 3.6f), d->city);
    }
    build_advice(d);
}

static esp_err_t http_event(esp_http_client_event_t *e)
{
    wx_body_t *b = e->user_data;
    if (e->event_id != HTTP_EVENT_ON_DATA || !b || e->data_len <= 0) return ESP_OK;
    size_t need = b->len + (size_t)e->data_len + 1;
    if (need > WX_BODY_MAX) return ESP_FAIL;
    if (need > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 4096;
        while (cap < need) cap *= 2;
        if (cap > WX_BODY_MAX) cap = WX_BODY_MAX;
        uint8_t *p = heap_caps_realloc(b->buf, cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!p) return ESP_ERR_NO_MEM;
        b->buf = p;
        b->cap = cap;
    }
    memcpy(b->buf + b->len, e->data, e->data_len);
    b->len += (size_t)e->data_len;
    b->buf[b->len] = 0;
    return ESP_OK;
}

static bool http_get(const char *url, wx_body_t *b)
{
    memset(b, 0, sizeof(*b));
    bool tls = strncmp(url, "https://", 8) == 0;
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 12000,
        .buffer_size = 2048,
        .buffer_size_tx = 512,
        .user_agent = "NecRadio-IDF",
        .event_handler = http_event,
        .user_data = b,
        .crt_bundle_attach = tls ? esp_crt_bundle_attach : NULL,
        .skip_cert_common_name_check = false,
        .disable_auto_redirect = false,
        .max_redirection_count = 5,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return false;
    esp_err_t err = esp_http_client_perform(c);
    int code = esp_http_client_get_status_code(c);
    esp_http_client_cleanup(c);
    ESP_LOGI(TAG, "HTTP %d %u %s", code, (unsigned)b->len, url);
    if (err != ESP_OK || code != 200 || b->len < 8) {
        heap_caps_free(b->buf);
        memset(b, 0, sizeof(*b));
        return false;
    }
    return true;
}

static double jnum(cJSON *o, const char *key, double def)
{
    cJSON *v = o ? cJSON_GetObjectItemCaseSensitive(o, key) : NULL;
    if (cJSON_IsNumber(v)) return v->valuedouble;
    if (cJSON_IsString(v) && v->valuestring) return strtod(v->valuestring, NULL);
    return def;
}

static const char *jstr(cJSON *o, const char *key)
{
    cJSON *v = o ? cJSON_GetObjectItemCaseSensitive(o, key) : NULL;
    return cJSON_IsString(v) && v->valuestring ? v->valuestring : "";
}

static double array_num(cJSON *a, int i, double def)
{
    cJSON *v = cJSON_IsArray(a) ? cJSON_GetArrayItem(a, i) : NULL;
    return cJSON_IsNumber(v) ? v->valuedouble : def;
}

static bool parse_open_meteo(char *json, weather_data_t *d)
{
    cJSON *root = cJSON_Parse(json);
    if (!root) return false;
    cJSON *cur = cJSON_GetObjectItem(root, "current");
    cJSON *daily = cJSON_GetObjectItem(root, "daily");
    bool valid = cJSON_IsObject(cur);
    d->temp = (float)jnum(cur, "temperature_2m", 0);
    d->humidity = (int)jnum(cur, "relative_humidity_2m", 0);
    d->feels = (float)jnum(cur, "apparent_temperature", d->temp);
    d->code = (int)jnum(cur, "weather_code", 0);
    d->wind = (float)jnum(cur, "wind_speed_10m", 0);
    d->wind_deg = (int)jnum(cur, "wind_direction_10m", -1);
    strlcpy(d->desc, weather_wmo_text(d->code), sizeof(d->desc));
    cJSON *codes = cJSON_GetObjectItem(daily, "weather_code");
    cJSON *hi = cJSON_GetObjectItem(daily, "temperature_2m_max");
    cJSON *lo = cJSON_GetObjectItem(daily, "temperature_2m_min");
    cJSON *pr = cJSON_GetObjectItem(daily, "precipitation_sum");
    cJSON *pop = cJSON_GetObjectItem(daily, "precipitation_probability_max");
    cJSON *wind = cJSON_GetObjectItem(daily, "wind_speed_10m_max");
    int n = cJSON_IsArray(codes) ? cJSON_GetArraySize(codes) : 0;
    if (n > WEATHER_DAYS) n = WEATHER_DAYS;
    for (int i = 0; i < n; i++) {
        d->day_code[i] = (int)array_num(codes, i, 0);
        d->day_tmax[i] = (float)array_num(hi, i, d->temp);
        d->day_tmin[i] = (float)array_num(lo, i, d->temp);
        d->day_precip[i] = (float)array_num(pr, i, 0);
        d->day_pop[i] = (int)array_num(pop, i, 0);
        d->day_wind[i] = (float)array_num(wind, i, 0);
    }
    d->day_n = n;
    cJSON_Delete(root);
    return valid;
}

static bool fetch_open_meteo(const wx_config_t *cfg, weather_data_t *d, const char *model)
{
    char url[768];
    snprintf(url, sizeof(url),
             "http://api.open-meteo.com/v1/forecast?latitude=%.2f&longitude=%.2f"
             "&current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,wind_speed_10m,wind_direction_10m"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_sum,"
             "precipitation_probability_max,wind_speed_10m_max&forecast_days=7&timezone=auto%s%s",
             cfg->lat, cfg->lon, model ? "&models=" : "", model ? model : "");
    wx_body_t body;
    bool ok = http_get(url, &body) && parse_open_meteo((char *)body.buf, d);
    heap_caps_free(body.buf);
    return ok;
}

static float leading_num(const char *s)
{
    while (*s && !isdigit((unsigned char)*s) && *s != '-' && *s != '+') s++;
    return strtof(s, NULL);
}

static bool fetch_wttr(const wx_config_t *cfg, weather_data_t *d)
{
    char url[320];
    snprintf(url, sizeof(url), "https://wttr.in/%.2f,%.2f?lang=%s&format=%%t;%%f;%%h;%%w;%%C",
             cfg->lat, cfg->lon, NR_LANG_CODE);
    wx_body_t body;
    if (!http_get(url, &body)) return false;
    char *p[5] = {(char *)body.buf};
    for (int i = 1; i < 5; i++) {
        char *semi = strchr(p[i - 1], ';');
        if (!semi) {
            heap_caps_free(body.buf);
            return false;
        }
        *semi = 0;
        p[i] = semi + 1;
    }
    p[4][strcspn(p[4], "\r\n")] = 0;
    d->temp = leading_num(p[0]);
    d->feels = leading_num(p[1]);
    d->humidity = (int)leading_num(p[2]);
    d->wind = leading_num(p[3]);
    d->wind_deg = wttr_arrow_deg(p[3]);
    strlcpy(d->desc, p[4], sizeof(d->desc));
    d->code = text_to_wmo(d->desc);
    d->day_n = 0;
    heap_caps_free(body.buf);
    return true;
}

static bool fetch_7timer(const wx_config_t *cfg, weather_data_t *d)
{
    char url[320];
    snprintf(url, sizeof(url), "https://www.7timer.info/bin/api.pl?lon=%.2f&lat=%.2f&product=civil&output=json",
             cfg->lon, cfg->lat);
    wx_body_t body;
    if (!http_get(url, &body)) return false;
    cJSON *root = cJSON_Parse((char *)body.buf);
    cJSON *arr = root ? cJSON_GetObjectItem(root, "dataseries") : NULL;
    cJSON *cur = cJSON_IsArray(arr) ? cJSON_GetArrayItem(arr, 0) : NULL;
    bool ok = cJSON_IsObject(cur);
    if (ok) {
        d->temp = (float)jnum(cur, "temp2m", 0);
        d->feels = d->temp;
        d->humidity = (int)jnum(cur, "rh2m", 0);
        cJSON *w10 = cJSON_GetObjectItem(cur, "wind10m");
        int wc = (int)jnum(w10, "speed", 0);
        static const float kph[] = {0, 2, 9, 19, 28, 38, 50, 62, 75};
        if (wc < 0) wc = 0;
        if (wc > 8) wc = 8;
        d->wind = kph[wc];
        d->wind_deg = compass_name_deg(jstr(w10, "direction"));
        d->code = text_to_wmo(jstr(cur, "weather"));
        strlcpy(d->desc, weather_wmo_text(d->code), sizeof(d->desc));
        d->day_n = 0;
    }
    cJSON_Delete(root);
    heap_caps_free(body.buf);
    return ok;
}

static bool parse_owm_current(char *json, weather_data_t *d, long *tz)
{
    cJSON *root = cJSON_Parse(json);
    if (!root) return false;
    cJSON *main = cJSON_GetObjectItem(root, "main");
    cJSON *wind = cJSON_GetObjectItem(root, "wind");
    cJSON *wa = cJSON_GetObjectItem(root, "weather");
    cJSON *w0 = cJSON_IsArray(wa) ? cJSON_GetArrayItem(wa, 0) : NULL;
    bool ok = (int)jnum(root, "cod", 0) == 200 && cJSON_IsObject(main);
    if (ok) {
        d->temp = (float)jnum(main, "temp", 0);
        d->feels = (float)jnum(main, "feels_like", d->temp);
        d->humidity = (int)jnum(main, "humidity", 0);
        d->wind = (float)jnum(wind, "speed", 0) * 3.6f;
        d->wind_deg = (int)jnum(wind, "deg", -1);
        d->code = owm_to_wmo((int)jnum(w0, "id", 800));
        strlcpy(d->desc, jstr(w0, "description"), sizeof(d->desc));
        if (!d->desc[0]) strlcpy(d->desc, weather_wmo_text(d->code), sizeof(d->desc));
        if (!d->city[0]) strlcpy(d->city, jstr(root, "name"), sizeof(d->city));
        *tz = (long)jnum(root, "timezone", 0);
    }
    cJSON_Delete(root);
    return ok;
}

static void parse_owm_forecast(char *json, weather_data_t *d, long tz)
{
    cJSON *root = cJSON_Parse(json);
    cJSON *list = root ? cJSON_GetObjectItem(root, "list") : NULL;
    int day_key[WEATHER_DAYS] = {0};
    int n = 0;
    cJSON *it = NULL;
    cJSON_ArrayForEach(it, list) {
        int day = (int)(((long)jnum(it, "dt", 0) + tz) / 86400L);
        int idx = -1;
        for (int i = 0; i < n; i++) if (day_key[i] == day) idx = i;
        if (idx < 0) {
            if (n >= WEATHER_DAYS) continue;
            idx = n++;
            day_key[idx] = day;
            d->day_tmax[idx] = -100;
            d->day_tmin[idx] = 100;
        }
        cJSON *main = cJSON_GetObjectItem(it, "main");
        cJSON *wind = cJSON_GetObjectItem(it, "wind");
        cJSON *wa = cJSON_GetObjectItem(it, "weather");
        cJSON *w0 = cJSON_IsArray(wa) ? cJSON_GetArrayItem(wa, 0) : NULL;
        float t = (float)jnum(main, "temp", 0);
        if (t > d->day_tmax[idx]) d->day_tmax[idx] = t;
        if (t < d->day_tmin[idx]) d->day_tmin[idx] = t;
        d->day_precip[idx] += (float)jnum(cJSON_GetObjectItem(it, "rain"), "3h", 0);
        d->day_precip[idx] += (float)jnum(cJSON_GetObjectItem(it, "snow"), "3h", 0);
        int pop = round_i((float)jnum(it, "pop", 0) * 100);
        if (pop > d->day_pop[idx]) d->day_pop[idx] = pop;
        float wi = (float)jnum(wind, "speed", 0) * 3.6f;
        if (wi > d->day_wind[idx]) d->day_wind[idx] = wi;
        int code = owm_to_wmo((int)jnum(w0, "id", 800));
        if (code > d->day_code[idx]) d->day_code[idx] = code;
    }
    d->day_n = n;
    cJSON_Delete(root);
}

static bool fetch_owm(const wx_config_t *cfg, weather_data_t *d)
{
    if (!cfg->key[0]) return false;
    char q[320], url[512];
    snprintf(q, sizeof(q), "lat=%.4f&lon=%.4f&units=metric&lang=%s&appid=%s",
             cfg->lat, cfg->lon, NR_LANG_CODE, cfg->key);
    snprintf(url, sizeof(url), "https://api.openweathermap.org/data/2.5/weather?%s", q);
    wx_body_t body;
    if (!http_get(url, &body)) return false;
    long tz = 0;
    bool ok = parse_owm_current((char *)body.buf, d, &tz);
    heap_caps_free(body.buf);
    if (!ok) return false;
    snprintf(url, sizeof(url), "https://api.openweathermap.org/data/2.5/forecast?%s", q);
    if (http_get(url, &body)) {
        parse_owm_forecast((char *)body.buf, d, tz);
        heap_caps_free(body.buf);
    }
    return true;
}

static bool fetch_once(const wx_config_t *cfg, weather_data_t *d)
{
    memset(d, 0, sizeof(*d));
    d->wind_deg = -1;
    strlcpy(d->city, cfg->city, sizeof(d->city));
    if (cfg->lat == 0 && cfg->lon == 0) {
        strlcpy(d->text, TR("Нет координат", "No coordinates"), sizeof(d->text));
        return false;
    }
    bool ok;
    switch (cfg->provider) {
    case WEATHER_ICON: ok = fetch_open_meteo(cfg, d, "icon_seamless"); break;
    case WEATHER_GFS: ok = fetch_open_meteo(cfg, d, "gfs_seamless"); break;
    case WEATHER_WTTR: ok = fetch_wttr(cfg, d); break;
    case WEATHER_7TIMER: ok = fetch_7timer(cfg, d); break;
    case WEATHER_OPENWEATHER:
        if (!cfg->key[0]) {
            strlcpy(d->text, TR("Нет API ключа OpenWeatherMap", "No OpenWeatherMap API key"), sizeof(d->text));
            return false;
        }
        ok = fetch_owm(cfg, d);
        break;
    default: ok = fetch_open_meteo(cfg, d, NULL); break;
    }
    if (ok) {
        d->fetched = true;
        build_text(d);
    } else if (!d->text[0]) {
        strlcpy(d->text, TR("Нет связи с API", "API not reachable"), sizeof(d->text));
    }
    return ok;
}

static void weather_task(void *arg)
{
    (void)arg;
    TickType_t last = 0;
    bool last_ok = false;
    bool waiting_lock = false;
    TickType_t wait_t0 = 0;
    for (;;) {
        /* After a failure retry in a minute, not in 10. */
        TickType_t period = pdMS_TO_TICKS(last_ok ? WX_REFRESH_MS : WX_RETRY_MS);
        bool due = s_need_fetch ||
                   (last != 0 && (TickType_t)(xTaskGetTickCount() - last) >= period);
        wifi_sta_poll();
        if (!due || !wifi_sta_ready()) {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
            continue;
        }
        wx_config_t cfg;
        xSemaphoreTake(s_mu, portMAX_DELAY);
        cfg = s_cfg;
        s_data.fetching = true;
        xSemaphoreGive(s_mu);
        s_need_fetch = false;

        /* Avoid competing with a segment/playlist request. icy_run() holds the lock for
         * the whole stream session, so waiting for it forever starved the weather: a fetch
         * squeezed in while the hourly chime had stopped the stream, if it failed, left
         * "--" until reboot. Wait up to WX_LOCK_WAIT_MS, then fetch anyway (as at boot). */
        bool lock = player_http_lock_timeout(1500);
        if (!lock && last != 0) {
            if (!waiting_lock) {
                waiting_lock = true;
                wait_t0 = xTaskGetTickCount();
            }
            if ((TickType_t)(xTaskGetTickCount() - wait_t0) < pdMS_TO_TICKS(WX_LOCK_WAIT_MS)) {
                vTaskDelay(pdMS_TO_TICKS(3000));
                s_need_fetch = true;
                continue;
            }
            ESP_LOGI(TAG, "HTTP lock busy (stream), fetch without it");
        }
        waiting_lock = false;
        weather_data_t *next = heap_caps_calloc(1, sizeof(*next), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        bool ok = next && fetch_once(&cfg, next);
        if (lock) player_http_unlock();
        bool cfg_err = (cfg.lat == 0 && cfg.lon == 0) ||
                       (cfg.provider == WEATHER_OPENWEATHER && !cfg.key[0]);
        xSemaphoreTake(s_mu, portMAX_DELAY);
        if (next && !ok && !cfg_err && s_data.fetched) {
            /* network/API hiccup: keep showing the last good weather */
            s_data.fetching = false;
        } else if (next) {
            bool fetching = false;
            s_data = *next;
            s_data.fetching = fetching;
        } else {
            s_data.fetching = false;
            strlcpy(s_data.text, TR("Нет памяти для погоды", "No memory for the weather"), sizeof(s_data.text));
        }
        xSemaphoreGive(s_mu);
        heap_caps_free(next);
        last = xTaskGetTickCount();
        last_ok = ok;
        ESP_LOGI(TAG, "%s: %s", ok ? "updated" : "failed", weather_text());
    }
}

void weather_configure(bool manual, float lat, float lon, const char *city,
                       int provider, const char *owm_key)
{
    if (!s_mu) return;
    if (provider < 0) provider = 0;
    if (provider > 5) provider = 5;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    s_cfg.manual = manual;
    s_cfg.lat = lat;
    s_cfg.lon = lon;
    s_cfg.provider = provider;
    strlcpy(s_cfg.city, city ? city : "", sizeof(s_cfg.city));
    strlcpy(s_cfg.key, owm_key ? owm_key : "", sizeof(s_cfg.key));
    xSemaphoreGive(s_mu);
}

bool weather_set_auto_location(float lat, float lon, const char *city)
{
    if (!s_mu) return false;
    bool changed = false;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    if (!s_cfg.manual) {
        s_cfg.lat = lat;
        s_cfg.lon = lon;
        strlcpy(s_cfg.city, city ? city : "", sizeof(s_cfg.city));
        changed = true;
    }
    xSemaphoreGive(s_mu);
    return changed;
}

void weather_get_config(bool *manual, float *lat, float *lon, char *city, size_t city_n,
                        int *provider, char *owm_key, size_t key_n)
{
    if (!s_mu) return;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    if (manual) *manual = s_cfg.manual;
    if (lat) *lat = s_cfg.lat;
    if (lon) *lon = s_cfg.lon;
    if (provider) *provider = s_cfg.provider;
    if (city && city_n) strlcpy(city, s_cfg.city, city_n);
    if (owm_key && key_n) strlcpy(owm_key, s_cfg.key, key_n);
    xSemaphoreGive(s_mu);
}

void weather_request_fetch(void)
{
    s_need_fetch = true;
    if (s_task) xTaskNotifyGive(s_task);
}

void weather_set_ticker_enabled(bool enabled)
{
    s_ticker_enabled = enabled;
}

bool weather_ticker_enabled(void)
{
    return s_ticker_enabled;
}

bool weather_snapshot(weather_data_t *out)
{
    if (!out || !s_mu) return false;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    *out = s_data;
    xSemaphoreGive(s_mu);
    return out->fetched;
}

const char *weather_text(void)
{
    static char text[320];
    if (!s_mu) return TR("Погода загружается...", "Loading weather...");
    if (xSemaphoreTake(s_mu, 0) != pdTRUE) {
        return text[0] ? text : TR("Погода загружается...", "Loading weather...");
    }
    strlcpy(text, s_data.text, sizeof(text));
    xSemaphoreGive(s_mu);
    return text;
}

esp_err_t weather_start(void)
{
    if (s_task) return ESP_OK;
    strlcpy(s_data.text, TR("Погода загружается...", "Loading weather..."), sizeof(s_data.text));
    s_mu = xSemaphoreCreateMutex();
    if (!s_mu) return ESP_ERR_NO_MEM;
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(
        weather_task, "weather", 24576, NULL, NR_PRIO_NET, &s_task, NR_CORE_NET,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        s_task = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

