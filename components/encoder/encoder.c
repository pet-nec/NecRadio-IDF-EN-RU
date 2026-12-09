#include "encoder.h"

#include "app_cores.h"
#include "board.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "ui.h"

static const char *TAG = "enc";

static const int8_t k_tab[16] = {0, -1, 1, 0, 1, 0, 0, -1, -1, 0, 0, 1, 0, 1, -1, 0};
static volatile int s_swap;

void encoder_set_swap(int on)
{
    s_swap = on ? 1 : 0;
}

bool encoder_setup_requested(void)
{
    if (!KIT_ENCODER) {
        return false;
    }
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << ENC_BTN,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);
    if (gpio_get_level(ENC_BTN) != 0) {
        return false;
    }
    for (int i = 0; i < 80; i++) {
        if (gpio_get_level(ENC_BTN) != 0) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    ESP_LOGW(TAG, "button held at boot: setup AP requested");
    return true;
}

static void enc_task(void *arg)
{
    (void)arg;
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << ENC_A) | (1ULL << ENC_B) | (1ULL << ENC_BTN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);

    int swap = s_swap;
    int a0 = gpio_get_level(ENC_A);
    int b0 = gpio_get_level(ENC_B);
    if (swap) {
        int t = a0;
        a0 = b0;
        b0 = t;
    }
    int prev = (a0 << 1) | b0;
    int acc = 0;
    int btn_prev = 1;
    int64_t press_at = 0;
    int long_done = 0;
    int clicks = 0;
    int64_t rel_us = 0;
    int64_t last_turn_us = 0;

    while (1) {
        int a = gpio_get_level(ENC_A);
        int b = gpio_get_level(ENC_B);
        int now_swap = s_swap;
        if (now_swap) {
            int t = a;
            a = b;
            b = t;
        }
        if (now_swap != swap) {
            prev = (a << 1) | b;
            acc = 0;
            swap = now_swap;
            vTaskDelay(pdMS_TO_TICKS(4));
            continue;
        }
        int st = (prev << 2) | (a << 1) | b;
        int step = k_tab[st & 15];
        prev = st & 3;
        if (step) {
            acc += step;
            if (acc >= 4 || acc <= -4) {
                int dir = acc > 0 ? -1 : 1;
                acc = 0;
                last_turn_us = esp_timer_get_time();
                clicks = 0;
                rel_us = 0;
                ui_enc_turn(dir);
            }
        }

        int btn = gpio_get_level(ENC_BTN);
        int64_t now = esp_timer_get_time();
        if (btn == 0 && btn_prev == 1) {
            press_at = now;
            long_done = 0;
        }
        if (btn == 0 && !long_done && press_at && (now - press_at) > 800000) {
            long_done = 1;
            clicks = 0;
            rel_us = 0;
            ui_enc_long();
        }
        if (btn == 1 && btn_prev == 0 && !long_done) {
            int held = press_at ? (int)(now - press_at) : 0;
            if (held >= 40000 && (now - last_turn_us) > 250000) {
                if (!clicks || (now - rel_us) > 120000) {
                    clicks++;
                    rel_us = now;
                }
            }
            press_at = 0;
        }
        if (clicks && btn == 1 && rel_us && (now - rel_us) > 450000) {
            int n = clicks;
            clicks = 0;
            rel_us = 0;
            ui_enc_clicks(n);
        }
        btn_prev = btn;
        vTaskDelay(pdMS_TO_TICKS(4));
    }
}

void encoder_start(void)
{
    if (!KIT_ENCODER) {
        ESP_LOGI(TAG, "encoder not in this kit");
        return;
    }
    xTaskCreatePinnedToCore(enc_task, "enc", 2048, NULL, NR_PRIO_INPUT, NULL, NR_CORE_INPUT);
    ESP_LOGI(TAG, "mode-aware encoder ready");
}
