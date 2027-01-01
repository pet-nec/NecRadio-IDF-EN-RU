#include "settings.h"

#include <stddef.h>

#include "app_features.h"
#include "board.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nr_svc.h"
#include "nvs.h"

static const char *TAG = "settings";
static settings_t s;
static TaskHandle_t s_alarm_nvs;
static volatile uint32_t s_alarm_gen;
static volatile uint32_t s_main_gen;  /* settings_save_async() requests */

static void alarm_nvs_task(void *arg);

static bool nvs_bool(nvs_handle_t nvs, const char *key, bool def)
{
    uint8_t v = def ? 1 : 0;
    nvs_get_u8(nvs, key, &v);
    return v != 0;
}

static int nvs_i(nvs_handle_t nvs, const char *key, int def)
{
    int32_t v = def;
    nvs_get_i32(nvs, key, &v);
    return (int)v;
}

static void nvs_str(nvs_handle_t nvs, const char *key, char *out, size_t n)
{
    size_t sz = n;
    if (nvs_get_str(nvs, key, out, &sz) != ESP_OK) {
        out[0] = 0;
    }
}

void settings_load(void)
{
    s.autoplay = false;
    s.autoplay_st = 0;
    s.autoplay_src = 0;
    s.autoplay_url[0] = 0;
    s.boot_hello = true;
    s.hour_chime = true;
    s.chime_from = 7;
    s.chime_to = 21;
    s.chime_vol = 0;
    s.i2s_ext = KIT_EXT_DAC ? true : false;
    s.touch_ui = KIT_TOUCH ? true : false;
    s.touch_rot = KIT_TOUCH180 ? 2 : 0;
    s.disp_rot180 = KIT_ROTATE180 ? true : false;
    s.touch_mx = false;
    s.enc_swap = false;
    s.screensaver = true;
    s.saver_clock_s = 60;
    s.saver_wx_s = 20;
    s.saver_cover = true;
    s.scroll_wx = true;
    s.scroll_track = true;
    s.fm_vu = true;
    s.clock_sec = true;
    s.fm_rds = false;
    s.fm_wifi_off = false;
    s.last_play_ok = false;
    s.last_power_on = false;
    s.last_play_src = -1;
    s.last_play_st = -1;
    s.last_play_sd[0] = 0;
    s.last_play_url[0] = 0;
    s.brightness = 80;
    s.bass = 0;
    s.mid = 0;
    s.treble = 0;
    s.loudness = false;
    s.agc = false;
    s.balance = 0;
    s.soft_start = true;
    s.sd_mode = 0;
    s.alarm_on = false;
    s.alarm_h = 7;
    s.alarm_m = 30;
    s.alarm_vol = 40;
    s.alarm_st = 0;
    s.alarm_days = 0x1F;
    s.alarm_off_on = false;
    s.alarm_off_h = 22;
    s.alarm_off_m = 0;
    s.wx_manual = false;
    s.wx_lat = 0;
    s.wx_lon = 0;
    s.wx_city[0] = 0;
    s.wx_provider = 0;
    s.wx_owm[0] = 0;
    s.mqtt_broker[0] = 0;
    s.mqtt_port = 1883;
    s.mqtt_user[0] = 0;
    s.mqtt_pass[0] = 0;

    nvs_handle_t nvs;
    if (nvs_open("necradio", NVS_READONLY, &nvs) == ESP_OK) {
        s.autoplay = nvs_bool(nvs, "autoplay", false);
        s.autoplay_st = nvs_i(nvs, "autoplaySt", 0);
        s.autoplay_src = nvs_i(nvs, "autoplaySrc", 0);
        if (s.autoplay_src < SRC_STREAM || s.autoplay_src > SRC_JAMENDO) {
            s.autoplay_src = SRC_STREAM;
        }
        nvs_str(nvs, "autoplayUrl", s.autoplay_url, sizeof(s.autoplay_url));
        s.boot_hello = nvs_bool(nvs, "bootHello", true);
        s.hour_chime = nvs_bool(nvs, "hourChime", true);
        s.i2s_ext = nvs_bool(nvs, "i2sExt", KIT_EXT_DAC ? true : false);
        if (!KIT_EXT_DAC) {
            s.i2s_ext = false;
        }
        s.touch_ui = nvs_bool(nvs, "touchUi", KIT_TOUCH ? true : false);
        s.touch_rot = nvs_bool(nvs, "tRot180", s.touch_rot != 0) ? 2 : 0;
        {
            uint8_t q = 0;
            if (nvs_get_u8(nvs, "tRotQ", &q) == ESP_OK && q < 4) {
                s.touch_rot = q;
            }
        }
        s.disp_rot180 = nvs_bool(nvs, "dRot180", s.disp_rot180);
        s.touch_mx = nvs_bool(nvs, "tMirX", s.touch_mx);
        s.enc_swap = nvs_bool(nvs, "encAB", s.enc_swap);
        if (!KIT_TOUCH) {
            s.touch_ui = false;
        }
        s.screensaver = nvs_bool(nvs, "saver", true);
        s.saver_clock_s = nvs_i(nvs, "svClk", 60);
        s.saver_wx_s = nvs_i(nvs, "svWx", 20);
        s.saver_cover = nvs_bool(nvs, "svCov", true);
        if (s.saver_clock_s < 5 || s.saver_clock_s > 3600) {
            s.saver_clock_s = 60;
        }
        if (s.saver_wx_s < 0 || s.saver_wx_s > 600) {
            s.saver_wx_s = 20;
        }
        s.scroll_wx = nvs_bool(nvs, "scrWx", true);
        s.scroll_track = nvs_bool(nvs, "scrTrack", true);
        s.fm_vu = nvs_bool(nvs, "fmVu", true);
        s.clock_sec = nvs_bool(nvs, "clkSec", true);
        s.fm_rds = nvs_bool(nvs, "fmRds", false);
        s.fm_wifi_off = nvs_bool(nvs, "fmWifiOff", false);
        s.last_play_ok = nvs_bool(nvs, "lastOk", false);
        s.last_power_on = nvs_bool(nvs, "lastOn", s.last_play_ok);
        s.last_play_src = nvs_i(nvs, "lastSrc", -1);
        if (s.last_play_src < SRC_STREAM || s.last_play_src > SRC_JAMENDO) {
            s.last_play_src = -1;
        }
        s.last_play_st = nvs_i(nvs, "lastSt", -1);
        nvs_str(nvs, "lastSd", s.last_play_sd, sizeof(s.last_play_sd));
        nvs_str(nvs, "lastUrl", s.last_play_url, sizeof(s.last_play_url));
        s.brightness = nvs_i(nvs, "brightness", 80);
        s.bass = nvs_i(nvs, "bass", 0);
        s.mid = nvs_i(nvs, "mid", 0);
        s.treble = nvs_i(nvs, "treble", 0);
        s.loudness = nvs_bool(nvs, "loud", false);
        s.agc = nvs_bool(nvs, "agc", false);
        s.balance = nvs_i(nvs, "bal", 0);
        if (s.balance < -10 || s.balance > 10) {
            s.balance = 0;
        }
        s.soft_start = nvs_bool(nvs, "soft", true);
        s.sd_mode = nvs_i(nvs, "sdMode", 0);
        if (s.sd_mode < 0 || s.sd_mode > 3) {
            s.sd_mode = 0;
        }
        g_nr_svc_off = (uint32_t)nvs_i(nvs, "svcOff", 0) & ((1u << NR_SVC_N) - 1);
        s.alarm_on = nvs_bool(nvs, "alOn", false);
        s.alarm_h = nvs_i(nvs, "alH", 7);
        s.alarm_m = nvs_i(nvs, "alM", 30);
        s.alarm_vol = nvs_i(nvs, "alV", 40);
        s.alarm_st = nvs_i(nvs, "alSt", 0);
        s.alarm_days = nvs_i(nvs, "alDays", 0x1F);
        s.alarm_off_on = nvs_bool(nvs, "alOffOn", false);
        s.alarm_off_h = nvs_i(nvs, "alOffH", 22);
        s.alarm_off_m = nvs_i(nvs, "alOffM", 0);
        s.chime_from = nvs_i(nvs, "chFrom", 7);
        s.chime_to = nvs_i(nvs, "chTo", 21);
        s.chime_vol = nvs_i(nvs, "chVol", 0);
        if (s.chime_vol < 0 || s.chime_vol > 100) {
            s.chime_vol = 0;
        }
        if (s.chime_from < 0 || s.chime_from > 23) {
            s.chime_from = 7;
        }
        if (s.chime_to < 0 || s.chime_to > 23) {
            s.chime_to = 21;
        }
        nvs_close(nvs);
    }

    if (nvs_open("weather", NVS_READONLY, &nvs) == ESP_OK) {
        s.wx_manual = nvs_bool(nvs, "manual", false);
        int32_t lat = 0, lon = 0;
        if (nvs_get_i32(nvs, "lat_i", &lat) == ESP_OK) s.wx_lat = lat / 10000.0f;
        if (nvs_get_i32(nvs, "lon_i", &lon) == ESP_OK) s.wx_lon = lon / 10000.0f;
        /* Arduino Preferences::putFloat stores an NVS blob. */
        if (s.wx_lat == 0) {
            size_t z = sizeof(s.wx_lat);
            (void)nvs_get_blob(nvs, "lat", &s.wx_lat, &z);
        }
        if (s.wx_lon == 0) {
            size_t z = sizeof(s.wx_lon);
            (void)nvs_get_blob(nvs, "lon", &s.wx_lon, &z);
        }
        nvs_str(nvs, "city", s.wx_city, sizeof(s.wx_city));
        s.wx_provider = nvs_i(nvs, "provider", 0);
        if (s.wx_provider < 0) s.wx_provider = 0;
        if (s.wx_provider > 5) s.wx_provider = 5;
        nvs_str(nvs, "owmkey", s.wx_owm, sizeof(s.wx_owm));
        nvs_close(nvs);
    }

    if (nvs_open("mqtt", NVS_READONLY, &nvs) == ESP_OK) {
        nvs_str(nvs, "broker", s.mqtt_broker, sizeof(s.mqtt_broker));
        s.mqtt_port = nvs_i(nvs, "port", 1883);
        nvs_str(nvs, "user", s.mqtt_user, sizeof(s.mqtt_user));
        nvs_str(nvs, "pass", s.mqtt_pass, sizeof(s.mqtt_pass));
        nvs_close(nvs);
    }
    if (!s_alarm_nvs &&
        xTaskCreate(alarm_nvs_task, "al_nvs", 3072, NULL, 1, &s_alarm_nvs) != pdPASS) {
        s_alarm_nvs = NULL;
        ESP_LOGE(TAG, "alarm nvs task failed");
    }
    ESP_LOGI(TAG, "loaded brightness=%d bootHello=%d", s.brightness, s.boot_hello);
}

