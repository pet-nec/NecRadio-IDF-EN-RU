#include "app.h"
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
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "logo.h"
#include "player.h"
#include "sdcard.h"
#include "usb_msc.h"

/* 1 = the USB connector is a host for a flash drive (no log / no flashing without BOOT);
 * 0 = it stays the PC port. Set by the flasher in kit_config.h. */
#ifndef USB_HOST_ENABLED
#define USB_HOST_ENABLED 1
#endif
#include "settings.h"
#include "stations.h"
#include "touch.h"
#include "ui.h"
#include "wallpaper.h"
#include "crash_note.h"
#include "web.h"
#include "wifi_sta.h"
#include "weather.h"
#include "mqttlink.h"
#include "netupd.h"
#include "yamusic.h"
#include "audius.h"
#include "jamendo.h"

static const char *TAG = "NecRadio";

#if defined(NEC_BOARD_S3DEVKIT) && defined(RGB_PIN) && (RGB_PIN >= 0) && KIT_RGB_LED
static void rgb_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (player_is_playing()) {
            board_rgb_set(0, 18, 0);
        } else if (wifi_sta_ready()) {
            board_rgb_set(0, 0, 12);
        } else {
            board_rgb_set(0, 0, 0);
        }
        vTaskDelay(pdMS_TO_TICKS(400));
    }
}
#endif

/* Rollback (CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE): a firmware installed over the air
 * starts as "pending verify". If it crashes or hangs before it is confirmed, the next
 * reset boots the previous one again. It is confirmed after a minute of normal running
 * (display, Wi-Fi, web and the stream are up by then). A bootloader from before this
 * option (old cable flash) ignores the state: then nothing changes. */
static void ota_confirm_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(60000));
    esp_err_t e = esp_ota_mark_app_valid_cancel_rollback();
    ESP_LOGI(TAG, "new firmware confirmed: %s", esp_err_to_name(e));
    vTaskDelete(NULL);
}

static void ota_rollback_check(void)
{
    const esp_partition_t *bad = esp_ota_get_last_invalid_partition();
    if (bad) {
        ESP_LOGW(TAG, "an update in %s did not start and was rolled back", bad->label);
    }
    esp_ota_img_states_t st;
    const esp_partition_t *run = esp_ota_get_running_partition();
    if (run && esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_LOGW(TAG, "first start after an update: confirming in 60 s");
        if (xTaskCreate(ota_confirm_task, "ota_ok", 3072, NULL, 1, NULL) != pdPASS) {
            (void)esp_ota_mark_app_valid_cancel_rollback();  /* no task: never roll back a working one */
        }
    }
}

