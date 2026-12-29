#include "nr_svc.h"
#include "board.h"
#include "kit_cfg.h"
#include "driver/gpio.h"
#include "driver/rmt_encoder.h"
#include "driver/rmt_tx.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

volatile uint32_t g_nr_svc_off; /* nr_svc.h */

static const char *TAG = "board";

#if defined(NEC_BOARD_S3DEVKIT) && defined(RGB_PIN) && (RGB_PIN >= 0)
static rmt_channel_handle_t s_rgb_ch;
static rmt_encoder_handle_t s_rgb_enc;
static uint8_t s_rgb_last[3] = {255, 255, 255};

void board_rgb_set(uint8_t r, uint8_t g, uint8_t b)
{
    if (!s_rgb_ch || !s_rgb_enc) {
        return;
    }
    if (r == s_rgb_last[0] && g == s_rgb_last[1] && b == s_rgb_last[2]) {
        return;
    }
    s_rgb_last[0] = r;
    s_rgb_last[1] = g;
    s_rgb_last[2] = b;
    uint8_t grb[3] = {g, r, b};
    rmt_transmit_config_t tx = {.loop_count = 0};
    if (rmt_transmit(s_rgb_ch, s_rgb_enc, grb, sizeof(grb), &tx) == ESP_OK) {
        (void)rmt_tx_wait_all_done(s_rgb_ch, pdMS_TO_TICKS(20));
    }
}

/* A fitted button on the LED pin wins: holding the data line low would
 * read as a pressed button and short the output when the button closes. */
static int button_uses_pin(int pin)
{
    int n = g_kit.hw_btn_count;
    if (n > 3) {
        n = 3;
    }
    for (int i = 0; i < n; i++) {
        if ((int)g_kit.hw_btn[i] == pin) {
            return 1;
        }
    }
    return 0;
}

int board_rgb_yields_to_button(void)
{
    return button_uses_pin(RGB_PIN);
}

static void rgb_release(int yield_to_button)
{
    if (s_rgb_ch) {
        rmt_disable(s_rgb_ch);
        rmt_del_channel(s_rgb_ch);
        s_rgb_ch = NULL;
    }
    if (s_rgb_enc) {
        rmt_del_encoder(s_rgb_enc);
        s_rgb_enc = NULL;
    }
    gpio_reset_pin(RGB_PIN);
    if (yield_to_button) {
        ESP_LOGI(TAG, "RGB LED GPIO%d left for a button", RGB_PIN);
        return;
    }
    gpio_set_direction(RGB_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(RGB_PIN, 0);
    ESP_LOGI(TAG, "RGB LED GPIO%d off (KIT_RGB_LED 0)", RGB_PIN);
}

static void rgb_init(void)
{
    const int yield = button_uses_pin(RGB_PIN);
    rmt_tx_channel_config_t ch = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .gpio_num = RGB_PIN,
        .mem_block_symbols = 64,
        .resolution_hz = 10000000,
        .trans_queue_depth = 4,
    };
    if (rmt_new_tx_channel(&ch, &s_rgb_ch) != ESP_OK) {
        ESP_LOGW(TAG, "RGB RMT channel fail");
        s_rgb_ch = NULL;
        if (yield) {
            gpio_reset_pin(RGB_PIN);
            ESP_LOGI(TAG, "RGB LED GPIO%d left for a button", RGB_PIN);
        }
        return;
    }
    rmt_bytes_encoder_config_t bytes = {
        .bit0 = {.level0 = 1, .duration0 = 3, .level1 = 0, .duration1 = 9},
        .bit1 = {.level0 = 1, .duration0 = 6, .level1 = 0, .duration1 = 6},
        .flags.msb_first = 1,
    };
    if (rmt_new_bytes_encoder(&bytes, &s_rgb_enc) != ESP_OK || rmt_enable(s_rgb_ch) != ESP_OK) {
        ESP_LOGW(TAG, "RGB encoder fail");
        if (yield) {
            rgb_release(1);
        }
        return;
    }
    board_rgb_set(0, 0, 0);
    /* Black once, so a previous colour does not stay latched across reset. */
    if (yield || !KIT_RGB_LED) {
        rgb_release(yield);
        return;
    }
    ESP_LOGI(TAG, "RGB LED GPIO%d", RGB_PIN);
}
#else
void board_rgb_set(uint8_t r, uint8_t g, uint8_t b)
{
    (void)r;
    (void)g;
    (void)b;
}

int board_rgb_yields_to_button(void)
{
    return 0;
}
static void rgb_init(void) {}
#endif

/* Drive the pad 1 then 0 with the input buffer on and read it back: the read is the real
 * pad level, so it follows only if the output driver works (and nothing holds the line).
 * Leaves the pin as a plain input (Hi-Z, no pulls) for I2S to claim later. */
static void board_check_output_pin(int pin)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << pin,
        .mode = GPIO_MODE_INPUT_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    if (gpio_config(&io) != ESP_OK) {
        ESP_LOGE(TAG, "GPIO%d: cannot be an output", pin);
        return;
    }
    gpio_set_level(pin, 1);
    esp_rom_delay_us(20);
    int hi = gpio_get_level(pin);
    gpio_set_level(pin, 0);
    esp_rom_delay_us(20);
    int lo = gpio_get_level(pin);
    io.mode = GPIO_MODE_INPUT;
    gpio_config(&io);
    if (hi == 1 && lo == 0) {
        ESP_LOGI(TAG, "GPIO%d output OK (drives 1 and 0) - ext DAC pin", pin);
    } else {
        ESP_LOGW(TAG, "GPIO%d output check: wrote 1->read %d, wrote 0->read %d (shorted or held?)",
                 pin, hi, lo);
    }
}

void board_init(void)
{
    if (BL_PIN >= 0) {
        gpio_config_t io = {
            .pin_bit_mask = 1ULL << BL_PIN,
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        /* dark until the boot screen is ready: display_boot_screen() lights it */
        gpio_set_level(BL_PIN, 0);
        gpio_config(&io);
    }
    ESP_LOGI(TAG, "%s", BOARD_NAME);
    rgb_init();
#if defined(NEC_BOARD_JC3248)
    board_check_output_pin(I2S_BCLK_EXT);
#endif
}

const char *board_name(void)
{
    return BOARD_NAME;
}