void settings_save(void)
{
    nvs_handle_t nvs;
    if (nvs_open("necradio", NVS_READWRITE, &nvs) != ESP_OK) {
        return;
    }
    nvs_set_u8(nvs, "autoplay", s.autoplay);
    nvs_set_i32(nvs, "autoplaySt", s.autoplay_st);
    nvs_set_i32(nvs, "autoplaySrc", s.autoplay_src);
    nvs_set_str(nvs, "autoplayUrl", s.autoplay_url);
    nvs_set_u8(nvs, "bootHello", s.boot_hello);
    nvs_set_u8(nvs, "hourChime", s.hour_chime);
    nvs_set_u8(nvs, "i2sExt", s.i2s_ext);
    nvs_set_u8(nvs, "touchUi", s.touch_ui);
    nvs_set_u8(nvs, "tRotQ", s.touch_rot & 3);
    nvs_set_u8(nvs, "tRot180", (s.touch_rot & 3) == 2);
    nvs_set_u8(nvs, "dRot180", s.disp_rot180);
    nvs_set_u8(nvs, "tMirX", s.touch_mx);
    nvs_set_u8(nvs, "encAB", s.enc_swap);
    nvs_set_u8(nvs, "saver", s.screensaver);
    nvs_set_i32(nvs, "svClk", s.saver_clock_s);
    nvs_set_i32(nvs, "svWx", s.saver_wx_s);
    nvs_set_u8(nvs, "svCov", s.saver_cover);
    nvs_set_u8(nvs, "scrWx", s.scroll_wx);
    nvs_set_u8(nvs, "scrTrack", s.scroll_track);
    nvs_set_u8(nvs, "fmVu", s.fm_vu);
    nvs_set_u8(nvs, "clkSec", s.clock_sec);
    nvs_set_u8(nvs, "fmRds", s.fm_rds);
    nvs_set_u8(nvs, "fmWifiOff", s.fm_wifi_off);
    nvs_set_i32(nvs, "brightness", s.brightness);
    nvs_set_i32(nvs, "bass", s.bass);
    nvs_set_i32(nvs, "mid", s.mid);
    nvs_set_i32(nvs, "treble", s.treble);
    nvs_set_u8(nvs, "loud", s.loudness);
    nvs_set_u8(nvs, "agc", s.agc);
    nvs_set_i32(nvs, "bal", s.balance);
    nvs_set_u8(nvs, "soft", s.soft_start);
    nvs_set_i32(nvs, "sdMode", s.sd_mode);
    nvs_set_i32(nvs, "svcOff", (int32_t)g_nr_svc_off);
    nvs_commit(nvs);
    nvs_close(nvs);
}