void app_boot(void)
{
    crash_note_init();
    ota_rollback_check();
    ESP_LOGI(TAG, "NecRadio IDF " FW_VERSION);
    ESP_LOGI(TAG, "%s", crash_note_text());
    ESP_LOGI(TAG, "Arduino Universal firmware is a separate project and stays untouched");
    ESP_LOGI(TAG, "Board %s", board_name());

    board_init();
    settings_load();
    clock_set_show_seconds(settings_get()->clock_sec);
    fm_set_rds(settings_get()->fm_rds);
    fm_set_wifi_off(settings_get()->fm_wifi_off);
    display_set_touch_ui(settings_get()->touch_ui);
    display_set_rot180(settings_get()->disp_rot180);
    touch_set_rot_q(settings_get()->touch_rot);
    touch_set_mirror_x(settings_get()->touch_mx);
    encoder_set_swap(settings_get()->enc_swap);
    if (display_init() == ESP_OK) {
        display_set_brightness(settings_get()->brightness);
        display_boot_screen("IDF " FW_VERSION);
        if (netupd_layout_old()) {
            /* old 3 MB slots: later images will not fit, ask for one USB reflash */
            ESP_LOGW(TAG, "old flash layout: reflash over USB at " NETUPD_FLASHER_URL);
            display_relayout_notice(NETUPD_FLASHER_URL);
            vTaskDelay(pdMS_TO_TICKS(10000));
        }
    }
    bool force_setup = encoder_setup_requested();

    if (stations_init() != ESP_OK) {
        ESP_LOGE(TAG, "no stations");
        return;
    }
    {
        /* show the station that will play from the first frame (was station 0 until Wi-Fi) */
        settings_t *bs = settings_get();
        player_boot_preselect(bs->autoplay, (play_source_t)bs->autoplay_src, bs->autoplay_st,
                              (play_source_t)bs->last_play_src, bs->last_play_st, bs->last_play_url);
    }
    if (sd_init() != ESP_OK) {
        ESP_LOGW(TAG, "SD not mounted");
    }
    display_boot_screen(sd_boot_msg());
    wallpaper_load();

    /* Touch/UI stacks are internal DRAM. Start them before audio codecs eat it. */
    if (touch_init() == ESP_OK) {
        touch_start();
    } else {
        ESP_LOGW(TAG, "touch init failed");
    }

    if (player_start() != ESP_OK) {
        ESP_LOGE(TAG, "player start failed");
        return;
    }
#if defined(NEC_BOARD_S3DEVKIT) && defined(RGB_PIN) && (RGB_PIN >= 0) && KIT_RGB_LED
    if (!board_rgb_yields_to_button()) {
        xTaskCreate(rgb_task, "rgb", 2048, NULL, 1, NULL);
    }
#endif
    if (!force_setup && settings_get()->boot_hello) {
        player_play_hello();
    }
    display_boot_screen("WiFi");

    if (force_setup || wifi_sta_connect(20000) != ESP_OK) {
        ESP_LOGW(TAG, "starting WiFi recovery portal");
        display_boot_screen("AP NecRadio-Setup");
        if (wifi_start_setup_ap() != ESP_OK || web_start(true) != ESP_OK) {
            ESP_LOGE(TAG, "setup AP start failed");
        }
        if (USB_HOST_ENABLED && usb_msc_start() != ESP_OK) {
            ESP_LOGW(TAG, "USB Host not started");
        }
        if (fm_init() != ESP_OK) {
            ESP_LOGW(TAG, "FM init failed");
        }
        fm_set_redraw(ui_redraw);
        encoder_start();
        ui_start_setup_ap();
        return;
    }
    if (web_start(false) != ESP_OK) {
        ESP_LOGE(TAG, "web start failed");
    }
    settings_t *st = settings_get();
    if (weather_start() == ESP_OK) {
        weather_set_ticker_enabled(st->scroll_wx);
        weather_configure(st->wx_manual, st->wx_lat, st->wx_lon, st->wx_city,
                          st->wx_provider, st->wx_owm);
        if (st->wx_manual || st->wx_lat != 0 || st->wx_lon != 0) {
            weather_request_fetch();
        }
    } else {
        ESP_LOGW(TAG, "weather task failed");
    }
    clock_start();
    mqtt_link_start();
    if (bt_link_start_uart() != ESP_OK) {
        ESP_LOGW(TAG, "BT UART failed");
    }
    bt_set_redraw(ui_redraw);
    if (fm_init() != ESP_OK) {
        ESP_LOGW(TAG, "FM init failed");
    }
    fm_set_redraw(ui_redraw);
    if (dlna_init() != ESP_OK) {
        ESP_LOGW(TAG, "DLNA init failed");
    }
    dlna_set_redraw(ui_redraw);
    if (ya_start() != ESP_OK) {
        ESP_LOGW(TAG, "Yandex Music init failed");
    }
    if (au_start() != ESP_OK) {
        ESP_LOGW(TAG, "Audius init failed");
    }
    if (ja_start() != ESP_OK) {
        ESP_LOGW(TAG, "Jamendo init failed");
    }
    encoder_start();
    ui_set_screensaver(settings_get()->screensaver);
    ui_start();
    hwextra_start();  /* extra buttons + IR remote (flasher options) */
    logo_set_redraw(ui_redraw);
    logo_start();
    ui_redraw();  // ui_task draws; drawing here too raced with it
    if (USB_HOST_ENABLED) {
        if (usb_msc_start() != ESP_OK) {
            ESP_LOGW(TAG, "USB Host not started");
        }
    } else {
        ESP_LOGI(TAG, "USB host off (flasher option): USB stays the log/flash port");
    }
    /* Clock NTP and first HLS both DNS on core 0; wait so lwIP sems exist. */
    vTaskDelay(pdMS_TO_TICKS(1200));
    ESP_LOGI(TAG, "boot playback heap int=%u psram=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    player_boot_resume(st->autoplay, (play_source_t)st->autoplay_src, st->autoplay_st,
                       st->autoplay_url, st->last_play_ok, st->last_power_on,
                       (play_source_t)st->last_play_src, st->last_play_st,
                       st->last_play_sd, st->last_play_url);
}