static void alarm_nvs_write(void)
{
    nvs_handle_t nvs;
    if (nvs_open("necradio", NVS_READWRITE, &nvs) != ESP_OK) {
        return;
    }
    nvs_set_u8(nvs, "alOn", s.alarm_on);
    nvs_set_i32(nvs, "alH", s.alarm_h);
    nvs_set_i32(nvs, "alM", s.alarm_m);
    nvs_set_i32(nvs, "alV", s.alarm_vol);
    nvs_set_i32(nvs, "alSt", s.alarm_st);
    nvs_set_i32(nvs, "alDays", s.alarm_days);
    nvs_set_u8(nvs, "alOffOn", s.alarm_off_on);
    nvs_set_i32(nvs, "alOffH", s.alarm_off_h);
    nvs_set_i32(nvs, "alOffM", s.alarm_off_m);
    nvs_set_i32(nvs, "chFrom", s.chime_from);
    nvs_set_i32(nvs, "chTo", s.chime_to);
    nvs_set_i32(nvs, "chVol", s.chime_vol);
    esp_err_t err = nvs_commit(nvs);
    nvs_close(nvs);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "alarm save: %s", esp_err_to_name(err));
    }
}

static void alarm_nvs_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        do {
            vTaskDelay(pdMS_TO_TICKS(250));
        } while (ulTaskNotifyTake(pdTRUE, 0) != 0);
        /* one task writes both: alarm and main settings never hit NVS at once */
        static uint32_t done_alarm, done_main;
        uint32_t seen = s_alarm_gen;
        uint32_t seen_main = s_main_gen;
        if (seen != done_alarm) {
            alarm_nvs_write();
            done_alarm = seen;
        }
        if (seen_main != done_main) {
            settings_save();
            done_main = seen_main;
        }
        if (s_alarm_gen != seen || s_main_gen != seen_main) {
            xTaskNotifyGive(s_alarm_nvs);
        }
    }
}

void settings_save_alarm(void)
{
    s_alarm_gen++;
    if (!s_alarm_nvs) {
        if (xTaskCreate(alarm_nvs_task, "al_nvs", 3072, NULL, 1, &s_alarm_nvs) != pdPASS) {
            s_alarm_nvs = NULL;
            alarm_nvs_write();
            return;
        }
    }
    xTaskNotifyGive(s_alarm_nvs);
}

/* settings_save() from a task with a PSRAM stack (the UI task): a flash write
 * there panics the S3, so the NVS write runs in the al_nvs task (internal stack). */
void settings_save_async(void)
{
    s_main_gen++;
    if (!s_alarm_nvs) {
        if (xTaskCreate(alarm_nvs_task, "al_nvs", 3072, NULL, 1, &s_alarm_nvs) != pdPASS) {
            s_alarm_nvs = NULL;
            ESP_LOGE(TAG, "nvs task failed, settings not saved");
            return;
        }
    }
    xTaskNotifyGive(s_alarm_nvs);
}

void settings_save_weather(void)
{
    nvs_handle_t nvs;
    if (nvs_open("weather", NVS_READWRITE, &nvs) != ESP_OK) {
        return;
    }
    nvs_set_u8(nvs, "manual", s.wx_manual);
    nvs_set_i32(nvs, "lat_i", (int32_t)(s.wx_lat * 10000.0f));
    nvs_set_i32(nvs, "lon_i", (int32_t)(s.wx_lon * 10000.0f));
    nvs_set_blob(nvs, "lat", &s.wx_lat, sizeof(s.wx_lat));
    nvs_set_blob(nvs, "lon", &s.wx_lon, sizeof(s.wx_lon));
    nvs_set_str(nvs, "city", s.wx_city);
    nvs_set_i32(nvs, "provider", s.wx_provider);
    nvs_set_str(nvs, "owmkey", s.wx_owm);
    nvs_commit(nvs);
    nvs_close(nvs);
}

void settings_save_mqtt(void)
{
    nvs_handle_t nvs;
    if (nvs_open("mqtt", NVS_READWRITE, &nvs) != ESP_OK) {
        return;
    }
    nvs_set_str(nvs, "broker", s.mqtt_broker);
    nvs_set_i32(nvs, "port", s.mqtt_port);
    nvs_set_str(nvs, "user", s.mqtt_user);
    nvs_set_str(nvs, "pass", s.mqtt_pass);
    nvs_commit(nvs);
    nvs_close(nvs);
}

settings_t *settings_get(void)
{
    return &s;
}
