#include "display.h"
#include "display_font.h"
#include "display_spi.h"
#include "wallpaper.h"
#include "board.h"
#if defined(DISP_AXS15231B_QSPI)
#include "esp_lcd_axs15231b.h"
#endif

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nr_lang.h"

/* Tabs screen icons: 24 px on the 480 px panel, 20 px on the small ones (panel known at run time) */
#include "tab_icons.h"
#define TAB_ICON_N ((s_w >= 400) ? 24 : 20)

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

static const char *TAG = "display";

#if defined(DISP_AXS15231B_QSPI)
#define LCD_HOST SPI2_HOST
/* 40 MHz = 80 MHz APB / 2 exactly. Harmonics 80/120 MHz stay out of the FM band;
 * 32 MHz (3rd harmonic 96 MHz) was heard as noise on the RDA5807. */
#define LCD_PCLK_HZ (40000000)
/* Weaker pad drive (~10 mA instead of the default ~20 mA) softens the QSPI
 * edges, so less of the data-line spectrum lands in 88-108 MHz. */
#define LCD_QSPI_DRIVE GPIO_DRIVE_CAP_1
#define STRIPE_H 32
#define QSPI_CMD_WRITE 0x02
#define QSPI_CMD_COLOR 0x32
#define LCD_CMD_CASET 0x2A
#define LCD_CMD_RASET 0x2B
#define LCD_CMD_RAMWR 0x2C

extern const axs15231b_lcd_init_cmd_t g_axs15231b_jc3248_init[];
extern const size_t g_axs15231b_jc3248_init_len;
#endif

static spi_device_handle_t s_spi;
static uint16_t *s_fb;
#if defined(DISP_AXS15231B_QSPI)
static uint16_t *s_stripe;
#endif
static int s_w;
static int s_h;
static SemaphoreHandle_t s_mu;
static volatile int s_flushing;
static volatile int s_touch_ui = 1;  /* display_init(): KIT_TOUCH */
static int s_disp180 = KIT_ROTATE180;
static int s_clip;
static int s_cx, s_cy, s_cw, s_ch;

void display_set_touch_ui(int enabled)
{
    s_touch_ui = enabled ? 1 : 0;
}

int display_touch_ui(void)
{
    return s_touch_ui;
}

void display_set_rot180(int on)
{
    s_disp180 = on ? 1 : 0;
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    display_spi_set_rot180(s_spi, s_disp180);
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

int display_rot180(void)
{
    return s_disp180;
}

static int s_ap_layout;
static int s_ap_car_sel = -1;
static int s_ap_car_on;
static int s_ap_car_edit;

void display_set_ap_layout(int on)
{
    s_ap_layout = on ? 1 : 0;
}

void display_set_ap_car(int sel, int on, int edit)
{
    s_ap_car_sel = sel;
    s_ap_car_on = on ? 1 : 0;
    s_ap_car_edit = edit ? 1 : 0;
}

static int s_ap_vl, s_ap_vr, s_ap_vp;

void display_set_ap_vu(int left, int right, int playing)
{
    s_ap_vl = left;
    s_ap_vr = right;
    s_ap_vp = playing ? 1 : 0;
}

static int vu_bar_y(void)
{
    return s_ap_layout ? (s_h / 2) : VU_Y;
}

static int vu_bar_h(void)
{
    return s_ap_layout ? (s_h - s_h / 2) : VU_H;
}

static int vu_bar_xl(void)
{
    return s_ap_layout ? (s_w - 8 - VU_W * 2 - 4) : VU_X_L;
}

static int vu_bar_xr(void)
{
    return s_ap_layout ? (s_w - 8 - VU_W) : VU_X_R;
}

static int ap_btn(int i)
{
    return s_ap_layout && s_ap_car_on && s_ap_car_sel == i;
}

static int s_nav_hl;  /* encoder focus on HOME (1) / MENU (2) */
static int s_ap_vol;
static int s_ap_r_home[4], s_ap_r_menu[4], s_ap_r_m[4], s_ap_r_p[4], s_ap_r_b[4];

void display_set_nav_focus(int focus)
{
    s_nav_hl = focus;
}

void display_set_ap_vol(int vol)
{
    if (vol < 0) {
        vol = 0;
    }
    if (vol > 100) {
        vol = 100;
    }
    s_ap_vol = vol;
}

static void ap_set_r(int *r, int x, int y, int w, int h)
{
    r[0] = x;
    r[1] = y - 6;
    r[2] = x + w;
    r[3] = y + h + 10;
}

static int ap_in_r(int x, int y, const int *r)
{
    return x >= r[0] && x < r[2] && y >= r[1] && y < r[3];
}

static void draw_ap_vol_row(int y, int right)
{
    int h = NAV_BTN_H;
    int home_w = UX(70);
    int menu_w = UX(70);
    int x0 = UX(8);
    if (right <= x0 + UX(160)) {
        right = s_w - 8;
    }
    int menu_x = right - menu_w;
    if (menu_x < x0 + home_w + UX(90)) {
        home_w = UX(56);
        menu_w = UX(56);
        menu_x = right - menu_w;
    }
    int gap = 4;
    int mid0 = x0 + home_w + gap;
    int mid1 = menu_x - gap;
    int bw = UX(36);
    int inner = mid1 - mid0;
    if (inner < UX(90)) {
        inner = UX(90);
    }
    if (bw * 2 + 20 > inner) {
        bw = (inner - 20) / 2;
    }
    if (bw < 22) {
        bw = 22;
    }
    int mx = mid0;
    int px = mid1 - bw;
    int bx = mx + bw + 4;
    int bar_w = px - 4 - bx;
    if (bar_w < 16) {
        bar_w = 16;
    }
    display_draw_button(x0, y, home_w, h, TR("ДОМОЙ", "HOME"), s_nav_hl == 1, 1);
    display_draw_button(mx, y, bw, h, "-", 0, 1);
    int bar_h = VOL_BAR_H;
    int by = y + (h - bar_h) / 2;
    display_fill_round_rect(bx, by, bar_w, bar_h, 4, COL_BG_DARK);
    int fw = (s_ap_vol * bar_w) / 100;
    if (fw > 0) {
        display_fill_round_rect(bx, by, fw, bar_h, 4, COL_ACCENT);
    }
    display_draw_button(px, y, bw, h, "+", 0, 1);
    display_draw_button(menu_x, y, menu_w, h, TR("МЕНЮ", "MENU"), s_nav_hl == 2, 1);
    ap_set_r(s_ap_r_home, x0, y, home_w, h);
    ap_set_r(s_ap_r_m, mx, y, bw, h);
    ap_set_r(s_ap_r_b, bx, y, bar_w, h);
    ap_set_r(s_ap_r_p, px, y, bw, h);
    ap_set_r(s_ap_r_menu, menu_x, y, menu_w, h);
}

int display_ap_ctrl_hit(int x, int y, int *bar_pct)
{
    if (!s_ap_layout) {
        return 0;
    }
    if (ap_in_r(x, y, s_ap_r_home)) {
        return 1;
    }
    if (ap_in_r(x, y, s_ap_r_menu)) {
        return 2;
    }
    if (ap_in_r(x, y, s_ap_r_m)) {
        return 3;
    }
    if (ap_in_r(x, y, s_ap_r_p)) {
        return 4;
    }
    if (ap_in_r(x, y, s_ap_r_b)) {
        int w = s_ap_r_b[2] - s_ap_r_b[0];
        int v = 0;
        if (w > 0) {
            v = ((x - s_ap_r_b[0]) * 100) / w;
        }
        if (v < 0) {
            v = 0;
        }
        if (v > 100) {
            v = 100;
        }
        if (bar_pct) {
            *bar_pct = v;
        }
        return 5;
    }
    return 0;
}

static void draw_nav_buttons(int list_pressed)
{
    if (s_ap_layout) {
        int right = vu_bar_xl() - 6;
        draw_ap_vol_row(NAV_BTN_Y, right);
        return;
    }
    if (!s_touch_ui) {
        return;
    }
    display_draw_button(NAV_BACK_X, NAV_BTN_Y, NAV_BTN_W, NAV_BTN_H, TR("ДОМОЙ", "HOME"), s_nav_hl == 1, 1);
    /* Tabs screen is already the list of tabs. list_pressed < 0 hides MENU. */
    if (list_pressed < 0) {
        return;
    }
    display_draw_button(TAB_BTN_X, TAB_BTN_Y, TAB_BTN_W, TAB_BTN_H, TR("МЕНЮ", "MENU"), list_pressed || s_nav_hl == 2, 1);
}

int display_is_flushing(void)
{
    return s_flushing;
}

int display_bus_try(void)
{
    if (!s_mu) {
        return 1;
    }
    return xSemaphoreTakeRecursive(s_mu, 0) == pdTRUE;
}

void display_bus_give(void)
{
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

static void restore_rows(int y, int h, int x0, int x1)
{
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (y + h > s_h) {
        h = s_h - y;
    }
    if (x0 < 0) {
        x0 = 0;
    }
    if (x1 > s_w) {
        x1 = s_w;
    }
    if (h <= 0 || x1 <= x0 || !s_fb) {
        return;
    }
    const uint16_t *wp = wallpaper_fb();
    int span = x1 - x0;
    for (int row = 0; row < h; row++) {
        uint16_t *dst = s_fb + (size_t)(y + row) * (size_t)s_w + (size_t)x0;
        if (wp) {
            const uint16_t *src = wp + (size_t)(y + row) * (size_t)s_w + (size_t)x0;
            memcpy(dst, src, (size_t)span * sizeof(uint16_t));
        } else {
            for (int col = 0; col < span; col++) {
                dst[col] = COL_BG;
            }
        }
    }
}

static void restore_band(int y, int h)
{
    restore_rows(y, h, 0, s_w);
}

#if defined(DISP_AXS15231B_QSPI)
static inline void cs_low(void)
{
    gpio_set_level(LCD_QSPI_CS, 0);
}

static inline void cs_high(void)
{
    gpio_set_level(LCD_QSPI_CS, 1);
}

static void qspi_cmd(uint8_t lcd_cmd)
{
    spi_transaction_t t = {
        .flags = SPI_TRANS_MULTILINE_CMD | SPI_TRANS_MULTILINE_ADDR,
        .cmd = QSPI_CMD_WRITE,
        .addr = ((uint32_t)lcd_cmd) << 8,
        .length = 0,
    };
    cs_low();
    spi_device_polling_transmit(s_spi, &t);
    cs_high();
}

static void qspi_cmd_data(uint8_t lcd_cmd, const void *data, size_t len)
{
    uint8_t tmp[32];
    spi_transaction_t t = {
        .flags = SPI_TRANS_MULTILINE_CMD | SPI_TRANS_MULTILINE_ADDR,
        .cmd = QSPI_CMD_WRITE,
        .addr = ((uint32_t)lcd_cmd) << 8,
        .length = len * 8,
    };
    if (len > 0 && data) {
        if (len <= 4) {
            t.flags |= SPI_TRANS_USE_TXDATA;
            memcpy(t.tx_data, data, len);
        } else {
            if (len > sizeof(tmp)) {
                len = sizeof(tmp);
                t.length = len * 8;
            }
            memcpy(tmp, data, len);
            t.tx_buffer = tmp;
        }
    }
    cs_low();
    spi_device_polling_transmit(s_spi, &t);
    cs_high();
}

static void qspi_caset_raset(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    uint8_t col[4] = {(uint8_t)(x0 >> 8), (uint8_t)x0, (uint8_t)(x1 >> 8), (uint8_t)x1};
    uint8_t row[4] = {(uint8_t)(y0 >> 8), (uint8_t)y0, (uint8_t)(y1 >> 8), (uint8_t)y1};
    qspi_cmd_data(LCD_CMD_CASET, col, 4);
    qspi_cmd_data(LCD_CMD_RASET, row, 4);
}

static void pack_native_stripe(uint16_t *dst, int ny, int rows)
{
    const int nw = LCD_NATIVE_W;
    const int nh = LCD_NATIVE_H;
    const int ui_w = s_w;
    if (s_disp180) {
        /* turned 180 degrees: native (col c, row ny+r) shows UI (x = ny+r, y = H-1-c) */
        (void)nh;
        for (int c = 0; c < nw; c++) {
            const uint16_t *src = s_fb + (size_t)(nw - 1 - c) * (size_t)ui_w + (size_t)ny;
            for (int r = 0; r < rows; r++) {
                uint16_t px = src[r];
                dst[(size_t)r * (size_t)nw + (size_t)c] = (uint16_t)((px << 8) | (px >> 8));
            }
        }
        return;
    }
    int x0 = (nh - 1) - (ny + rows - 1);
    for (int uy = 0; uy < nw; uy++) {
        const uint16_t *uirow = s_fb + (size_t)uy * (size_t)ui_w + (size_t)x0;
        for (int r = 0; r < rows; r++) {
            uint16_t c = uirow[rows - 1 - r];
            dst[(size_t)r * (size_t)nw + (size_t)uy] = (uint16_t)((c << 8) | (c >> 8));
        }
    }
}

static void qspi_send_native_stripe(const uint16_t *be_pixels, int count, bool first)
{
    spi_transaction_ext_t t = {0};
    if (first) {
        t.base.flags = SPI_TRANS_MODE_QIO;
        t.base.cmd = QSPI_CMD_COLOR;
        t.base.addr = 0x003C00;
        cs_low();
    } else {
        t.base.flags = SPI_TRANS_MODE_QIO | SPI_TRANS_VARIABLE_CMD | SPI_TRANS_VARIABLE_ADDR |
                       SPI_TRANS_VARIABLE_DUMMY;
        t.command_bits = 0;
        t.address_bits = 0;
        t.dummy_bits = 0;
    }
    t.base.tx_buffer = be_pixels;
    t.base.length = (size_t)count * 16;
    spi_device_polling_transmit(s_spi, &t.base);
}

#endif

static int s_bl_now = 80;
static int s_bl_wake = 80;
static int s_bl_sleep;
static int s_bl_lit;  /* 0 from power-on to the first boot screen: panel start is not shown */

static void bl_apply(int percent)
{
    if (BL_PIN < 0) {
        return;
    }
    if (percent < 10) {
        percent = 10;
    }
    if (percent > 100) {
        percent = 100;
    }
    s_bl_now = percent;
    if (!s_bl_lit) {
        return;  // remembered, backlight_first_light() applies it
    }
    /* 100% = 256 of 8 bits: steady on, no PWM pulses at all (255 still pulsed) */
    uint32_t duty = percent >= 100 ? 256 : (uint32_t)percent * 255 / 100;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

void display_set_brightness(int percent)
{
    if (percent < 10) {
        percent = 10;
    }
    if (percent > 100) {
        percent = 100;
    }
    s_bl_wake = percent;
    if (s_bl_sleep) {
        bl_apply(10);
        return;
    }
    bl_apply(percent);
}

void display_sleep_backlight(void)
{
    if (!s_bl_sleep) {
        s_bl_wake = s_bl_now;
    }
    s_bl_sleep = 1;
    bl_apply(10);
}

void display_wake_backlight(void)
{
    if (!s_bl_sleep) {
        return;  // called on every user action: nothing to do when awake
    }
    s_bl_sleep = 0;
    bl_apply(s_bl_wake);
}

/* PWM ready, light still off */
static void backlight_init(void)
{
    if (BL_PIN < 0) {
        return;
    }
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << BL_PIN,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_set_level(BL_PIN, 0);
    gpio_config(&io);

    ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .timer_num = LEDC_TIMER_0,
        .duty_resolution = LEDC_TIMER_8_BIT,
        .freq_hz = BL_LEDC_FREQ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer));
    ledc_channel_config_t ch = {
        .gpio_num = BL_PIN,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&ch));
}

esp_err_t display_init(void)
{
#if !defined(DISP_AXS15231B_QSPI) && !defined(PANEL_SPI)
    ESP_LOGW(TAG, "no panel selected in board_select.h");
    return ESP_ERR_NOT_SUPPORTED;
#else
    s_w = TFT_W;
    s_h = TFT_H;
    s_touch_ui = KIT_TOUCH;
    s_mu = xSemaphoreCreateRecursiveMutex();
    backlight_init();

    size_t fb_bytes = (size_t)s_w * (size_t)s_h * sizeof(uint16_t);
    s_fb = heap_caps_malloc(fb_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_fb) {
        ESP_LOGE(TAG, "PSRAM framebuffer failed");
        return ESP_ERR_NO_MEM;
    }
    memset(s_fb, 0, fb_bytes);
#if defined(PANEL_SPI)
    esp_err_t spi_err = display_spi_start(&s_spi);
    if (spi_err != ESP_OK) {
        return spi_err;
    }
    ESP_LOGI(TAG, "%s UI %dx%d", PANEL_NAME, s_w, s_h);
    return ESP_OK;
#else
    size_t stripe_bytes = (size_t)LCD_NATIVE_W * STRIPE_H * sizeof(uint16_t);
    s_stripe = heap_caps_aligned_alloc(16, stripe_bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!s_stripe) {
        ESP_LOGE(TAG, "DMA stripe failed");
        return ESP_ERR_NO_MEM;
    }

    gpio_config_t cs = {
        .pin_bit_mask = 1ULL << LCD_QSPI_CS,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&cs);
    cs_high();

    spi_bus_config_t buscfg = {
        .data0_io_num = LCD_QSPI_D0,
        .data1_io_num = LCD_QSPI_D1,
        .data2_io_num = LCD_QSPI_D2,
        .data3_io_num = LCD_QSPI_D3,
        .sclk_io_num = LCD_QSPI_CLK,
        .max_transfer_sz = LCD_NATIVE_W * STRIPE_H * (int)sizeof(uint16_t) + 64,
        .flags = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_GPIO_PINS,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_HOST, &buscfg, SPI_DMA_CH_AUTO));
    {
        const int qspi_pins[] = {LCD_QSPI_CLK, LCD_QSPI_D0, LCD_QSPI_D1, LCD_QSPI_D2, LCD_QSPI_D3, LCD_QSPI_CS};
        for (size_t i = 0; i < sizeof(qspi_pins) / sizeof(qspi_pins[0]); i++) {
            gpio_set_drive_capability((gpio_num_t)qspi_pins[i], LCD_QSPI_DRIVE);
        }
    }

    spi_device_interface_config_t devcfg = {
        .command_bits = 8,
        .address_bits = 24,
        .dummy_bits = 0,
        .mode = 0,
        .clock_speed_hz = LCD_PCLK_HZ,
        .spics_io_num = -1,
        .flags = SPI_DEVICE_HALFDUPLEX,
        .queue_size = 1,
    };
    ESP_ERROR_CHECK(spi_bus_add_device(LCD_HOST, &devcfg, &s_spi));
    ESP_ERROR_CHECK(spi_device_acquire_bus(s_spi, portMAX_DELAY));

    qspi_cmd(0x01);
    vTaskDelay(pdMS_TO_TICKS(200));

    for (size_t i = 0; i < g_axs15231b_jc3248_init_len; i++) {
        const axs15231b_lcd_init_cmd_t *c = &g_axs15231b_jc3248_init[i];
        if (c->cmd == 0x29) {
            display_flush();  /* s_fb is black: no random panel memory at display-on */
        }
        if (c->data_bytes) {
            qspi_cmd_data((uint8_t)c->cmd, c->data, c->data_bytes);
        } else {
            qspi_cmd((uint8_t)c->cmd);
        }
        if (c->delay_ms) {
            vTaskDelay(pdMS_TO_TICKS(c->delay_ms));
        }
    }

    ESP_LOGI(TAG, "AXS15231B QSPI UI %dx%d (canvas rot 3)", s_w, s_h);
    return ESP_OK;
#endif
#endif
}

void display_fill(uint16_t rgb565)
{
    if (!s_fb) {
        return;
    }
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    size_t n = (size_t)s_w * (size_t)s_h;
    for (size_t i = 0; i < n; i++) {
        s_fb[i] = rgb565;
    }
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

void display_fill_bg(void)
{
    const uint16_t *wp = wallpaper_fb();
    if (!wp || !s_fb) {
        display_fill(COL_BG);
        return;
    }
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    memcpy(s_fb, wp, (size_t)s_w * (size_t)s_h * sizeof(uint16_t));
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

void display_fill_rect(int x, int y, int w, int h, uint16_t rgb565)
{
    if (!s_fb) {
        return;
    }
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (x + w > s_w) {
        w = s_w - x;
    }
    if (y + h > s_h) {
        h = s_h - y;
    }
    if (s_clip) {
        int x1 = x + w;
        int y1 = y + h;
        int cx1 = s_cx + s_cw;
        int cy1 = s_cy + s_ch;
        if (x < s_cx) {
            x = s_cx;
        }
        if (y < s_cy) {
            y = s_cy;
        }
        if (x1 > cx1) {
            x1 = cx1;
        }
        if (y1 > cy1) {
            y1 = cy1;
        }
        w = x1 - x;
        h = y1 - y;
    }
    if (w <= 0 || h <= 0) {
        if (s_mu) {
            xSemaphoreGiveRecursive(s_mu);
        }
        return;
    }
    for (int row = 0; row < h; row++) {
        uint16_t *p = s_fb + (size_t)(y + row) * (size_t)s_w + (size_t)x;
        for (int col = 0; col < w; col++) {
            p[col] = rgb565;
        }
    }
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

static void draw_pixel(int x, int y, uint16_t c)
{
    if (s_fb && x >= 0 && y >= 0 && x < s_w && y < s_h) {
        s_fb[(size_t)y * (size_t)s_w + (size_t)x] = c;
    }
}

static void draw_line(int x0, int y0, int x1, int y1, uint16_t c)
{
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        draw_pixel(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void fill_circle(int cx, int cy, int r, uint16_t c)
{
    for (int y = -r; y <= r; y++) {
        int x = 0;
        while ((x + 1) * (x + 1) + y * y <= r * r) x++;
        display_fill_rect(cx - x, cy + y, x * 2 + 1, 1, c);
    }
}

static void draw_ring(int cx, int cy, int r, uint16_t c)
{
    if (r < 1) {
        return;
    }
    int x = r;
    int y = 0;
    int err = 1 - r;
    while (x >= y) {
        draw_pixel(cx + x, cy + y, c);
        draw_pixel(cx + y, cy + x, c);
        draw_pixel(cx - y, cy + x, c);
        draw_pixel(cx - x, cy + y, c);
        draw_pixel(cx - x, cy - y, c);
        draw_pixel(cx - y, cy - x, c);
        draw_pixel(cx + y, cy - x, c);
        draw_pixel(cx + x, cy - y, c);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x) + 1;
        }
    }
}

/* Unifont has no U+00B0, so the degree mark is a small ring. Returns width. */
static int draw_degree(int x, int baseline, uint16_t col, int scale)
{
    if (scale < 1) {
        scale = 1;
    }
    int gh = 16 * scale;
    int r = gh / 6;
    if (r < 2) {
        r = 2;
    }
    int cx = x + r + scale;
    int cy = baseline - gh + r + 2 * scale;
    int rings = scale > 1 ? 2 : 1;
    for (int i = 0; i < rings; i++) {
        if (r - i >= 1) {
            draw_ring(cx, cy, r - i, col);
        }
    }
    return (r + scale) * 2 + scale;
}

/* width draw_degree() would advance, without drawing */
static int degree_width(int scale)
{
    if (scale < 1) {
        scale = 1;
    }
    int r = 16 * scale / 6;
    if (r < 2) {
        r = 2;
    }
    return (r + scale) * 2 + scale;
}

/* Lowest point of weather_icon_r() below cy for any code (rain drops / lightning). */
#define WX_ICON_PX(r, px) ((r) < 8 ? (px) * (r) / 8 : (px))
#define WX_ICON_BOTTOM(r) ((r) + WX_ICON_PX(r, 12))

/* Weather icon by cloud radius. The rays / drops keep their pixel size from r = 8 up
 * and shrink with the icon below it. */
static void weather_icon_r(int cx, int cy, int code, int r)
{
    if (r < 3) {
        r = 3;
    }
#define D(px) WX_ICON_PX(r, px)
    if (code == 0) {
        fill_circle(cx, cy, r, 0xFEA0);
        for (int i = 0; i < 8; i++) {
            static const int8_t vx[8] = {1, 1, 0, -1, -1, -1, 0, 1};
            static const int8_t vy[8] = {0, 1, 1, 1, 0, -1, -1, -1};
            draw_line(cx + vx[i] * (r + D(3)), cy + vy[i] * (r + D(3)),
                      cx + vx[i] * (r + D(8)), cy + vy[i] * (r + D(8)), 0xFEA0);
        }
        return;
    }
    if (code == 1 || code == 2) fill_circle(cx - r, cy - r / 2, r, 0xFEA0);
    uint16_t cloud = code >= 95 ? 0x4A69 : (code == 3 ? 0x8C71 : 0xBDF7);
    fill_circle(cx - r, cy, r, cloud);
    fill_circle(cx, cy - r / 2, r + r / 2, cloud);
    fill_circle(cx + r, cy, r, cloud);
    display_fill_rect(cx - r, cy, r * 2, r + 2, cloud);
    if ((code >= 51 && code <= 67) || (code >= 80 && code <= 82)) {
        for (int i = -1; i <= 1; i++) draw_line(cx + i * r, cy + r + D(3), cx + i * r - D(4), cy + r + D(12), 0x5D1C);
    } else if ((code >= 71 && code <= 77) || (code >= 85 && code <= 86)) {
        for (int i = -1; i <= 1; i++) fill_circle(cx + i * r, cy + r + D(8), r < 8 ? 1 : 2, COL_TEXT);
    } else if (code >= 95) {
        draw_line(cx + D(4), cy + r, cx - D(3), cy + r + D(12), 0xFFE0);
        draw_line(cx - D(3), cy + r + D(12), cx + D(5), cy + r + D(9), 0xFFE0);
    } else if (code == 45 || code == 48) {
        draw_line(cx - r * 2, cy + r + D(5), cx + r * 2, cy + r + D(5), 0xC618);
        draw_line(cx - r, cy + r + D(10), cx + r * 2, cy + r + D(10), 0x8410);
    }
#undef D
}

static void weather_icon(int cx, int cy, int code, int scale)
{
    weather_icon_r(cx, cy, code, 8 * scale);
}

void display_blit(int x, int y, int w, int h, const uint16_t *pix)
{
    if (!s_fb || !pix || w <= 0 || h <= 0) {
        return;
    }
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    if (x >= 0 && y >= 0 && x + w <= s_w && y + h <= s_h) {
        for (int row = 0; row < h; row++) {
            memcpy(s_fb + (size_t)(y + row) * (size_t)s_w + (size_t)x,
                   pix + (size_t)row * (size_t)w, (size_t)w * sizeof(uint16_t));
        }
    } else {
        for (int row = 0; row < h; row++) {
            int yy = y + row;
            if (yy < 0 || yy >= s_h) {
                continue;
            }
            for (int col = 0; col < w; col++) {
                int xx = x + col;
                if (xx < 0 || xx >= s_w) {
                    continue;
                }
                s_fb[(size_t)yy * (size_t)s_w + (size_t)xx] = pix[(size_t)row * (size_t)w + (size_t)col];
            }
        }
    }
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

void display_fill_round_rect(int x, int y, int w, int h, int r, uint16_t rgb565)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    if (r < 0) {
        r = 0;
    }
    if (r * 2 > w) {
        r = w / 2;
    }
    if (r * 2 > h) {
        r = h / 2;
    }
    display_fill_rect(x + r, y, w - 2 * r, h, rgb565);
    display_fill_rect(x, y + r, r, h - 2 * r, rgb565);
    display_fill_rect(x + w - r, y + r, r, h - 2 * r, rgb565);
    for (int i = 0; i < r; i++) {
        int k = r - 1 - i;
        int dx = 0;
        while (dx * dx + k * k <= r * r) {
            dx++;
        }
        if (dx > 0) {
            dx--;
        }
        display_fill_rect(x + r - dx, y + i, dx, 1, rgb565);
        display_fill_rect(x + w - r, y + i, dx, 1, rgb565);
        display_fill_rect(x + r - dx, y + h - 1 - i, dx, 1, rgb565);
        display_fill_rect(x + w - r, y + h - 1 - i, dx, 1, rgb565);
    }
}

void display_draw_round_rect(int x, int y, int w, int h, int r, uint16_t rgb565)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    if (r < 0) {
        r = 0;
    }
    if (r * 2 > w) {
        r = w / 2;
    }
    if (r * 2 > h) {
        r = h / 2;
    }
    display_fill_rect(x + r, y, w - 2 * r, 1, rgb565);
    display_fill_rect(x + r, y + h - 1, w - 2 * r, 1, rgb565);
    display_fill_rect(x, y + r, 1, h - 2 * r, rgb565);
    display_fill_rect(x + w - 1, y + r, 1, h - 2 * r, rgb565);
    for (int i = 0; i < r; i++) {
        int k = r - 1 - i;
        int dx = 0;
        while (dx * dx + k * k <= r * r) {
            dx++;
        }
        if (dx > 0) {
            dx--;
        }
        display_fill_rect(x + r - dx, y + i, 1, 1, rgb565);
        display_fill_rect(x + w - r + dx - 1, y + i, 1, 1, rgb565);
        display_fill_rect(x + r - dx, y + h - 1 - i, 1, 1, rgb565);
        display_fill_rect(x + w - r + dx - 1, y + h - 1 - i, 1, 1, rgb565);
    }
}

static void utf8_fit(const char *in, char *out, size_t out_sz, int max_px, int scale)
{
    if (!out || out_sz == 0) {
        return;
    }
    out[0] = 0;
    if (!in) {
        return;
    }
    strncpy(out, in, out_sz - 1);
    out[out_sz - 1] = 0;
    display_utf8_trim_tail(out);  // strncpy may have cut a Cyrillic char in half
    while (out[0] && display_utf8_width_ex(out, scale) > max_px) {
        size_t n = strlen(out);
        while (n && ((unsigned char)out[n - 1] & 0xC0) == 0x80) {
            n--;
        }
        if (n) {
            n--;
        }
        out[n] = 0;
    }
}

static void glass_round_rect(int x, int y, int w, int h, int r, uint16_t tint, int alpha);

void display_draw_glass(int x, int y, int w, int h, int r, uint16_t tint, int alpha)
{
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    glass_round_rect(x, y, w, h, r, tint, alpha);
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

void display_draw_button(int x, int y, int w, int h, const char *label, int pressed, int text_size)
{
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    /* Glass like the Tabs screen. The glass only tints what is under it, so put the
     * wallpaper back first: a button redrawn in place must not get darker every time. */
    restore_rows(y, h, x, x + w);
    glass_round_rect(x, y, w, h, 6, pressed ? COL_WATER_ON : COL_WATER, pressed ? 96 : 34);
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
    if (!label) {
        return;
    }
    int sc = text_size < 1 ? 1 : text_size;
    int tw = display_utf8_width_ex(label, sc);
    int th = 16 * sc;
    int tx = x + (w - tw) / 2;
    int ty = y + h / 2 + th / 4;
    if (tx < x + 2) {
        tx = x + 2;
    }
    display_draw_utf8_ex(tx, ty, COL_BTN_FG, label, sc);
}

static int glyph_on(char ch, int col, int row)
{
    if (col < 0 || col > 7 || row < 0 || row > 7) {
        return 0;
    }
    return (display_font8_col(ch, col) >> row) & 1;
}

static uint16_t blend565(uint16_t bg, uint16_t fg, int cov)
{
    if (cov <= 0) {
        return bg;
    }
    if (cov >= 256) {
        return fg;
    }
    int br = (bg >> 11) & 31, bg6 = (bg >> 5) & 63, bb = bg & 31;
    int fr = (fg >> 11) & 31, fg6 = (fg >> 5) & 63, fb = fg & 31;
    int inv = 256 - cov;
    int r = (br * inv + fr * cov) >> 8;
    int g = (bg6 * inv + fg6 * cov) >> 8;
    int b = (bb * inv + fb * cov) >> 8;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static int scaled_on(char ch, int px, int py, int scale, int gw, int gh)
{
    if (px < 0 || py < 0 || px >= gw || py >= gh) {
        return 0;
    }
    return glyph_on(ch, px / scale, py / scale);
}

void display_draw_str(int x, int y, int scale, uint16_t rgb565, const char *s)
{
    if (!s_fb || !s || scale < 1) {
        return;
    }
    int gw = 8 * scale;
    int gh = 8 * scale;
    int cx = x;
    for (; *s; s++) {
        for (int py = 0; py < gh; py++) {
            int yy = y + py;
            if (yy < 0 || yy >= s_h) {
                continue;
            }
            uint16_t *line = s_fb + (size_t)yy * (size_t)s_w;
            for (int px = 0; px < gw; px++) {
                int xx = cx + px;
                if (xx < 0 || xx >= s_w) {
                    continue;
                }
                int cov = 0;
                if (scaled_on(*s, px, py, scale, gw, gh)) {
                    cov = 256;
                } else if (scale > 1) {
                    int l = scaled_on(*s, px - 1, py, scale, gw, gh);
                    int r = scaled_on(*s, px + 1, py, scale, gw, gh);
                    int u = scaled_on(*s, px, py - 1, scale, gw, gh);
                    int d = scaled_on(*s, px, py + 1, scale, gw, gh);
                    int ul = scaled_on(*s, px - 1, py - 1, scale, gw, gh);
                    int ur = scaled_on(*s, px + 1, py - 1, scale, gw, gh);
                    int dl = scaled_on(*s, px - 1, py + 1, scale, gw, gh);
                    int dr = scaled_on(*s, px + 1, py + 1, scale, gw, gh);
                    /* One 50% pixel on each staircase step (pixel-art AA). */
                    if ((l && u && !ul) || (r && u && !ur) || (l && d && !dl) || (r && d && !dr)) {
                        cov = 140;
                    }
                }
                if (cov <= 0) {
                    continue;
                }
                line[xx] = blend565(line[xx], rgb565, cov);
            }
        }
        cx += gw;
    }
}

static int time_baseline(int th)
{
    int top = UY(148) - MAIN_SHIFT_UP;
    int bot = VOL_Y - 6;
    if (bot <= top + th) {
        return UY(210) - MAIN_SHIFT_UP;
    }
    return top + (bot - top + th) / 2;
}

#define COL_WDAY_WORK 0x07E0  /* green: Mon..Fri */
#define COL_WDAY_END  0xF800  /* red: Sat, Sun */

/* bottom line: IP left, weekday + date right, buffer bar in between */
static void paint_time_date(const char *time, const char *date, const char *weekday,
                           const char *ip, int show_buf, int buf_pct)
{
    int th = display_logisoso_height();
    if (th < 42) {
        th = 42;
    }
    int cy = time_baseline(th);
    if (time && time[0]) {
        int cx = display_logisoso_center_x(time, s_w);
        if (cx < 2) {
            cx = 2;
        }
        display_draw_logisoso(cx, cy, COL_ACCENT, time);
    }
    int foot_y = UY(315);
    int ipw = (ip && ip[0]) ? display_utf8_width(ip) : 0;
    int datew = (date && date[0]) ? display_utf8_width(date) : 0;
    if (ipw > 0) {
        display_draw_utf8(2, foot_y, COL_ACCENT, ip);
    }
    int date_x = s_w;
    if (datew > 0) {
        date_x = s_w - datew - 2;
        display_draw_utf8(date_x, foot_y, COL_ACCENT, date);
    }
    int right = date_x - 8;
    if (weekday && weekday[0]) {
        int wdw = display_utf8_width(weekday);
        int wx = date_x - 6 - wdw;  /* right next to the date */
        bool weekend = strncmp(weekday, TR("сб", "Sat"), strlen(TR("сб", "Sat"))) == 0 ||
                       strncmp(weekday, TR("вс", "Sun"), strlen(TR("вс", "Sun"))) == 0;
        display_draw_utf8(wx, foot_y, weekend ? COL_WDAY_END : COL_WDAY_WORK, weekday);
        right = wx - 10;
    }
    int left = 2 + ipw + 10;
    if (!show_buf || right - left < 40) {
        return;
    }
    if (buf_pct < 0) {
        buf_pct = 0;
    }
    if (buf_pct > 100) {
        buf_pct = 100;
    }
    char pct[8];
    snprintf(pct, sizeof(pct), "%d%%", buf_pct);
    int pctw = display_utf8_width(pct);
    int bufw = right - left - pctw - 4;
    if (bufw < 24) {
        return;
    }
    int bar_h = 8;
    int bar_y = foot_y - 10;
    display_fill_rect(left, bar_y, bufw, bar_h, COL_BG_DARK);
    int fill = (buf_pct * bufw) / 100;
    uint16_t col = buf_pct > 50 ? 0x0640 : (buf_pct > 20 ? 0xC600 : 0xC000);
    if (fill > 0) {
        display_fill_rect(left, bar_y, fill, bar_h, col);
    }
    display_draw_utf8(left + bufw + 4, foot_y, COL_TEXT, pct);
}

static void header_wifi_geom(int *x0, int *base)
{
    if (TFT_H < 280) {
        int tw = display_script_width_pct("NecRadio", 75);
        *x0 = 4 + tw + 20;
        *base = 1 + (24 * 75) / 100;
    } else {
        int tw = display_script_width_pct("NecRadio", 100);
        *x0 = 6 + tw + 20;
        *base = 44;
    }
}

static int paint_wifi_bars(int wifi_ok, int rssi)
{
    int x0, base;
    header_wifi_geom(&x0, &base);
    int bars = 0;
    if (wifi_ok) {
        if (rssi >= -55) {
            bars = 4;
        } else if (rssi >= -65) {
            bars = 3;
        } else if (rssi >= -75) {
            bars = 2;
        } else {
            bars = 1;
        }
    }
    for (int i = 0; i < 4; i++) {
        int bh = 4 + i * 3;
        uint16_t col = (i < bars) ? COL_HEADER : COL_MUTED;
        display_fill_rect(x0 + i * 5, base - bh, 3, bh, col);
    }
    return x0 + 4 * 5;
}

static const uint16_t *s_logo_pix;
static int s_ya_main; /* main screen: Yandex Music plays, its sign stands for the station logo */

/* Yandex Music sign, 34x34, 4-bit alpha, two pixels per byte (high nibble first) */
#define YA_LOGO_N 34
#define YA_LOGO_COL 0xFE85
static const uint8_t k_ya_logo[578] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x20, 0x00, 0x00, 0x0A, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0xD3, 0x00, 0x00, 0x08, 0x90, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5F, 0x60, 0x00, 0x05, 0xF1, 0x00, 0x01, 0x40,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0xF9, 0x00, 0x04, 0xF8, 0x00, 0x09,
    0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x25, 0x10, 0x00, 0x00, 0x00, 0xCF, 0xC2, 0x02, 0xFE, 0x00,
    0x2F, 0x60, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2B, 0xFA, 0x51, 0x00, 0x00, 0x1D, 0xFE, 0x40, 0xFF,
    0x50, 0xBF, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5C, 0xFE, 0xA5, 0x10, 0x03, 0xFF, 0xF7,
    0xEF, 0xC5, 0xFF, 0x30, 0x00, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7E, 0xFF, 0xFA, 0x51, 0x5F,
    0xFF, 0xFF, 0xFF, 0xFF, 0x20, 0x6D, 0xA0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x9F, 0xFF, 0xFF,
    0xAD, 0xFF, 0xFF, 0xFF, 0xFF, 0x8E, 0xFD, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0xBF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xF4, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x05, 0xCF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x02, 0x45, 0x6E, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x96, 0x41, 0x00, 0x45, 0x68, 0x8A, 0xCC,
    0xEF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xD7, 0xCD, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFE, 0xA7, 0x30, 0x00, 0x02,
    0x45, 0x79, 0xAC, 0xDF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xC1, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x23, 0x58, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFD, 0x40, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4E, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFE, 0xEF, 0xF8,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x35,
    0xBF, 0xC2, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x9F, 0xFF, 0xFF, 0xEE, 0xFF, 0xFF, 0xFF, 0xFF,
    0xA0, 0x02, 0x8C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1B, 0xFF, 0xFF, 0xF9, 0x2F, 0xFF, 0xFE, 0xFF,
    0x8F, 0xF3, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0xCF, 0xFF, 0xFA, 0x20, 0x3F, 0xFF, 0xA9,
    0xFF, 0x29, 0xFB, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4E, 0xFF, 0xFB, 0x30, 0x00, 0x6F, 0xFF,
    0x44, 0xFF, 0x50, 0xBF, 0x50, 0x00, 0x00, 0x00, 0x00, 0x07, 0xFF, 0xFC, 0x50, 0x00, 0x00, 0x9F,
    0xFD, 0x00, 0xEF, 0x70, 0x0C, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x9F, 0xFD, 0x60, 0x00, 0x00, 0x00,
    0xCF, 0xF6, 0x00, 0x9F, 0x80, 0x01, 0xD6, 0x00, 0x00, 0x00, 0x1B, 0xFE, 0x71, 0x00, 0x00, 0x00,
    0x01, 0xFF, 0xE1, 0x00, 0x4F, 0xA0, 0x00, 0x2C, 0x10, 0x00, 0x02, 0xDF, 0x91, 0x00, 0x00, 0x00,
    0x00, 0x03, 0xFF, 0x80, 0x00, 0x0E, 0xC0, 0x00, 0x02, 0x00, 0x00, 0x2F, 0xA2, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x07, 0xFF, 0x20, 0x00, 0x09, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x0A, 0xFB, 0x00, 0x00, 0x04, 0xF2, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x0D, 0xF5, 0x00, 0x00, 0x00, 0xE4, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x1F, 0xD0, 0x00, 0x00, 0x00, 0x95, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4F, 0x70, 0x00, 0x00, 0x00, 0x44, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7E, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xB9, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xD2, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00,
};

/* the sign at (x, y), blended over whatever is below (wallpaper or plain bg) */
static void ya_logo_draw(const uint8_t *bm, int n, int x, int y)
{
    if (!s_fb) {
        return;
    }
    const int fr = (YA_LOGO_COL >> 11) & 31, fg = (YA_LOGO_COL >> 5) & 63, fb = YA_LOGO_COL & 31;
    for (int j = 0; j < n; j++) {
        int py = y + j;
        if (py < 0 || py >= s_h) {
            continue;
        }
        for (int i = 0; i < n; i++) {
            int px = x + i;
            if (px < 0 || px >= s_w) {
                continue;
            }
            int k = j * n + i;
            int a = (k & 1) ? (bm[k >> 1] & 15) : (bm[k >> 1] >> 4);
            if (a == 0) {
                continue;
            }
            uint16_t *d = s_fb + (size_t)py * (size_t)s_w + (size_t)px;
            if (a == 15) {
                *d = YA_LOGO_COL;
                continue;
            }
            int br = (*d >> 11) & 31, bg = (*d >> 5) & 63, bb = *d & 31;
            br += (fr - br) * a / 15;
            bg += (fg - bg) * a / 15;
            bb += (fb - bb) * a / 15;
            *d = (uint16_t)((br << 11) | (bg << 5) | bb);
        }
    }
}

static void ya_logo(int x, int y)
{
    ya_logo_draw(k_ya_logo, YA_LOGO_N, x, y);
}

/* Jamendo sign: a coral ring with a dot in the middle, n x n at (x, y) */
#define JA_LOGO_COL 0xFA8A
static void ja_logo_draw(int x, int y, int n)
{
    if (!s_fb || n < 6) {
        return;
    }
    const int r = n / 2;
    const int t = n / 6 > 2 ? n / 6 : 2; /* ring thickness */
    const int ri = r - t;
    const int rd = n / 7 > 1 ? n / 7 : 1; /* the dot */
    for (int j = 0; j < n; j++) {
        int py = y + j;
        if (py < 0 || py >= s_h) {
            continue;
        }
        int dy = 2 * j + 1 - n; /* doubled offsets: the centre falls between pixels */
        for (int i = 0; i < n; i++) {
            int px = x + i;
            if (px < 0 || px >= s_w) {
                continue;
            }
            int dx = 2 * i + 1 - n;
            int d2 = dx * dx + dy * dy;
            bool ring = d2 <= 4 * r * r && d2 >= 4 * ri * ri;
            bool dot = d2 <= 4 * rd * rd;
            if (ring || dot) {
                s_fb[(size_t)py * (size_t)s_w + (size_t)px] = JA_LOGO_COL;
            }
        }
    }
}

/* Audius sign: a purple triangle ring, n x n at (x, y) */
#define AU_LOGO_COL 0xC87C
static void au_logo_draw(int x, int y, int n)
{
    if (!s_fb || n < 6) {
        return;
    }
    const int t = n / 6 > 2 ? n / 6 : 2; /* ring thickness */
    const int top = n / 10;
    const int h = n - 2 * top;
    for (int j = 0; j < h; j++) {
        int py = y + top + j;
        if (py < 0 || py >= s_h) {
            continue;
        }
        int half = (j * n / 2) / (h - 1);
        int ih = -1; /* inner hole half width on this row */
        int jj = j - 2 * t;
        if (jj >= 0 && j < h - t) {
            ih = (jj * n / 2) / (h - 1) - t / 2;
        }
        for (int i = -half; i <= half; i++) {
            if (ih >= 0 && i > -ih && i < ih) {
                continue;
            }
            int px = x + n / 2 + i;
            if (px >= 0 && px < s_w) {
                s_fb[(size_t)py * (size_t)s_w + (size_t)px] = AU_LOGO_COL;
            }
        }
    }
}

/* Yandex Music sign, 44x44, 4-bit alpha, two pixels per byte (high nibble first) */
#define YA_LOGO_BIG_N 44
static const uint8_t k_ya_logo_big[968] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x23, 0x00, 0x00, 0x00, 0x00, 0x0D, 0x10, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2E, 0x70, 0x00,
    0x00, 0x00, 0x0C, 0x70, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x04, 0xFA, 0x00, 0x00, 0x00, 0x0A, 0xD0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7F, 0xC2, 0x00, 0x00, 0x09, 0xF5,
    0x00, 0x00, 0x07, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x0A, 0xFE, 0x40, 0x00, 0x07, 0xFC, 0x00, 0x00, 0x2E, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0xCF, 0xF7, 0x00, 0x05, 0xFF, 0x30, 0x00, 0xAF, 0x30,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0xED, 0x82, 0x00, 0x00, 0x00, 0x00, 0x2E, 0xFF, 0xA1,
    0x04, 0xFF, 0xA0, 0x04, 0xFF, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2A, 0xFF, 0xC8,
    0x20, 0x00, 0x00, 0x04, 0xFF, 0xFC, 0x22, 0xFF, 0xF2, 0x0C, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x4C, 0xFF, 0xFD, 0x83, 0x00, 0x00, 0x7F, 0xFF, 0xE5, 0xFF, 0xF9, 0x6F,
    0xFE, 0x00, 0x00, 0x17, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5D, 0xFF, 0xFF, 0xD8, 0x30,
    0x0A, 0xFF, 0xFF, 0xFF, 0xFF, 0xEF, 0xFC, 0x00, 0x18, 0xEC, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x8F, 0xFF, 0xFF, 0xFD, 0x84, 0xCF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFA, 0x28, 0xEF, 0xF2,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0xAF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFE, 0xFF, 0xFF, 0x60, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03,
    0xBF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFA, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0xDF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xD1, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x82, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x22, 0x56,
    0x88, 0xAB, 0xCD, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xEC, 0x97, 0x41,
    0x69, 0xAA, 0xCE, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xF6, 0xCF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xEB, 0x73, 0x00, 0x00, 0x12, 0x55, 0x8A,
    0xAC, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xF5, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x23, 0x58, 0x8A, 0xCD, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFE, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x01, 0xBF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xF9, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2C, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xDF, 0xFF, 0xC2, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0xEF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x53, 0x9E, 0xFF, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x6F, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xC0, 0x00, 0x5A, 0xFA,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0xFF, 0xFF, 0xFF, 0xFD, 0x9F, 0xFF, 0xFF, 0xFF,
    0xFE, 0xFF, 0xF6, 0x00, 0x00, 0x15, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0xBF, 0xFF, 0xFF,
    0xFD, 0x60, 0x7F, 0xFF, 0xFC, 0xFF, 0xFA, 0x7F, 0xFE, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x2D, 0xFF, 0xFF, 0xFF, 0x81, 0x00, 0xAF, 0xFF, 0xF5, 0xBF, 0xFD, 0x09, 0xFF, 0x80,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0xEF, 0xFF, 0xFF, 0x92, 0x00, 0x00, 0xDF, 0xFF,
    0xE1, 0x6F, 0xFF, 0x00, 0xBF, 0xF1, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7F, 0xFF, 0xFF,
    0xA2, 0x00, 0x00, 0x01, 0xFF, 0xFF, 0x80, 0x1F, 0xFF, 0x20, 0x0C, 0xF9, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x0A, 0xFF, 0xFF, 0xC4, 0x00, 0x00, 0x00, 0x04, 0xFF, 0xFF, 0x20, 0x0B, 0xFF, 0x40,
    0x01, 0xDF, 0x20, 0x00, 0x00, 0x00, 0x00, 0x01, 0xCF, 0xFF, 0xC5, 0x00, 0x00, 0x00, 0x00, 0x08,
    0xFF, 0xFA, 0x00, 0x06, 0xFF, 0x60, 0x00, 0x2E, 0xA0, 0x00, 0x00, 0x00, 0x00, 0x2D, 0xFF, 0xD6,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x0A, 0xFF, 0xF4, 0x00, 0x01, 0xFF, 0x80, 0x00, 0x03, 0xF3, 0x00,
    0x00, 0x00, 0x05, 0xFF, 0xE8, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0E, 0xFF, 0xD0, 0x00, 0x00,
    0xBF, 0xA0, 0x00, 0x00, 0x45, 0x00, 0x00, 0x00, 0x7F, 0xF9, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x2F, 0xFF, 0x60, 0x00, 0x00, 0x6F, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0xFA, 0x20,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5F, 0xFE, 0x10, 0x00, 0x00, 0x1F, 0xE0, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x8F, 0xF8, 0x00,
    0x00, 0x00, 0x0B, 0xF1, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0xBF, 0xF2, 0x00, 0x00, 0x00, 0x06, 0xF2, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xEF, 0xA0, 0x00, 0x00, 0x00, 0x01, 0xF5,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0xFF,
    0x40, 0x00, 0x00, 0x00, 0x00, 0xB8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x06, 0xFD, 0x00, 0x00, 0x00, 0x00, 0x00, 0x54, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0xF7, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x0B, 0xF1, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0F, 0x90, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x3F, 0x20, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

static void paint_station_logo(void)
{
    if (s_ya_main == 2 || s_ya_main == 3) {
        restore_rows(LOGO_Y, LOGO_HEIGHT, LOGO_X, LOGO_X + LOGO_WIDTH);
        int lx = LOGO_X + (LOGO_WIDTH - YA_LOGO_BIG_N) / 2, ly = LOGO_Y + (LOGO_HEIGHT - YA_LOGO_BIG_N) / 2;
        if (s_ya_main == 3) {
            ja_logo_draw(lx, ly, YA_LOGO_BIG_N);
        } else {
            au_logo_draw(lx, ly, YA_LOGO_BIG_N);
        }
        return;
    }
    if (s_ya_main) {
        /* the sign is blended: clean the box first so repeated paints do not thicken it */
        restore_rows(LOGO_Y, LOGO_HEIGHT, LOGO_X, LOGO_X + LOGO_WIDTH);
        ya_logo_draw(k_ya_logo_big, YA_LOGO_BIG_N, LOGO_X + (LOGO_WIDTH - YA_LOGO_BIG_N) / 2,
                     LOGO_Y + (LOGO_HEIGHT - YA_LOGO_BIG_N) / 2);
        return;
    }
    if (!s_logo_pix) {
        return;
    }
    display_blit(LOGO_X, LOGO_Y, LOGO_WIDTH, LOGO_HEIGHT, s_logo_pix);
}

#define TRACK_X 8
/* 480x320 SPI panels on the DevKit (ST7796, ILI9488, ILI9486) use the JC3248 layout
 * 1:1; only the small DevKit screens keep the track line 10 px higher. */
#define TRACK_Y (TFT_W == 480 && TFT_H == 320 ? 78 : 68)  /* small panels: 10 px above 78 */
#define TRACK_WX_Y 78
#define TRACK_VU_GAP 16
#define TRACK_W ((VU_X_L - TRACK_VU_GAP) - TRACK_X)
#define TRACK_H 16
#define TRACK_BASE (TRACK_Y + 15)

/* Codec / bitrate left of the VU bars, under the track line: "MP3 128k" -> "MP3" on
 * the first line, "128k" under it, both centred on one axis and the block 5 px from
 * the track line and from the VU. 170% of the normal font, smaller only when a line
 * would not fit (on small screens the clock digits can come up to its left side). */
#define MEDIA_PCT 170
#define MEDIA_GAP 5
#define MEDIA_RATE_PCT(p) (((p) * 70 + 50) / 100)  /* bitrate line: 30% smaller */
#define COL_MEDIA_RATE 0x3D7F                      /* blue */

static void paint_media_label(const char *text)
{
    int right = VU_X_L - MEDIA_GAP;
    int top = TRACK_Y + TRACK_H + MEDIA_GAP;
    int asc1 = (12 * MEDIA_PCT + 50) / 100;
    int line1 = (16 * MEDIA_PCT + 50) / 100;
    int box_h = asc1 + line1 + 4;
    int left = right - UX(110);
    /* clock "HH:MM" (centred, logisoso58): keep clear of its widest form if the rows meet */
    int th = display_logisoso_height();
    if (th < 42) {
        th = 42;
    }
    int clk_asc = display_logisoso_ascent();
    if (clk_asc < 42) {
        clk_asc = 42;
    }
    if (clk_asc > th) {
        clk_asc = th;
    }
    int clk_top = time_baseline(th) - clk_asc - 2;
    if (top + box_h > clk_top) {
        int cx = display_logisoso_center_x("88:88", s_w);
        int clk_right = cx + display_logisoso_width("88:88") + 2;
        if (left < clk_right + MEDIA_GAP) {
            left = clk_right + MEDIA_GAP;
        }
    }
    int avail = right - left;
    if (avail > 0) {
        restore_rows(top, box_h, left, right);
    }
    if (!text || !text[0] || avail < 16) {
        return;
    }
    char codec[16];
    const char *rate = strchr(text, ' ');
    size_t cl = rate ? (size_t)(rate - text) : strlen(text);
    if (cl >= sizeof(codec)) {
        cl = sizeof(codec) - 1;
    }
    memcpy(codec, text, cl);
    codec[cl] = 0;
    while (rate && *rate == ' ') {
        rate++;
    }
    /* the bitrate line is 30% smaller than the codec line and blue */
    int pct = MEDIA_PCT;
    while (pct > 60 && (display_utf8_width_pct(codec, pct) > avail ||
                        (rate && display_utf8_width_pct(rate, MEDIA_RATE_PCT(pct)) > avail))) {
        pct -= 5;
    }
    int rpct = MEDIA_RATE_PCT(pct);
    int asc = (12 * pct + 50) / 100;
    int lh = (16 * pct + 50) / 100;
    int asc2 = (12 * rpct + 50) / 100;
    int w1 = display_utf8_width_pct(codec, pct);
    int w2 = (rate && rate[0]) ? display_utf8_width_pct(rate, rpct) : 0;
    int cx = right - (w1 > w2 ? w1 : w2) / 2;  /* block flush to the VU side */
    int b1 = top + asc;
    display_draw_utf8_pct(cx - w1 / 2, b1, COL_ACCENT, codec, pct);
    if (w2 > 0) {
        /* same gap under the codec line as before, the smaller line hangs from it */
        display_draw_utf8_pct(cx - w2 / 2, b1 + (lh - asc) + asc2, COL_MEDIA_RATE, rate, rpct);
    }
}

/* Track progress on the main screen (SD-USB / DLNA / BT / Yandex): a thin bar under
 * the heading, as on the Yandex tab, centred on the heading. */
#define TRK_HEAD_BASE (TFT_H < 280 ? 64 : UY(72))
#define TRK_BAR_H 3
#define TRK_BAR_Y (TRACK_Y - TRK_BAR_H + 1) /* between the heading and the track line */
static int s_trk_prog = -1;
static int s_trk_prog_shown;
static char s_trk_head[96];
static int s_trk_head_x;
static int s_trk_head_w;
static uint16_t s_trk_head_col;

void display_set_track_progress(int permille)
{
    s_trk_prog = permille < 0 ? -1 : (permille > 1000 ? 1000 : permille);
}

static void trk_prog_geom(int *px, int *pw)
{
    /* same length as the bar on the Yandex tab */
    int w = s_w - (UX(12) + COVER_SIDE + UX(14)) - UX(8);
    if (w > LOGO_X - 8) {
        w = LOGO_X - 8;
    }
    int cx = s_trk_head[0] ? s_trk_head_x + s_trk_head_w / 2 : LOGO_X / 2;
    int x = cx - w / 2;
    if (x + w > LOGO_X - 4) {
        x = LOGO_X - 4 - w;
    }
    if (x < 4) {
        x = 4;
    }
    *px = x;
    *pw = w;
}

static void paint_track_progress(void)
{
    int x, w;
    trk_prog_geom(&x, &w);
    if (s_trk_prog < 0) {
        if (s_trk_prog_shown) {
            restore_rows(TRK_BAR_Y, TRK_BAR_H, x, x + w);
            s_trk_prog_shown = 0;
        }
        return;
    }
    if (!s_fb || w < 8 || TRK_BAR_Y < 0) {
        return;
    }
    int fill = (s_trk_prog * w + 500) / 1000;
    display_fill_rect(x, TRK_BAR_Y, w, TRK_BAR_H, COL_MUTED);
    if (fill > 0) {
        display_fill_rect(x, TRK_BAR_Y, fill, TRK_BAR_H, COL_HEADER);
    }
    s_trk_prog_shown = 1;
}

static void paint_header_buffer(int show, int percent)
{
    int x0, base;
    header_wifi_geom(&x0, &base);
    int left = x0 + 4 * 5 + 10;
    int right = LOGO_X - 6;
    if (TFT_H < 280 && right > TFT_W - 96) {
        right = TFT_W - 96;
    }
    int buf_h = 8;
    int buf_y = base - 10;
    if (right - left < 20) {
        return;
    }
    restore_rows(buf_y - 1, buf_h + 2, left, right);
    (void)show;
    (void)percent;
    return;  /* the buffer bar moved to the bottom line (paint_time_date) */
    if (!show) {
        return;
    }
    if (percent < 0) {
        percent = 0;
    }
    if (percent > 100) {
        percent = 100;
    }
    char pct[8];
    snprintf(pct, sizeof(pct), "%d%%", percent);
    int labw = display_utf8_width(TR("Буф:", "Buf:"));
    int pctw = display_utf8_width(pct);
    int barx = left + labw + 4;
    int bufw = right - barx - pctw - 2;
    if (bufw < 16) {
        barx = left;
        labw = 0;
        bufw = right - left - pctw - 2;
    }
    if (bufw < 12) {
        return;
    }
    if (labw > 0) {
        display_draw_utf8(left, base, COL_TEXT, TR("Буф:", "Buf:"));
    }
    display_fill_rect(barx, buf_y, bufw, buf_h, COL_BG_DARK);
    int fill = (percent * bufw) / 100;
    if (fill > bufw) {
        fill = bufw;
    }
    uint16_t col = percent > 50 ? 0x0640 : (percent > 20 ? 0xC600 : 0xC000);
    if (fill > 0) {
        display_fill_rect(barx, buf_y, fill, buf_h, col);
    }
    display_draw_utf8(barx + bufw + 2, base, COL_TEXT, pct);
}

/* VU scale in dB re a full-scale sine (player_vu_take gives sine-calibrated RMS).
 * The old sqrt(amplitude) scale put 0 dBFS at 90 % and -3 dBFS already in the red,
 * so loud radio sat pinned near the top. */
#define VU_DB_FLOOR (-42.0f)    /* bottom of the bar */
#define VU_DB_YELLOW (-12.0f)
#define VU_DB_RED (-4.0f)
#define VU_RELEASE_DB_S 24.0f   /* fall speed: top to floor in ~1.75 s; rise is instant */
#define VU_PEAK_HOLD_MS 1200

static float s_vu_db_l = VU_DB_FLOOR;
static float s_vu_db_r = VU_DB_FLOOR;
static TickType_t s_vu_at;
static int s_vu_peak_l;
static int s_vu_peak_r;
static TickType_t s_vu_peak_at_l;
static TickType_t s_vu_peak_at_r;

static float vu_db(int level)
{
    if (level <= 0) {
        return VU_DB_FLOOR;
    }
    float db = 20.0f * log10f((float)level / 32767.0f);
    if (db < VU_DB_FLOOR) {
        db = VU_DB_FLOOR;
    }
    if (db > 0.0f) {
        db = 0.0f;
    }
    return db;
}

/* instant attack, linear-in-dB release */
static float vu_ballistics(float prev, float now_db, float dt_s)
{
    float fall = prev - VU_RELEASE_DB_S * dt_s;
    if (fall < VU_DB_FLOOR) {
        fall = VU_DB_FLOOR;
    }
    return now_db > fall ? now_db : fall;
}

static int vu_height(float db)
{
    int maxh = vu_bar_h();
    int h = (int)lrintf((db - VU_DB_FLOOR) / -VU_DB_FLOOR * (float)maxh);
    if (h < 0) {
        h = 0;
    }
    if (h > maxh) {
        h = maxh;
    }
    return h;
}

static void vu_peak(int h, int *peak, TickType_t *at, float dt_s)
{
    TickType_t now = xTaskGetTickCount();
    if (h >= *peak) {
        *peak = h;
        *at = now;
    } else if (now - *at > pdMS_TO_TICKS(VU_PEAK_HOLD_MS)) {
        /* after the hold, the marker falls at the bar's release speed */
        int step = (int)lrintf(VU_RELEASE_DB_S * dt_s / -VU_DB_FLOOR * (float)vu_bar_h());
        *peak -= step > 0 ? step : 1;
        if (*peak < h) {
            *peak = h;
        }
    }
}

static uint16_t vu_color(int y_from_bottom, int vh)
{
    float db = VU_DB_FLOOR + (float)y_from_bottom / (float)vh * -VU_DB_FLOOR;
    return db < VU_DB_YELLOW ? 0x37E0 : (db < VU_DB_RED ? COL_ACCENT : 0xF800);
}

static void paint_vu_bar(int x, int h, int peak)
{
    int y0 = vu_bar_y();
    int vh = vu_bar_h();
    display_fill_rect(x, y0, VU_W, vh, COL_BG_DARK);
    int seg_h = 4;
    int full = h / seg_h;
    for (int s = 0; s < full; s++) {
        int y = y0 + vh - (s + 1) * seg_h;
        display_fill_rect(x, y, VU_W, seg_h, vu_color(s * seg_h, vh));
    }
    int rem = h % seg_h;
    if (rem > 0) {
        int y = y0 + vh - full * seg_h - rem;
        display_fill_rect(x, y, VU_W, rem, vu_color(full * seg_h, vh));
    }
    if (peak > 0 && peak <= vh) {
        int py = y0 + vh - peak;
        display_fill_rect(x, py - 1, VU_W, 2, COL_TEXT);
    }
}

static int s_vu_off;

void display_set_vu_off(int off)
{
    s_vu_off = off ? 1 : 0;
}

static void paint_vu(int left, int right, int playing)
{
    if (s_vu_off) {
        /* FM with the VU switched off in the web settings: no bars, start from zero later */
        s_vu_db_l = s_vu_db_r = VU_DB_FLOOR;
        s_vu_peak_l = s_vu_peak_r = 0;
        return;
    }
    /* time-based release: paint_vu also runs from full redraws, not only the 100 ms tick */
    TickType_t now = xTaskGetTickCount();
    float dt = s_vu_at ? (float)(now - s_vu_at) * (float)portTICK_PERIOD_MS / 1000.0f : 1.0f;
    if (dt > 1.0f) {
        dt = 1.0f;
    }
    s_vu_at = now;
    if (!playing) {
        left = right = 0;  /* falls at the release speed */
    }
    s_vu_db_l = vu_ballistics(s_vu_db_l, vu_db(left), dt);
    s_vu_db_r = vu_ballistics(s_vu_db_r, vu_db(right), dt);
    int h_l = vu_height(s_vu_db_l);
    int h_r = vu_height(s_vu_db_r);
    vu_peak(h_l, &s_vu_peak_l, &s_vu_peak_at_l, dt);
    vu_peak(h_r, &s_vu_peak_r, &s_vu_peak_at_r, dt);
    paint_vu_bar(vu_bar_xl(), h_l, s_vu_peak_l);
    paint_vu_bar(vu_bar_xr(), h_r, s_vu_peak_r);
    int ly = vu_bar_y() - 2;
    if (ly < 12) {
        ly = 12;
    }
    display_draw_utf8(vu_bar_xl(), ly, COL_MUTED, "L");
    display_draw_utf8(vu_bar_xr(), ly, COL_MUTED, "R");
}

void display_refresh_time(const char *time, const char *date, const char *weekday,
                          const char *ip, int show_buffer, int buffer_percent, const char *media)
{
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    int th = display_logisoso_height();
    if (th < 42) {
        th = 42;
    }
    int ascent = display_logisoso_ascent();
    if (ascent < 42) {
        ascent = 42;
    }
    if (ascent > th) {
        ascent = th;
    }
    int cy = time_baseline(th);
    int cx0 = 0;
    int cx1 = VU_X_L;
    if (time && time[0]) {
        int tw = display_logisoso_width(time);
        cx0 = display_logisoso_center_x(time, s_w) - 2;
        cx1 = cx0 + tw + 4;
        if (cx0 < 0) {
            cx0 = 0;
        }
        if (cx1 > VU_X_L) {
            cx1 = VU_X_L;
        }
    }
    restore_rows(cy - ascent - 2, ascent + 8, cx0, cx1);
    restore_band(UY(300), s_h - UY(300));
    paint_time_date(time, date, weekday, ip, show_buffer, buffer_percent);
    paint_header_buffer(0, 0);
    paint_media_label(media);
    paint_track_progress();
    paint_station_logo();
    display_flush();
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}


static int s_tk_x = TRACK_X;
static int s_tk_y = 78;  /* ticker_default() puts TRACK_Y */
static int s_tk_w = -1;
static int s_tk_h = TRACK_H;

static int track_w(void)
{
    return s_tk_w > 0 ? s_tk_w : TRACK_W;
}

static void ticker_place(int x, int y, int w)
{
    s_tk_x = x;
    s_tk_y = y;
    s_tk_w = w;
    s_tk_h = TRACK_H;
}

static void ticker_default(void)
{
    s_tk_x = TRACK_X;
    s_tk_y = TRACK_Y;
    s_tk_w = TRACK_W;
    s_tk_h = TRACK_H;
}

static char s_track[160];
static int s_track_x;
static int s_track_w;
static int s_track_acc;
static TickType_t s_track_tick;

/* Whole-frame refresh is only every 100 ms, with the VU. Two pixels a step
 * stays readable without pinning the Wi-Fi core on a full redraw. */
#define TRACK_PX_PER_S 20

/* Track line: faux bold (2 px strokes) with 2 px extra between letters, so the
 * doubled strokes do not run into each other. */
#define TRACK_BOLD 1
#define TRACK_SPACING 2

static int track_set(const char *text)
{
    if (!text) {
        text = "";
    }
    if (strcmp(s_track, text) == 0) {
        return 0;
    }
    strlcpy(s_track, text, sizeof(s_track));
    display_utf8_trim_tail(s_track);
    s_track_w = s_track[0] ? display_utf8_width_bold(s_track, TRACK_BOLD, TRACK_SPACING) : 0;
    s_track_x = s_tk_x + track_w();
    s_track_acc = 0;
    s_track_tick = xTaskGetTickCount();
    return 1;
}

static int track_fits(void)
{
    int w = track_w();
    return s_track_w > 0 && s_track_w <= w;
}

static int track_advance(void)
{
    if (!s_track[0] || s_track_w <= 0 || track_fits()) {
        return 0;
    }
    TickType_t now = xTaskGetTickCount();
    if (s_track_tick == 0) {
        s_track_tick = now;
        return 0;
    }
    int ms = (int)pdTICKS_TO_MS(now - s_track_tick);
    if (ms < 1) {
        return 0;
    }
    s_track_tick = now;
    if (ms > 120) {
        ms = 120;
    }
    s_track_acc += ms * TRACK_PX_PER_S;
    int px = s_track_acc / 1000;
    if (px < 1) {
        return 0;
    }
    if (px > 2) {
        px = 2;
    }
    s_track_acc -= px * 1000;
    s_track_x -= px;
    if (s_track_x + s_track_w < s_tk_x) {
        s_track_x = s_tk_x + track_w();
    }
    return 1;
}

static void track_paint(void)
{
    if (s_tk_w <= 0) {
        return;
    }
    int x = s_tk_x;
    int y = s_tk_y;
    int w = track_w();
    restore_rows(y, s_tk_h, x, x + w);
    if (!s_track[0]) {
        return;
    }
    s_clip = 1;
    s_cx = x;
    s_cy = y;
    s_cw = w;
    s_ch = s_tk_h;
    int tx = s_track_x;
    if (s_track_w <= w) {
        tx = x + (w - s_track_w) / 2;
        if (tx < x) {
            tx = x;
        }
    }
    display_draw_utf8_bold(tx, y + 15, COL_SCROLL, s_track, TRACK_BOLD, TRACK_SPACING);
    s_clip = 0;
}

void display_refresh_track(const char *track)
{
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    int changed = track_set(track);
    int moved = track_advance();
    if (changed || moved) {
        track_paint();
    }
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

#if defined(PANEL_SPI)
/* SPI panels: push only one rectangle (clipped to the screen). */
static void flush_rect(int x, int y, int w, int h)
{
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (x + w > s_w) {
        w = s_w - x;
    }
    if (y + h > s_h) {
        h = s_h - y;
    }
    if (!s_spi || !s_fb || w <= 0 || h <= 0) {
        return;
    }
    s_flushing = 1;
    display_spi_flush_rect(s_spi, s_fb, s_w, x, y, w, h);
    s_flushing = 0;
}
#endif

void display_refresh_vu(int left, int right, int playing, const char *track)
{
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    int changed = track_set(track);
    int moved = track_advance();
    if (changed || moved) {
        track_paint();
    }
    int vy = vu_bar_y() - 16;
    int vh = vu_bar_h() + 20;
    int vx = vu_bar_xl();
    int vw = vu_bar_xr() + VU_W - vx;
    restore_rows(vy, vh, vx, vx + vw);
    paint_vu(left, right, playing);
#if defined(PANEL_SPI)
    /* SPI: only the VU (+ track line) every 100 ms, the whole frame once a second so
     * anything else drawn meanwhile still shows. A full frame is 137 ms on ILI9488
     * (18-bit, 27 MHz): redrawn every 100 ms it kept the shared SPI bus busy all the
     * time and the XPT2046 touch was almost never read. */
    static int s_vu_frames;
    if (++s_vu_frames >= 10) {
        s_vu_frames = 0;
        display_flush();
    } else {
        if ((changed || moved) && s_tk_w > 0) {
            flush_rect(s_tk_x, s_tk_y, track_w(), s_tk_h);
        }
        flush_rect(vx, vy, vw, vh);
    }
#else
    display_flush();
#endif
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

static uint32_t s_perf_n;
static uint32_t s_perf_ms;
static uint32_t s_perf_max;

void display_flush(void)
{
    if (!s_spi || !s_fb) {
        return;
    }
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    s_flushing = 1;
    TickType_t t0 = xTaskGetTickCount();
#if defined(PANEL_SPI)
    display_spi_flush(s_spi, s_fb, s_w, s_h);
#else
    const int nw = LCD_NATIVE_W;
    const int nh = LCD_NATIVE_H;
    qspi_caset_raset(0, 0, (uint16_t)(nw - 1), (uint16_t)(nh - 1));
    qspi_cmd(LCD_CMD_RAMWR);
    bool first = true;
    for (int ny = 0; ny < nh; ny += STRIPE_H) {
        int rows = STRIPE_H;
        if (ny + rows > nh) {
            rows = nh - ny;
        }
        pack_native_stripe(s_stripe, ny, rows);
        qspi_send_native_stripe(s_stripe, rows * nw, first);
        first = false;
    }
    cs_high();
#endif
    uint32_t took = (uint32_t)pdTICKS_TO_MS(xTaskGetTickCount() - t0);
    s_perf_n++;
    s_perf_ms += took;
    if (took > s_perf_max) {
        s_perf_max = took;
    }
    s_flushing = 0;
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

void display_perf_log(void)
{
    if (s_perf_n) {
        ESP_LOGI(TAG, "screen: %u frames, %u ms each, longest %u ms", (unsigned)s_perf_n,
                 (unsigned)(s_perf_ms / s_perf_n), (unsigned)s_perf_max);
    }
    s_perf_n = s_perf_ms = s_perf_max = 0;
}

void display_flush_rect(int x, int y, int w, int h)
{
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
#if defined(PANEL_SPI)
    flush_rect(x, y, w, h);
#elif defined(DISP_AXS15231B_QSPI)
    /* This panel paints a partial window as two pieces with a gap, or repeats
     * the page on the right. The clip uses a full frame instead. */
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
    display_flush();
    return;
#else
    (void)x;
    (void)y;
    (void)w;
    (void)h;
#endif
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

/* Power-on: the light comes on together with the finished title, never before it.
 * A flush only fills the panel memory, the glass follows a refresh later, and right
 * after display-on the panel may still show random memory: send the title twice and
 * wait in the dark each time. */
#define BL_DARK_MS 120
static void backlight_first_light(void)
{
    if (s_bl_lit) {
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(BL_DARK_MS));
    display_flush();
    vTaskDelay(pdMS_TO_TICKS(BL_DARK_MS));
    s_bl_lit = 1;
    bl_apply(s_bl_now);
}

void display_boot_screen(const char *msg)
{
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    display_fill(0x0000);
    const char *title = "NecRadio";
    int tw = display_logisoso42_width(title);
    int th = display_logisoso42_height();
    int x = (s_w - tw) / 2;
    int y = (s_h + th) / 2;
    if (x < 2) {
        x = 2;
    }
    display_draw_logisoso42(x, y, COL_HEADER, title);
    display_flush();
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
    backlight_first_light();  /* only the first call after power-on does anything */
    if (msg && msg[0]) {
        ESP_LOGI(TAG, "%s", msg);
    }
}

/* One centred line of the layout notice, shrunk until it fits the screen width. */
static void notice_line(int *y, uint16_t col, const char *s, int pct)
{
    int w = display_utf8_width_pct(s, pct);
    while (w > s_w - 8 && pct > 60) {
        pct -= 5;
        w = display_utf8_width_pct(s, pct);
    }
    int x = (s_w - w) / 2;
    *y += (16 * pct + 50) / 100;  /* font line height 16 px at 100% */
    display_draw_utf8_pct(x < 2 ? 2 : x, *y - (4 * pct + 50) / 100, col, s, pct);
    *y += (6 * pct + 50) / 100;
}

void display_relayout_notice(const char *url)
{
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    const int big = s_h >= 280;
    const int p = big ? 130 : 100;
    display_fill(0x0000);
    int y = big ? 24 : 10;
    notice_line(&y, 0xFFE0, TR("Нужно обновить прошивку", "Firmware update needed"), p + 20);
    notice_line(&y, 0xFFE0, TR("один раз по USB", "once over USB"), p + 20);
    y += big ? 12 : 6;
    notice_line(&y, COL_TEXT, TR("Новые версии не помещаются", "New versions do not fit"), p);
    notice_line(&y, COL_TEXT, TR("в старую разметку памяти.", "the old flash layout."), p);
    notice_line(&y, COL_TEXT, TR("Откройте в Chrome или Edge:", "Open in Chrome or Edge:"), p);
    if (url && url[0]) {
        const char *u = url;
        if (strncmp(u, "https://", 8) == 0) {
            u += 8;
        }
        notice_line(&y, 0x3D7F, u, p);
    }
    y += big ? 12 : 6;
    notice_line(&y, COL_MUTED, TR("Подробнее - в веб-интерфейсе радио", "Details: the radio's web page"), p - 10);
    display_flush();
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

static int s_wx_hit[4] = {-1, -1, -1, -1};  /* x0, y0, x1, y1 of the main-screen weather */

bool display_main_weather_hit(int x, int y)
{
    const int pad = 8;
    return s_wx_hit[2] > 0 && x >= s_wx_hit[0] - pad && x <= s_wx_hit[2] + pad &&
           y >= s_wx_hit[1] - pad && y <= s_wx_hit[3] + pad;
}

bool display_main_title_hit(int x, int y)
{
    const int small = TFT_H < 280;
    const int x0 = small ? 4 : 6;
    const int pct = small ? 75 : 100;
    const int base = small ? 1 + (24 * 75) / 100 : 44;
    int tw = display_script_width_pct("NecRadio", pct);
    int top = base - (24 * pct) / 100;
    if (top < 0) {
        top = 0;
    }
    return tw > 0 && x >= x0 - 2 && x < x0 + tw + 6 && y >= top && y <= base + 4;
}

void display_draw_main(const display_main_info_t *info)
{
    if (!info) {
        return;
    }
    ESP_LOGD(TAG, "now_playing %d/%d %s", info->idx + 1, info->count, info->name ? info->name : "");
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    display_fill_bg();
    ticker_default();

    if (TFT_H < 280) {
        /* mystery-quest ascent 24. 75% and the cap-top sits on the first row. */
        display_draw_script_pct(4, 1 + (24 * 75) / 100, COL_HEADER, "NecRadio", 75);
    } else {
        display_draw_script(6, 44, COL_HEADER, "NecRadio");
    }
    paint_wifi_bars(info->wifi_ok, info->wifi_rssi);
    s_logo_pix = info->logo_pix;
    s_ya_main = info->ya_logo;
    paint_header_buffer(info->show_buffer, info->buffer_percent);
    paint_media_label(info->media);
    paint_station_logo();

    if (info->name && info->name[0]) {
        char shown[96];
        utf8_fit(info->name, shown, sizeof(shown), LOGO_X - 12, 2);
        int tw = display_utf8_width_ex(shown, 2);
        int nx = (LOGO_X - tw) / 2;
        if (nx < 4) {
            nx = 4;
        }
        uint16_t hcol = info->browse ? COL_BTN_PRESSED : COL_TEXT;
        display_draw_utf8_ex(nx, TRK_HEAD_BASE, hcol, shown, 2);
        snprintf(s_trk_head, sizeof(s_trk_head), "%s", shown);
        s_trk_head_x = nx;
        s_trk_head_w = tw;
        s_trk_head_col = hcol;
    } else {
        s_trk_head[0] = 0;
    }
    s_trk_prog_shown = 0;  /* the whole frame was just repainted */
    paint_track_progress();

    track_set(info->track);
    track_paint();

    char wt[16];
    snprintf(wt, sizeof(wt), info->weather_fetched ? "%d" : "--",
             (int)(info->weather_temp + (info->weather_temp >= 0 ? 0.5f : -0.5f)));
    /* temperature in the bitrate colour (blue), grey while there is no data yet */
    uint16_t wcol = info->weather_fetched ? COL_MEDIA_RATE : COL_MUTED;
    /* Cloud + temperature about the size of the codec / bitrate block on the right:
     * the cloud top level with that block (5 px under the track line), its left edge
     * 8 px from the screen edge like the track line, the temperature in the bitrate
     * line size. */
    const int big = (TFT_H >= 280);
    int wr = big ? 9 : 7;                           /* cloud radius (was 8 / 6, ~+10%) */
    /* temperature text size, +10% over the bitrate line size */
    int wpct = ((big ? MEDIA_RATE_PCT(MEDIA_PCT) : 100) * 110 + 50) / 100;
    int wicon_x = 8 + 2 * wr;                       /* cloud reaches 2 r left of centre */
    int wicon_y = TRACK_Y + TRACK_H + MEDIA_GAP + 2 * wr; /* and 2 r above it */
    weather_icon_r(wicon_x, wicon_y, info->weather_fetched ? info->weather_code : 3, wr);
    /* temperature centred under the cloud, 4 px below the lowest part of any icon
     * (rain drops / lightning) */
    int wtw = display_utf8_width_pct(wt, wpct);
    int wdw = degree_width(1);
    int wcw = display_utf8_width_pct("C", wpct);
    int wall = wtw + wdw + wcw;
    int wtx = wicon_x - wall / 2;
    if (wtx < 4) {
        wtx = 4;
    }
    int wtop = wicon_y + WX_ICON_BOTTOM(wr) + 4;
    int wty = wtop + (12 * wpct + 50) / 100;  /* baseline: font ascent 12 px at 100% */
    display_draw_utf8_pct(wtx, wty, wcol, wt, wpct);
    draw_degree(wtx + wtw, wty, wcol, 1);
    display_draw_utf8_pct(wtx + wtw + wdw, wty, wcol, "C", wpct);
    /* remember where the weather is: a tap there opens the Weather tab */
    s_wx_hit[0] = wicon_x - 2 * wr < wtx ? wicon_x - 2 * wr : wtx;
    s_wx_hit[1] = wicon_y - 2 * wr;
    s_wx_hit[2] = wicon_x + 2 * wr > wtx + wall ? wicon_x + 2 * wr : wtx + wall;
    s_wx_hit[3] = wty + 4;

    display_draw_button(VOL_MINUS_X, VOL_Y, VOL_BTN_W, VOL_BTN_H, "-", 0, 2);
    display_draw_button(VOL_PLUS_X, VOL_Y, VOL_BTN_W, VOL_BTN_H, "+", 0, 2);
    int bar_y = VOL_Y + (VOL_BTN_H - VOL_BAR_H) / 2;
    display_fill_round_rect(VOL_BAR_X, bar_y, VOL_BAR_W, VOL_BAR_H, 4, COL_BG_DARK);
    int vol = info->volume;
    if (vol < 0) {
        vol = 0;
    }
    if (vol > 100) {
        vol = 100;
    }
    int fill_w = (vol * VOL_BAR_W) / 100;
    if (fill_w > 0) {
        display_fill_round_rect(VOL_BAR_X, bar_y, fill_w, VOL_BAR_H, 4, COL_ACCENT);
    }
    char vs[8];
    snprintf(vs, sizeof(vs), "%d%%", vol);
    int vw = display_utf8_width(vs);
    display_draw_utf8(VOL_BAR_X + (VOL_BAR_W - vw) / 2, bar_y + VOL_BAR_H + 12, COL_TEXT, vs);

    if (s_touch_ui) {
        int start_x = BTN_START_X;
        display_draw_button(start_x, BTN_Y, BTN_W, BTN_H, TR("ПРЕД", "PREV"), 0, 1);
        display_draw_button(start_x + BTN_W + BTN_GAP, BTN_Y, BTN_W, BTN_H, TR("ПУСК", "PLAY"), info->playing, 1);
        display_draw_button(start_x + 2 * (BTN_W + BTN_GAP), BTN_Y, BTN_W, BTN_H, TR("СТОП", "STOP"), 0, 1);
        display_draw_button(start_x + 3 * (BTN_W + BTN_GAP), BTN_Y, BTN_W, BTN_H, TR("СЛЕД", "NEXT"), 0, 1);
        display_draw_button(TAB_BTN_X, TAB_BTN_Y, TAB_BTN_W, TAB_BTN_H, TR("МЕНЮ", "MENU"), 0, 1);
    }

    paint_time_date(info->time, info->date, info->weekday, info->ip, info->show_buffer, info->buffer_percent);
    if (info->alarm && info->alarm[0]) {
        int aw = display_utf8_width(info->alarm);
        int ax = VU_X_L - TRACK_VU_GAP - aw;  /* left of the VU column, above the volume row */
        if (ax < 2) {
            ax = 2;
        }
        display_draw_utf8(ax, UY(214) - MAIN_SHIFT_UP, COL_ACCENT, info->alarm);
    }
    paint_vu(info->vu_left, info->vu_right, info->playing);

    display_flush();
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

void display_now_playing(int idx, int count, const char *name)
{
    display_main_info_t info = {
        .idx = idx,
        .count = count,
        .volume = 70,
        .playing = 1,
        .name = name,
        .ip = "",
        .time = NULL,
        .date = NULL,
        .alarm = NULL,
        .logo_pix = NULL,
    };
    display_draw_main(&info);
}

/* Stations list geometry, shared with the touch handling in ui.c. The << >> buttons sit
 * exactly halfway between the last list row and the HOME / MENU row, right above HOME and
 * MENU. On short screens (320x240) the list drops to 4 rows so they still fit. */
#define LIST_Y0 50
#define LIST_ROW_H 28
#define LIST_ROW_BOX 24
static int s_list_prev_r[4] = {-1, -1, -1, -1};
static int s_list_next_r[4] = {-1, -1, -1, -1};

static int list_arrow_h(void)
{
    int h = UY(34);
    return h < 22 ? 22 : h;
}

int display_list_rows(void)
{
    int avail = NAV_BTN_Y - LIST_Y0 - list_arrow_h() - 8;
    int r = (avail + (LIST_ROW_H - LIST_ROW_BOX)) / LIST_ROW_H;
    if (r > 5) {
        r = 5;
    }
    if (r < 3) {
        r = 3;
    }
    return r;
}

/* -1 = << (previous page), 1 = >> (next page), 0 = neither */
int display_list_arrow_hit(int x, int y)
{
    if (s_list_prev_r[0] >= 0 && x >= s_list_prev_r[0] && x < s_list_prev_r[2] && y >= s_list_prev_r[1] &&
        y < s_list_prev_r[3]) {
        return -1;
    }
    if (s_list_next_r[0] >= 0 && x >= s_list_next_r[0] && x < s_list_next_r[2] && y >= s_list_next_r[1] &&
        y < s_list_next_r[3]) {
        return 1;
    }
    return 0;
}

void display_draw_list(const display_list_info_t *info)
{
    if (!info) {
        return;
    }
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    display_fill_bg();
    display_draw_utf8_ex(10, 30, COL_TEXT, TR("Станции", "Stations"), 2);
    display_draw_button(SRC_PWR_X, SRC_PWR_Y, SRC_PWR_W, SRC_PWR_H, info->pwr_on ? TR("ВКЛ", "ON") : TR("ВЫКЛ", "OFF"),
                        info->pwr_on, 1);

    int total = 0;
    for (int i = 0; i < info->count; i++) {
        if (!info->is_stream || info->is_stream(i)) {
            total++;
        }
    }
    const int rows = display_list_rows();
    int pages = (total + rows - 1) / rows;
    if (pages < 1) {
        pages = 1;
    }
    int off = info->offset;
    if (off < 0) {
        off = 0;
    }
    int page = off / rows + 1;

    int y = LIST_Y0;
    int shown = 0;
    int skipped = 0;
    for (int i = 0; i < info->count && shown < rows; i++) {
        if (info->is_stream && !info->is_stream(i)) {
            continue;
        }
        if (skipped < off) {
            skipped++;
            continue;
        }
        const char *nm = info->name ? info->name(i) : "";
        if (i == info->current) {
            display_fill_rect(0, y, s_w, LIST_ROW_BOX, COL_ACCENT);
            display_draw_utf8(15, y + 16, 0x0000, nm);
        } else {
            display_draw_utf8(15, y + 16, COL_TEXT, nm);
        }
        y += LIST_ROW_H;
        shown++;
    }

    /* << page / pages >> centred in the gap between the list and HOME / MENU */
    int gap_top = LIST_Y0 + (rows - 1) * LIST_ROW_H + LIST_ROW_BOX;
    int gap_bot = NAV_BTN_Y;
    int ah = list_arrow_h();
    if (ah > gap_bot - gap_top - 4) {
        ah = gap_bot - gap_top - 4;
    }
    int ay = gap_top + (gap_bot - gap_top - ah) / 2;
    int mid_base = ay + ah / 2 + 6;
    s_list_prev_r[0] = s_list_next_r[0] = -1;
    if (pages > 1) {
        /* tap zones fill the whole gap height, a little wider than the buttons */
        int zy0 = gap_top + 2;
        int zy1 = gap_bot - 2;
        if (page > 1) {
            display_draw_button(NAV_BACK_X, ay, NAV_BTN_W, ah, "<<", 0, 2);
            s_list_prev_r[0] = 0;
            s_list_prev_r[1] = zy0;
            s_list_prev_r[2] = NAV_BACK_X + NAV_BTN_W + UX(20);
            s_list_prev_r[3] = zy1;
        }
        if (page < pages) {
            display_draw_button(TAB_BTN_X, ay, TAB_BTN_W, ah, ">>", 0, 2);
            s_list_next_r[0] = TAB_BTN_X - UX(20);
            s_list_next_r[1] = zy0;
            s_list_next_r[2] = s_w;
            s_list_next_r[3] = zy1;
        }
        char pg[32];
        snprintf(pg, sizeof(pg), "%d / %d", page, pages);
        int pw = display_utf8_width_ex(pg, 2);
        display_draw_utf8_ex((s_w - pw) / 2, mid_base + 4, COL_TEXT, pg, 2);
    } else {
        const char *h = TR("Нажмите станцию = играть", "Tap station = Play");
        display_draw_utf8((s_w - display_utf8_width(h)) / 2, mid_base, COL_MUTED, h);
    }
    draw_nav_buttons(1);

    display_flush();
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

void display_draw_bt(const display_bt_info_t *info)
{
    if (!info) {
        return;
    }
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    display_fill_bg();
    display_draw_utf8_ex(10, 30, COL_TEXT, "Bluetooth", 2);
    display_draw_button(SRC_PWR_X, SRC_PWR_Y, SRC_PWR_W, SRC_PWR_H, info->pwr_on ? TR("ВКЛ", "ON") : TR("ВЫКЛ", "OFF"),
                        info->pwr_on || ap_btn(0), 1);
    if (s_ap_layout) {
        int tw = display_utf8_width_ex("Bluetooth", 2);
        int x0 = 10 + tw + 8;
        int x1 = SRC_PWR_X - 8;
        if (x1 > x0 + 24) {
            ticker_place(x0, 14, x1 - x0);
            track_set(info->track ? info->track : "");
            track_paint();
        }
    }

    const char *st = info->status ? info->status : "";
    int tw = display_utf8_width_ex(st, 2);
    int sx = (s_w - tw) / 2;
    if (sx < 2) {
        sx = 2;
    }
    display_draw_utf8_ex(sx, UY(100), COL_HEADER, st, 2);

    const char *phone;
    if (info->phone && info->phone[0]) {
        phone = info->phone;
    } else if (info->connected) {
        phone = TR("Подключено", "Connected");
    } else if (info->bt_on) {
        phone = TR("Ждём телефон", "Waiting for phone");
    } else {
        phone = TR("Телефон не подключён", "Phone not connected");
    }
    int pw = display_utf8_width(phone);
    int px = (s_w - pw) / 2;
    if (px < 2) {
        px = 2;
    }
    display_draw_utf8(px, UY(140), COL_TEXT, phone);

    const char *track = (info->track && info->track[0]) ? info->track : TR("Включите музыку на телефоне", "Play from phone");
    int trw = display_utf8_width(track);
    int tx = (s_w - trw) / 2;
    if (tx < 2) {
        tx = 2;
    }
    display_draw_utf8(tx, UY(168), COL_SCROLL, track);

    int onW = UX(100);
    int onH = UY(32);
    int onX = (s_w - onW) / 2;
    display_draw_button(onX, UY(196), onW, onH, info->bt_on ? TR("ВЫКЛ", "OFF") : TR("ВКЛ", "ON"),
                        info->bt_on || ap_btn(0), 1);

    int n = 5;
    int gap = UX(8);
    int right = s_ap_layout ? vu_bar_xl() - 8 : s_w;
    int btnW = (right - UX(20) - gap * (n - 1)) / n;
    if (btnW < UX(48)) {
        btnW = UX(48);
    }
    int startX = UX(10);
    const char *lab[] = {TR("ПРЕД", "PREV"), TR("ПУСК", "PLAY"), TR("ПАУЗА", "PAUSE"), TR("СТОП", "STOP"), TR("СЛЕД", "NEXT")};
    for (int i = 0; i < n; i++) {
        display_draw_button(startX + i * (btnW + gap), UY(232), btnW, UY(28), lab[i], ap_btn(1 + i), 1);
    }
    if (s_ap_layout && s_ap_car_on && s_ap_car_sel == 6) {
        display_set_nav_focus(1);
    }
    draw_nav_buttons(0);
    if (s_ap_layout) {
        paint_vu(s_ap_vl, s_ap_vr, s_ap_vp);
    }

    display_flush();
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

/* Yandex tab geometry, shared by the drawing and display_ya_hit() */
#define YA_VOL_Y  UY(178)
#define YA_ROW_Y  UY(232)
#define YA_ROW_N  4

/* volume row like the home screen; the AP layout has its own volume row at the bottom */
static bool ya_has_vol(void)
{
    return !s_ap_layout;
}

static int s_ya_list_btn; /* the tab drawn last has the LIST button */

static void ya_wave_rect(int *x, int *y, int *w, int *h)
{
    if (s_ap_layout) {
        *w = UX(170);
        *h = UY(34);
        *x = (s_w - *w) / 2;
        *y = UY(186);
        return;
    }
    /* bottom row, between HOME and MENU */
    *x = NAV_BACK_X + NAV_BTN_W + BTN_GAP;
    *w = TAB_BTN_X - BTN_GAP - *x;
    *y = NAV_BTN_Y;
    *h = NAV_BTN_H;
    if (s_ya_list_btn) {
        *w = (*w - BTN_GAP) / 2;
    }
}

/* right half of the wave button's place */
static bool ya_list_rect(int *x, int *y, int *w, int *h)
{
    if (!s_ya_list_btn || s_ap_layout) {
        return false;
    }
    ya_wave_rect(x, y, w, h);
    *x += *w + BTN_GAP;
    return true;
}

static void ya_row_geom(int *start, int *btn_w, int *gap)
{
    *gap = UX(8);
    *btn_w = (s_w - UX(20) - *gap * (YA_ROW_N - 1)) / YA_ROW_N;
    *start = UX(10);
}

/* encoder cursor: a frame, as a lit button alone looks like POWER in its ON state */
static void ya_focus_frame(int focus)
{
    int x, y, w, h;
    if (focus == YA_BTN_WAVE) {
        ya_wave_rect(&x, &y, &w, &h);
    } else if (focus == YA_BTN_LIST && ya_list_rect(&x, &y, &w, &h)) {
        /* the frame below */
    } else if (focus >= YA_BTN_PREV && focus <= YA_BTN_NEXT) {
        int start, gap;
        ya_row_geom(&start, &w, &gap);
        x = start + (focus - YA_BTN_PREV) * (w + gap);
        y = YA_ROW_Y;
        h = UY(28);
    } else if (focus == YA_BTN_PWR) {
        x = SRC_PWR_X;
        y = SRC_PWR_Y;
        w = SRC_PWR_W;
        h = SRC_PWR_H;
    } else if (focus == YA_BTN_HOME) {
        x = NAV_BACK_X;
        y = NAV_BTN_Y;
        w = NAV_BTN_W;
        h = NAV_BTN_H;
    } else if (focus == YA_BTN_MENU) {
        x = TAB_BTN_X;
        y = TAB_BTN_Y;
        w = TAB_BTN_W;
        h = TAB_BTN_H;
    } else {
        return;
    }
    display_draw_round_rect(x, y, w, h, 6, COL_ACCENT);
    display_draw_round_rect(x + 1, y + 1, w - 2, h - 2, 5, COL_ACCENT);
}

/* one-line text in [x, x + max), cut with ".." */
static void ya_text(int x, int y, int max, uint16_t col, const char *s)
{
    char buf[200];
    strlcpy(buf, s ? s : "", sizeof(buf));
    size_t n = strlen(buf);
    if (display_utf8_width(buf) > max) {
        while (n > 0 && display_utf8_width(buf) > max - display_utf8_width("..")) {
            do {
                n--;
            } while (n > 0 && ((unsigned char)buf[n] & 0xC0) == 0x80);
            buf[n] = 0;
        }
        strlcat(buf, "..", sizeof(buf));
    }
    display_draw_utf8(x, y, col, buf);
}

/* label, or a shorter one when it does not fit the button (glyphs are 8 px, 2 px margin) */
static const char *lab_fit(const char *lab, const char *alt, int w)
{
    return display_utf8_width(lab) <= w - 4 ? lab : alt;
}

void display_draw_ya(const display_ya_info_t *info)
{
    if (!info) {
        return;
    }
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    s_ya_list_btn = info->list_btn;
    display_fill_bg();
    const char *hdr = info->service == 2 ? "Jamendo" : info->service ? "Audius" : TR("Яндекс", "Yandex");
    display_draw_utf8_ex(10, 30, COL_TEXT, hdr, 2);
    if (info->service == 2) {
        ja_logo_draw(10 + display_utf8_width_ex(hdr, 2) + UX(8) + 25, SRC_PWR_Y + SRC_PWR_H / 2 - YA_LOGO_N / 2,
                     YA_LOGO_N);
    } else if (info->service) {
        au_logo_draw(10 + display_utf8_width_ex(hdr, 2) + UX(8) + 25, SRC_PWR_Y + SRC_PWR_H / 2 - YA_LOGO_N / 2,
                     YA_LOGO_N);
    } else {
        ya_logo(10 + display_utf8_width_ex(hdr, 2) + UX(8) + 25, SRC_PWR_Y + SRC_PWR_H / 2 - YA_LOGO_N / 2);
    }
    display_draw_button(SRC_PWR_X, SRC_PWR_Y, SRC_PWR_W, SRC_PWR_H, info->pwr_on ? TR("ВКЛ", "ON") : TR("ВЫКЛ", "OFF"),
                        info->pwr_on, 1);

    /* cover on the left, text to its right */
    int cs = info->cover_side > 0 ? info->cover_side : COVER_SIDE;
    int cx = UX(12);
    int cy = UY(48);
    if (info->cover) {
        display_blit(cx, cy, cs, cs, info->cover);
    } else {
        display_fill_rect(cx, cy, cs, cs, COL_MUTED);
        display_fill_rect(cx + 2, cy + 2, cs - 4, cs - 4, 0x10A2);
        const char *ph = info->service == 2 ? "J" : info->service ? "A" : "Y";
        int nw = display_utf8_width_ex(ph, 2);
        display_draw_utf8_ex(cx + (cs - nw) / 2, cy + cs / 2 + 8, COL_MUTED, ph, 2);
    }
    int tx = cx + cs + UX(14);
    int tmax = s_w - tx - UX(8);

    const char *st = info->status ? info->status : "";
    if (display_utf8_width_ex(st, 2) <= tmax) {
        display_draw_utf8_ex(tx, UY(80), COL_HEADER, st, 2);
    } else {
        ya_text(tx, UY(80), tmax, COL_HEADER, st);
    }
    ya_text(tx, UY(114), tmax, COL_TEXT, info->artist && info->artist[0] ? info->artist : "");
    const char *wave = info->service ? (info->wave_label ? info->wave_label : "") : TR("Моя волна", "My Wave");
    ya_text(tx, UY(140), tmax, COL_SCROLL, info->title && info->title[0] ? info->title : wave);
    if (info->progress >= 0) {
        int bx = tx;
        int bw = tmax;
        int bh = UY(5) < 3 ? 3 : UY(5);
        int by = UY(160);
        int fill = info->progress > 1000 ? bw : bw * info->progress / 1000;
        display_fill_rect(bx, by, bw, bh, COL_MUTED);
        if (fill > 0) {
            display_fill_rect(bx, by, fill, bh, COL_HEADER);
        }
    }

    int wx, wy, ww, wh;
    ya_wave_rect(&wx, &wy, &ww, &wh);
    display_draw_button(wx, wy, ww, wh,
                        info->service ? wave : lab_fit(TR("МОЯ ВОЛНА", "MY WAVE"), TR("ВОЛНА", "WAVE"), ww),
                        info->focus == YA_BTN_WAVE, 1);
    if (ya_list_rect(&wx, &wy, &ww, &wh)) {
        display_draw_button(wx, wy, ww, wh, TR("СПИСОК", "LIST"), info->focus == YA_BTN_LIST, 1);
    }

    if (ya_has_vol()) {
        display_draw_button(VOL_MINUS_X, YA_VOL_Y, VOL_BTN_W, VOL_BTN_H, "-", 0, 2);
        display_draw_button(VOL_PLUS_X, YA_VOL_Y, VOL_BTN_W, VOL_BTN_H, "+", 0, 2);
        int bar_y = YA_VOL_Y + (VOL_BTN_H - VOL_BAR_H) / 2;
        display_fill_round_rect(VOL_BAR_X, bar_y, VOL_BAR_W, VOL_BAR_H, 4, COL_BG_DARK);
        int vol = info->volume < 0 ? 0 : (info->volume > 100 ? 100 : info->volume);
        int fill_w = (vol * VOL_BAR_W) / 100;
        if (fill_w > 0) {
            display_fill_round_rect(VOL_BAR_X, bar_y, fill_w, VOL_BAR_H, 4, COL_ACCENT);
        }
        char vs[8];
        snprintf(vs, sizeof(vs), "%d%%", vol);
        int vw = display_utf8_width(vs);
        display_draw_utf8(VOL_BAR_X + (VOL_BAR_W - vw) / 2, bar_y + VOL_BAR_H + 12, COL_TEXT, vs);
    }

    int start, bw, gap;
    ya_row_geom(&start, &bw, &gap);
    const char *lab[YA_ROW_N] = {TR("ПРЕД", "PREV"), info->playing ? TR("ПАУЗА", "PAUSE") : TR("ПУСК", "PLAY"),
                                 TR("СТОП", "STOP"), TR("СЛЕД", "NEXT")};
    for (int i = 0; i < YA_ROW_N; i++) {
        display_draw_button(start + i * (bw + gap), YA_ROW_Y, bw, UY(28), lab[i], info->focus == YA_BTN_PREV + i, 1);
    }
    draw_nav_buttons(0);
    ya_focus_frame(info->focus);

    display_flush();
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

int display_ya_hit(int x, int y)
{
    int wx, wy, ww, wh;
    ya_wave_rect(&wx, &wy, &ww, &wh);
    if (x >= wx && x < wx + ww && y >= wy - UY(6) && y < wy + wh + UY(6)) {
        return YA_BTN_WAVE;
    }
    if (ya_list_rect(&wx, &wy, &ww, &wh) && x >= wx && x < wx + ww && y >= wy - UY(6) && y < wy + wh + UY(6)) {
        return YA_BTN_LIST;
    }
    if (ya_has_vol() && y >= YA_VOL_Y - UY(4) && y <= YA_VOL_Y + VOL_BTN_H + UY(4)) {
        if (x >= VOL_MINUS_X && x < VOL_MINUS_X + VOL_BTN_W) {
            return YA_BTN_VOL_DOWN;
        }
        if (x >= VOL_PLUS_X && x < VOL_PLUS_X + VOL_BTN_W) {
            return YA_BTN_VOL_UP;
        }
        if (x >= VOL_BAR_X && x <= VOL_BAR_X + VOL_BAR_W) {
            return YA_BTN_VOL_BAR;
        }
    }
    if (y >= YA_ROW_Y - UY(4) && y <= YA_ROW_Y + UY(28) + UY(4)) {
        int start, bw, gap;
        ya_row_geom(&start, &bw, &gap);
        for (int i = 0; i < YA_ROW_N; i++) {
            int bx = start + i * (bw + gap);
            if (x >= bx - gap / 2 && x < bx + bw + gap / 2) {
                return YA_BTN_PREV + i;
            }
        }
    }
    return 0;
}

/* the list rows end above the button row (YA_ROW_Y) on every panel */
#define YA_LIST_Y  UY(50)
#define YA_LIST_H  UY(36)

static void ya_list_btn_geom(int i, int *x, int *w)
{
    const int gap = UX(8);
    *w = (s_w - UX(20) - gap * 2) / 3;
    *x = UX(10) + i * (*w + gap);
}

void display_draw_ya_list(const display_ya_list_t *info)
{
    if (!info) {
        return;
    }
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    display_fill_bg();
    const char *hdr = TR("Яндекс", "Yandex");
    display_draw_utf8_ex(10, 30, COL_TEXT, hdr, 2);
    display_draw_button(SRC_PWR_X, SRC_PWR_Y, SRC_PWR_W, SRC_PWR_H, info->pwr_on ? TR("ВКЛ", "ON") : TR("ВЫКЛ", "OFF"),
                        info->pwr_on, 1);
    const int n = info->count;
    const int cursor = info->cursor < 0 ? 0 : info->cursor;
    const int off = cursor / YA_LIST_ROWS * YA_LIST_ROWS;
    if (n <= 0) {
        ya_text(UX(20), UY(130), s_w - UX(40), COL_MUTED, TR("Список пуст", "The list is empty"));
        ya_text(UX(20), UY(160), s_w - UX(40), COL_MUTED, TR("Включите «Мою волну»", "Start My Wave"));
    } else {
        char num[24];
        snprintf(num, sizeof(num), "%d / %d", cursor + 1, n);
        display_draw_utf8(10 + display_utf8_width_ex(hdr, 2) + UX(14), 28, COL_MUTED, num);
    }
    for (int r = 0; r < YA_LIST_ROWS && off + r < n; r++) {
        const int i = off + r;
        const int y = YA_LIST_Y + r * YA_LIST_H;
        const bool cur = i == info->current;
        char name[200];
        info->row(i, name, sizeof(name));
        if (cur) {
            display_fill_rect(0, y, s_w, YA_LIST_H - 2, COL_ACCENT);
        }
        if (i == cursor) {
            display_draw_round_rect(1, y, s_w - 2, YA_LIST_H - 2, 4, COL_TEXT);
        }
        ya_text(10, y + (YA_LIST_H - 2) / 2 + 5, s_w - 20, cur ? 0x0000 : COL_TEXT, name);
    }
    const char *lab[3] = {off > 0 ? "<<" : "", TR("ПЛЕЕР", "PLAYER"), off + YA_LIST_ROWS < n ? ">>" : ""};
    for (int i = 0; i < 3; i++) {
        int x, w;
        ya_list_btn_geom(i, &x, &w);
        if (lab[i][0]) {
            display_draw_button(x, YA_ROW_Y, w, UY(28), lab[i], 0, 1);
        }
    }
    draw_nav_buttons(0);
    display_flush();
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

int display_ya_list_hit(int x, int y)
{
    if (y >= YA_LIST_Y && y < YA_LIST_Y + YA_LIST_ROWS * YA_LIST_H) {
        return YA_LIST_ROW1 + (y - YA_LIST_Y) / YA_LIST_H;
    }
    if (y >= YA_LIST_Y + YA_LIST_ROWS * YA_LIST_H && y <= YA_ROW_Y + UY(28) + UY(4)) {
        for (int i = 0; i < 3; i++) {
            int bx, w;
            ya_list_btn_geom(i, &bx, &w);
            if (x >= bx && x < bx + w) {
                return YA_LIST_PGUP + i;
            }
        }
    }
    return 0;
}

void display_draw_fm(const display_fm_info_t *info)
{
    if (!info) {
        return;
    }
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    display_fill_bg();
    display_draw_utf8_ex(10, 30, COL_TEXT, TR("FM-радио", "FM Radio"), 2);
    if (s_touch_ui || s_ap_layout) {
        display_draw_button(SRC_PWR_X, SRC_PWR_Y, SRC_PWR_W, SRC_PWR_H, info->pwr_on ? TR("ВКЛ", "ON") : TR("ВЫКЛ", "OFF"),
                            info->pwr_on || ap_btn(2), 1);
    }
    if (s_ap_layout) {
        int tw = display_utf8_width_ex(TR("FM-радио", "FM Radio"), 2);
        int x0 = 10 + tw + 8;
        int x1 = SRC_PWR_X - 8;
        if (x1 > x0 + 24) {
            ticker_place(x0, 14, x1 - x0);
            const char *tk = info->rds;
            if (!tk || !tk[0]) {
                tk = info->fav_name;
            }
            track_set(tk ? tk : "");
            track_paint();
        }
    }

    if (!info->present) {
        display_draw_utf8(UX(30), UY(100), COL_TEXT, TR("RDA5807M не найден на I2C", "RDA5807M not found on I2C"));
        char pins[48];  /* the pins really used (flasher), not the JC3248 ones */
        snprintf(pins, sizeof(pins), "SDA=GPIO%d  SCL=GPIO%d  VCC=3.3V", (int)FM_SDA, (int)FM_SCL);
        display_draw_utf8(UX(30), UY(124), COL_TEXT, pins);
        display_draw_utf8(UX(30), UY(148), COL_TEXT, TR("GND=GND  ANT=провод ~75 см", "GND=GND  ANT=wire ~75cm"));
        display_draw_utf8(UX(30), UY(180), COL_TEXT, TR("Звук: L/R модуля на усилитель", "Audio: module L/R to analog amp"));
    } else {
        const char *ft = info->freq ? info->freq : "--.--";
        int fw = display_logisoso42_width(ft);
        int fx = (s_w - fw) / 2;
        if (fx < 2) {
            fx = 2;
        }
        display_draw_logisoso42(fx, 108, info->browse ? COL_BTN_PRESSED : COL_HEADER, ft);
        display_draw_utf8(UX(210), UY(124), COL_MUTED, TR("МГц", "MHz"));

        char rds_buf[24];
        const char *rds_s;
        if (info->scanning) {
            snprintf(rds_buf, sizeof(rds_buf), TR("СКАН %d", "SCAN %d"), info->scan_count);
            rds_s = rds_buf;
        } else if (info->rds && info->rds[0]) {
            rds_s = info->rds;
        } else {
            rds_s = info->fm_on ? TR("Настройка...", "Tuning...") : TR("Выкл", "Off");
        }
        int rw = display_utf8_width_ex(rds_s, 2);
        int rx = (s_w - rw) / 2;
        if (rx < 2) {
            rx = 2;
        }
        display_draw_utf8_ex(rx, 150, COL_TEXT, rds_s, 2);

        char line[64];
        snprintf(line, sizeof(line), "%s  %s  RSSI %d  %d%%", info->fm_on ? TR("ВКЛ", "ON") : TR("ВЫКЛ", "OFF"),
                 info->stereo ? TR("СТЕРЕО", "STEREO") : TR("МОНО", "MONO"), info->rssi, info->volume);
        if (info->fav_count > 0) {
            char extra[32];
            snprintf(extra, sizeof(extra), TR("  ИЗБ %d/%d", "  FAV %d/%d"), info->fav_index + 1, info->fav_count);
            strlcat(line, extra, sizeof(line));
        }
        int iw = display_utf8_width(line);
        int ix = (s_w - iw) / 2;
        if (ix < 2) {
            ix = 2;
        }
        display_draw_utf8(ix, 164, COL_SCROLL, line);

        if (s_touch_ui && !s_ap_layout) {
            display_draw_button(VOL_MINUS_X, FM_VOL_Y, VOL_BTN_W, FM_VOL_H, "-", 0, 2);
            display_draw_button(VOL_PLUS_X, FM_VOL_Y, VOL_BTN_W, FM_VOL_H, "+", 0, 2);
            int barY = FM_VOL_Y + (FM_VOL_H - VOL_BAR_H) / 2;
            display_fill_round_rect(VOL_BAR_X, barY, VOL_BAR_W, VOL_BAR_H, 4, COL_BG_DARK);
            int fillW = (info->volume * VOL_BAR_W) / 100;
            if (fillW > 0) {
                display_fill_round_rect(VOL_BAR_X, barY, fillW, VOL_BAR_H, 4, COL_ACCENT);
            }
        }
    }

    if (s_touch_ui || s_ap_layout) {
        int btnW = UX(80);
        int btnH = UY(28);
        int gap = UX(10);
        int startX = UX(10);
        int btnY = UY(204);
        int btnY2 = UY(236);
        if (s_ap_layout) {
            int room = vu_bar_xl() - 16;
            btnW = (room - gap * 4) / 5;
            if (btnW < UX(48)) {
                btnW = UX(48);
            }
        }
        display_draw_button(startX, btnY, btnW, btnH, lab_fit(TR("ПОИСК-", "SEEK-"), "<<", btnW), ap_btn(0), 1);
        display_draw_button(startX + btnW + gap, btnY, btnW, btnH, "-0.1", ap_btn(1), 1);
        display_draw_button(startX + 2 * (btnW + gap), btnY, btnW, btnH, info->fm_on ? TR("ВЫКЛ", "OFF") : TR("ВКЛ", "ON"),
                            info->fm_on || ap_btn(2), 1);
        display_draw_button(startX + 3 * (btnW + gap), btnY, btnW, btnH, "+0.1", ap_btn(3), 1);
        display_draw_button(startX + 4 * (btnW + gap), btnY, btnW, btnH, lab_fit(TR("ПОИСК+", "SEEK+"), ">>", btnW), ap_btn(4), 1);
        display_draw_button(startX, btnY2, btnW, btnH, info->scanning ? TR("СТОП", "STOP") : TR("СКАН", "SCAN"),
                            info->scanning || ap_btn(5), 1);
        display_draw_button(startX + btnW + gap, btnY2, btnW, btnH, TR("СОХР", "STAR"), ap_btn(6), 1);
        display_draw_button(startX + 2 * (btnW + gap), btnY2, btnW, btnH, TR("ИЗБ-", "FAV-"), ap_btn(7), 1);
        display_draw_button(startX + 3 * (btnW + gap), btnY2, btnW, btnH, TR("ИЗБ+", "FAV+"), ap_btn(8), 1);
        /* Wi-Fi while FM plays: on (modem power save) / off (lit = Wi-Fi will be stopped) */
        display_draw_button(startX + 4 * (btnW + gap), btnY2, btnW, btnH,
                            info->wifi_off ? lab_fit(TR("WiFi ВЫКЛ", "WiFi OFF"), "noWiFi", btnW)
                                           : lab_fit(TR("WiFi ВКЛ", "WiFi ON"), "WiFi", btnW),
                            info->wifi_off, 1);
    }

    if (info->fav_name && info->fav_name[0]) {
        display_draw_utf8(UX(10), UY(264), COL_MUTED, info->fav_name);
    }
    if (s_ap_layout && s_ap_car_on && s_ap_car_sel == 9) {
        display_set_nav_focus(1);
    }
    draw_nav_buttons(0);
    if (s_ap_layout) {
        paint_vu(s_ap_vl, s_ap_vr, s_ap_vp);
    }

    display_flush();
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

void display_draw_dlna(const display_dlna_info_t *info)
{
    if (!info) {
        return;
    }
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    int n = info->count;
    int off = info->offset;
    if (off >= n) {
        off = 0;
    }
    if (off < 0) {
        off = 0;
    }
    int pages = (n + 4) / 5;
    int page = n ? (off / 5 + 1) : 1;
    display_fill_bg();
    display_draw_utf8_ex(10, 30, COL_TEXT, "DLNA", 2);
    display_draw_button(SRC_PWR_X, SRC_PWR_Y, SRC_PWR_W, SRC_PWR_H, info->pwr_on ? TR("ВКЛ", "ON") : TR("ВЫКЛ", "OFF"),
                        info->pwr_on, 1);
    const char *st = info->status ? info->status : "";
    display_draw_utf8(90, 28, COL_MUTED, st);
    if (info->searching && n == 0) {
        display_draw_utf8(UX(40), 150, COL_MUTED, TR("Поиск MiniDLNA...", "Searching MiniDLNA..."));
    } else if (n == 0) {
        display_draw_utf8(UX(40), 140, COL_MUTED, TR("Нет DLNA сервера", "No DLNA server"));
        display_draw_utf8(UX(40), 164, COL_MUTED, TR("Включите MiniDLNA на NAS", "Enable MiniDLNA on NAS"));
        display_draw_utf8(UX(40), 188, COL_MUTED, TR("Нажатие = искать снова", "Click=scan again"));
    } else {
        int y = 50;
        int shown = 0;
        for (int i = off; i < n && shown < 5; i++) {
            char name[56];
            const char *raw = info->name ? info->name(i) : "";
            int folder = info->folder ? info->folder(i) : 0;
            if (folder && strcmp(raw, "..") != 0) {
                snprintf(name, sizeof(name), "[%s]", raw);
            } else {
                strlcpy(name, raw, sizeof(name));
            }
            int cur = (i == info->current);
            if (cur) {
                display_fill_rect(0, y, s_w, 24, COL_ACCENT);
            }
            display_draw_utf8(15, y + 16, cur ? 0x0000 : COL_TEXT, name);
            y += 28;
            shown++;
        }
    }
    if (pages > 1) {
        if (page > 1) {
            display_draw_utf8_ex(UX(10), UY(250), COL_ACCENT, "<<", 2);
        }
        if (page < pages) {
            display_draw_utf8_ex(TFT_W - UX(42), UY(250), COL_ACCENT, ">>", 2);
        }
    }
    draw_nav_buttons(0);
    display_flush();
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

/* forecast column label: today / tomorrow, then short weekday names */
static const char *wx_day_label(int i, int bw)
{
    const char *wd[7] = {TR("вс", "Sun"), TR("пн", "Mon"), TR("вт", "Tue"), TR("ср", "Wed"),
                                TR("чт", "Thu"), TR("пт", "Fri"), TR("сб", "Sat")};
    const char *const today = TR("Сегодня", "Today");
    const char *const tomorrow = TR("Завтра", "Tomorrow");
    if (i == 0) return display_utf8_width(today) <= bw - 2 ? today : TR("сег", "tdy");
    if (i == 1) return display_utf8_width(tomorrow) <= bw - 2 ? tomorrow : TR("зав", "tmrw");
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (tm.tm_year < 120) {  /* clock not synced yet */
        static const char *num[7] = {"1", "2", "3", "4", "5", "6", "7"};
        return num[i % 7];
    }
    return wd[(tm.tm_wday + i) % 7];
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

static void format_wind_line(char *line, size_t n, float wind_kmh, int wind_deg, int fetched)
{
    int ms = (int)(wind_kmh / 3.6f + 0.5f);
    const char *dir = fetched ? wind_compass(wind_deg) : "";
    if (dir[0]) snprintf(line, n, TR("Ветер: %d м/с %s", "Wind: %d m/s %s"), ms, dir);
    else snprintf(line, n, TR("Ветер: %d м/с", "Wind: %d m/s"), ms);
}

/* Faux-bold weather info text: three passes at x, x+1, x+2 (the line becomes
 * WX_BOLD px wider, callers fit into max_px - WX_BOLD). */
#define WX_BOLD 1

static void wx_bold_pct(int x, int y, uint16_t col, const char *s, int pct)
{
    for (int i = 0; i <= WX_BOLD; i++) {
        display_draw_utf8_pct(x + i, y, col, s, pct);
    }
}

static int wx_bold_degree(int x, int y, uint16_t col)
{
    for (int i = 1; i <= WX_BOLD; i++) {
        draw_degree(x + i, y, col, 1);
    }
    return draw_degree(x, y, col, 1) + WX_BOLD;
}

/* compact weather page of the small panels (TFT_H < 280) */
static void fit_draw_bold(int x, int y, uint16_t col, const char *s, int max_px)
{
    char buf[192];
    utf8_fit(s, buf, sizeof(buf), max_px - WX_BOLD, 1);
    for (int i = 0; i <= WX_BOLD; i++) {
        display_draw_utf8(x + i, y, col, buf);
    }
}

static void wrap_draw(int x, int y, int lh, int max_px, uint16_t col, const char *s, int lines)
{
    char buf[192];
    while (s && *s && lines > 0) {
        while (*s == ' ') {
            s++;
        }
        size_t n = strlen(s);
        if (n >= sizeof(buf)) {
            n = sizeof(buf) - 1;
        }
        memcpy(buf, s, n);
        buf[n] = 0;
        size_t take = n;
        if (display_utf8_width(buf) > max_px) {
            size_t cut = 0;
            for (size_t i = 0; i < n; i++) {
                if (buf[i] != ' ') {
                    continue;
                }
                buf[i] = 0;
                int fits = display_utf8_width(buf) <= max_px;
                buf[i] = ' ';
                if (!fits) {
                    break;
                }
                cut = i;
            }
            if (cut == 0 || lines == 1) {
                utf8_fit(s, buf, sizeof(buf), max_px, 1);
                take = strlen(buf);
            } else {
                buf[cut] = 0;
                take = cut;
            }
        }
        display_draw_utf8(x, y, col, buf);
        s += take;
        y += lh;
        lines--;
    }
}

static void draw_weather_compact(const display_weather_info_t *info)
{
    if (info->buttons) {
        display_draw_button(SRC_PWR_X, SRC_PWR_Y, SRC_PWR_W, SRC_PWR_H,
                            info->pwr_on ? TR("ВКЛ", "ON") : TR("ВЫКЛ", "OFF"), info->pwr_on, 1);
    }
    weather_icon(40, 34, info->fetched ? info->code : 3, 2);
    char line[160];
    snprintf(line, sizeof(line), info->fetched ? "%d" : "--",
             (int)(info->temp + (info->temp >= 0 ? 0.5f : -0.5f)));
    uint16_t tcol = info->fetched ? COL_ACCENT : COL_MUTED;
    display_draw_utf8_ex(8, 100, tcol, line, 2);
    int tw = display_utf8_width_ex(line, 2);
    int dw = draw_degree(8 + tw, 100, tcol, 2);
    display_draw_utf8_ex(8 + tw + dw, 100, tcol, "C", 2);

    const int x = 96;
    int full = TFT_W - 4 - x;
    int top = info->buttons ? (SRC_PWR_X - 4 - x) : full;
    snprintf(line, sizeof(line), TR("Город: %s", "City: %s"), info->city && info->city[0] ? info->city : "-");
    fit_draw_bold(x, 18, COL_TEXT, line, top);
    snprintf(line, sizeof(line), "%s", info->desc && info->desc[0] ? info->desc :
             (info->fetching ? TR("загрузка...", "loading...") : TR("нет данных", "no data")));
    fit_draw_bold(x, 36, COL_ACCENT, line, info->buttons ? top : full);
    snprintf(line, sizeof(line), TR("Ощущается: %d", "Feels like: %d"), (int)(info->feels + (info->feels >= 0 ? 0.5f : -0.5f)));
    for (int i = 0; i <= WX_BOLD; i++) {
        display_draw_utf8(x + i, 54, COL_TEXT, line);
    }
    int fw = display_utf8_width(line) + WX_BOLD;
    int fd = wx_bold_degree(x + fw, 54, COL_TEXT);
    for (int i = 0; i <= WX_BOLD; i++) {
        display_draw_utf8(x + fw + fd + i, 54, COL_TEXT, "C");
    }
    snprintf(line, sizeof(line), TR("Влажность: %d%%", "Humidity: %d%%"), info->humidity);
    fit_draw_bold(x, 72, COL_TEXT, line, full);
    format_wind_line(line, sizeof(line), info->wind, info->wind_deg, info->fetched);
    fit_draw_bold(x, 90, COL_TEXT, line, full);

    int n = info->day_n;
    if (n < 1 && info->fetched) n = 1;
    if (n > 7) n = 7;
    if (n > 0) {
        int bw = (TFT_W - 8) / n;
        for (int i = 0; i < n; i++) {
            int bx = 4 + i * bw;
            const char *lab = wx_day_label(i, bw);
            int code = i < info->day_n ? info->day_code[i] : info->code;
            float hi = i < info->day_n ? info->day_tmax[i] : info->temp;
            float lo = i < info->day_n ? info->day_tmin[i] : info->temp;
            display_draw_utf8(bx + (bw - display_utf8_width(lab)) / 2, 122,
                              i == 0 ? 0x07E0 /* green */ : COL_ACCENT, lab);
            weather_icon(bx + bw / 2, 138, code, 1);
            snprintf(line, sizeof(line), "%d/%d", (int)roundf(hi), (int)roundf(lo));
            display_draw_utf8(bx + (bw - display_utf8_width(line)) / 2, 176, COL_ACCENT, line);
        }
    }

    if (info->advice && info->advice[0]) {
        if (info->buttons) {
            wrap_draw(8, 194, 16, TFT_W - 16, COL_TEXT, info->advice, 1);
        } else {
            wrap_draw(8, 198, 17, TFT_W - 16, COL_TEXT, info->advice, 3);
        }
    }
    if (info->buttons) {
        draw_nav_buttons(0);
    }
}

/* Shrink pct (down to 100%) so a long line still fits into max_px. */
static int wx_fit_pct(const char *s, int pct, int max_px)
{
    while (pct > 100 && display_utf8_width_pct(s, pct) > max_px) {
        pct -= 3;
    }
    return pct;
}

void display_draw_weather(const display_weather_info_t *info)
{
    if (!info) return;
    if (s_mu) xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    display_fill_bg();
    if (TFT_H < 280) {
        draw_weather_compact(info);
        display_flush();
        if (s_mu) xSemaphoreGiveRecursive(s_mu);
        return;
    }
    int clip_b = display_weather_clip_begin(info->fetched, info->code, info->temp, info->wind,
                                            info->night);
    display_weather_clip_paint();
    display_draw_script(6, 38, COL_HEADER, "NecRadio");

    weather_icon(UX(70), UY(86), info->fetched ? info->code : 3, 2);
    char temp[20];
    snprintf(temp, sizeof(temp), info->fetched ? "%d" : "--",
             (int)(info->temp + (info->temp >= 0 ? 0.5f : -0.5f)));
    uint16_t tcol = info->fetched ? COL_ACCENT : COL_MUTED;
    display_draw_logisoso42(UX(20), UY(166), tcol, temp);
    int deg_x = UX(24) + display_logisoso42_width(temp);
    int deg_w = draw_degree(deg_x, UY(146), tcol, 2);
    display_draw_utf8_ex(deg_x + deg_w, UY(146), tcol, "C", 2);

    int x = UX(160), y = UY(62);
    if (clip_b > 0 && y < clip_b + 4) {
        y = clip_b + 4;  /* city lines start just under the clip */
    }
    const int pct = 139;  /* info lines: previous 116% + 20% */
    int step = UY(24);
    int n_fit = info->day_n;
    if (n_fit < 1 && info->fetched) {
        n_fit = 1;
    }
    if (n_fit > 7) {
        n_fit = 7;
    }
    int fy_fit = UY(177);
    if (n_fit > 0) {
        fy_fit += UY(8) - 4 + 5;
    }
    if (y + 4 * step > fy_fit - 18) {
        int room = (fy_fit - 18) - y;
        if (room > 0) {
            step = room / 4;
        }
        if (step < 15) {
            step = 15;
        }
    }
    const int avail = TFT_W - 4 - x - WX_BOLD;  /* bold passes make the line wider */
    char line[160];
    snprintf(line, sizeof(line), TR("Город: %s", "City: %s"), info->city && info->city[0] ? info->city : "-");
    wx_bold_pct(x, y, COL_TEXT, line, wx_fit_pct(line, pct, avail)); y += step;
    snprintf(line, sizeof(line), TR("Погода: %s", "Weather: %s"), info->desc && info->desc[0] ? info->desc :
             (info->fetching ? TR("загрузка...", "loading...") : TR("нет данных", "no data")));
    wx_bold_pct(x, y, COL_ACCENT, line, wx_fit_pct(line, pct, avail)); y += step;
    snprintf(line, sizeof(line), TR("Ощущается: %d", "Feels like: %d"), (int)(info->feels + (info->feels >= 0 ? 0.5f : -0.5f)));
    wx_bold_pct(x, y, COL_TEXT, line, pct);
    int feels_w = display_utf8_width_pct(line, pct) + WX_BOLD;
    int feels_d = wx_bold_degree(x + feels_w, y, COL_TEXT);
    wx_bold_pct(x + feels_w + feels_d, y, COL_TEXT, "C", pct);
    y += step;
    snprintf(line, sizeof(line), TR("Влажность: %d%%", "Humidity: %d%%"), info->humidity);
    wx_bold_pct(x, y, COL_TEXT, line, wx_fit_pct(line, pct, avail)); y += step;
    format_wind_line(line, sizeof(line), info->wind, info->wind_deg, info->fetched);
    wx_bold_pct(x, y, COL_TEXT, line, wx_fit_pct(line, pct, avail));

    int n = info->day_n;
    if (n < 1 && info->fetched) n = 1;
    if (n > 7) n = 7;
    int fy = UY(177);
    if (n > 0) {
        fy += UY(8) - 4 + 5;  /* forecast block: earlier -4 px, now +5 px down */
        int bw = (TFT_W - UX(8)) / n;
        for (int i = 0; i < n; i++) {
            int bx = UX(4) + i * bw;
            const char *lab = wx_day_label(i, bw);
            int code = i < info->day_n ? info->day_code[i] : info->code;
            float hi = i < info->day_n ? info->day_tmax[i] : info->temp;
            float lo = i < info->day_n ? info->day_tmin[i] : info->temp;
            display_draw_utf8(bx + (bw - display_utf8_width(lab)) / 2, fy - 3,  /* day labels 3 px up */
                              i == 0 ? 0x07E0 /* green */ : COL_ACCENT, lab);
            weather_icon(bx + bw / 2, fy + UY(15), code, 1);
            snprintf(line, sizeof(line), "%d/%d", (int)roundf(hi), (int)roundf(lo));
            display_draw_utf8(bx + (bw - display_utf8_width(line)) / 2, fy + UY(37) + 14, COL_ACCENT, line);
        }
    }

    if (info->advice && info->advice[0]) {
        char advice[256];
        utf8_fit(info->advice, advice, sizeof(advice), TFT_W - UX(20), 1);
        display_draw_utf8(UX(10), UY(260), COL_TEXT, advice);
    }
    if (info->buttons) {
        draw_nav_buttons(0);
    }
    display_flush();
    if (s_mu) xSemaphoreGiveRecursive(s_mu);
}

void display_draw_sd(const display_sd_info_t *info)
{
    if (!info) {
        return;
    }
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    int n = info->count;
    int off = info->offset;
    if (off < 0) {
        off = 0;
    }
    if (n > 0 && off >= n) {
        off = 0;
    }
    int pages = (n + 4) / 5;
    if (pages < 1) {
        pages = 1;
    }
    int page = n ? (off / 5 + 1) : 1;
    display_fill_bg();
    const char *head = info->heading ? info->heading : "SD-USB";
    display_draw_utf8_ex(10, 30, COL_TEXT, head, 2);
    display_draw_button(SRC_PWR_X, SRC_PWR_Y, SRC_PWR_W, SRC_PWR_H, info->pwr_on ? TR("ВКЛ", "ON") : TR("ВЫКЛ", "OFF"),
                        info->pwr_on || ap_btn(0), 1);
    if (s_ap_layout) {
        int tw = display_utf8_width_ex(head, 2);
        int x0 = 10 + tw + 8;
        int x1 = SRC_PWR_X - 8;
        if (x1 > x0 + 24) {
            ticker_place(x0, 14, x1 - x0);
            const char *tk = "";
            if (info->name && info->current >= 0 && info->current < n) {
                tk = info->name(info->current);
            }
            track_set(tk ? tk : "");
            track_paint();
        }
    }
    if (pages > 1 && !s_ap_layout) {
        char pg[24];
        snprintf(pg, sizeof(pg), "%d/%d", page, pages);
        int pw = display_utf8_width_ex(pg, 2);
        display_draw_utf8_ex(SRC_PWR_X - pw - 8, 30, COL_TEXT, pg, 2);
    }
    if (n <= 0) {
        display_draw_utf8(UX(140), 150, COL_MUTED, info->empty1 ? info->empty1 : TR("Файлы на SD не найдены", "No SD files found"));
        display_draw_utf8(UX(120), 170, COL_MUTED, info->empty2 ? info->empty2 : TR("Положите MP3 в папку /music", "Put MP3 in /music folder"));
    } else {
        int y = 50;
        int shown = 0;
        for (int i = off; i < n && shown < 5; i++) {
            const char *nm = info->name ? info->name(i) : "";
            int cur = (i == info->current);
            if (cur) {
                int rw = s_ap_layout ? vu_bar_xl() - 4 : s_w;
                display_fill_rect(0, y, rw, 24, COL_ACCENT);
            }
            display_draw_utf8(15, y + 16, cur ? 0x0000 : COL_TEXT, nm);
            y += 28;
            shown++;
        }
    }
    if (pages > 1) {
        if (page > 1) {
            display_draw_utf8_ex(UX(10), UY(250), ap_btn(2) ? COL_TEXT : COL_ACCENT, "<<", 2);
        }
        if (page < pages) {
            int rx = s_ap_layout ? (vu_bar_xl() - 32) : (s_w - 32 - UX(10));
            display_draw_utf8_ex(rx, UY(250), ap_btn(3) ? COL_TEXT : COL_ACCENT, ">>", 2);
        }
    }
    display_draw_utf8(UX(10), UY(295), COL_MUTED,
                      pages > 1 ? TR("Папка - открыть   << >>", "Folder - open   << >>")
                                : TR("Папка - открыть, файл - играть", "Folder - open, file - play"));
    if (s_ap_layout && s_ap_car_on && s_ap_car_sel == 4) {
        display_set_nav_focus(1);
    }
    draw_nav_buttons(0);
    if (s_ap_layout) {
        paint_vu(s_ap_vl, s_ap_vr, s_ap_vp);
    }
    display_flush();
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

static void search_frame(int x, int y, int w, int h, int t, uint16_t c);

void display_draw_clock(const display_clock_info_t *info)
{
    if (!info) {
        return;
    }
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    display_fill_bg();
    display_draw_utf8_ex(UX(10), UY(30), COL_TEXT, TR("Будильник", "Alarm"), 2);
    display_draw_button(SRC_PWR_X, SRC_PWR_Y, SRC_PWR_W, SRC_PWR_H,
                        info->enabled ? TR("ВКЛ", "ON") : TR("ВЫКЛ", "OFF"), info->enabled, 1);

    char hm[8];
    display_draw_button(UX(12), UY(48), UX(90), UY(36), info->enabled ? TR("ВКЛ", "ON") : TR("ВЫКЛ", "OFF"),
                        info->field == 0, 1);
    display_draw_utf8(UX(112), UY(72), COL_MUTED, TR("СТАРТ", "START"));
    snprintf(hm, sizeof(hm), "%02d", info->hour);
    display_draw_button(UX(200), UY(48), UX(70), UY(40), hm, info->field == 1, 2);
    snprintf(hm, sizeof(hm), "%02d", info->minute);
    display_draw_button(UX(280), UY(48), UX(70), UY(40), hm, info->field == 2, 2);
    if (info->now && info->now[0]) {
        display_draw_utf8(UX(360), UY(72), COL_MUTED, info->now);
    }

    display_draw_button(UX(12), UY(92), UX(90), UY(36), info->off_enabled ? TR("СТОП", "STOP") : TR("нет", "no"),
                        info->field == 3, 1);
    display_draw_utf8(UX(112), UY(116), COL_MUTED, TR("СТОП", "STOP"));
    snprintf(hm, sizeof(hm), "%02d", info->off_hour);
    display_draw_button(UX(200), UY(92), UX(70), UY(40), hm, info->field == 4, 2);
    snprintf(hm, sizeof(hm), "%02d", info->off_minute);
    display_draw_button(UX(280), UY(92), UX(70), UY(40), hm, info->field == 5, 2);

    const char *dn[] = {TR("Пн", "Mo"), TR("Вт", "Tu"), TR("Ср", "We"), TR("Чт", "Th"),
                               TR("Пт", "Fr"), TR("Сб", "Sa"), TR("Вс", "Su")};
    for (int d = 0; d < 7; d++) {
        int x = UX(24) + d * UX(62);
        int on = info->days & (1 << d);
        int cur = (info->field == 6 && info->day_cursor == d);
        if (on) {
            display_fill_round_rect(x, UY(136), UX(56), UY(28), 4, COL_ACCENT);
        } else {
            glass_round_rect(x, UY(136), UX(56), UY(28), 4, COL_WATER, 34);
        }
        display_draw_round_rect(x, UY(136), UX(56), UY(28), 4, cur ? COL_TEXT : COL_BTN_BORDER);
        display_draw_utf8(x + UX(16), UY(156), on ? 0x0000 : COL_TEXT, dn[d]);
    }

    display_draw_button(UX(20), UY(176), UX(80), UY(36), "<", 0, 1);
    display_draw_button(UX(380), UY(176), UX(80), UY(36), ">", 0, 1);
    const char *sn = info->station_name ? info->station_name : "-";
    char shown[48];
    utf8_fit(sn, shown, sizeof(shown), UX(250), 1);
    display_draw_utf8(UX(110), UY(200), info->field == 7 ? COL_ACCENT : COL_TEXT, shown);

    display_draw_button(UX(20), UY(216), UX(80), UY(36), "-", 0, 1);
    display_draw_button(UX(380), UY(216), UX(80), UY(36), "+", 0, 1);
    char vol[24];
    snprintf(vol, sizeof(vol), TR("Громк. %d%%", "Vol %d%%"), info->volume);
    display_draw_utf8(UX(112), UY(240), info->field == 8 ? COL_ACCENT : COL_TEXT, vol);
    display_draw_button(UX(250), UY(216), UX(120), UY(36), TR("ТЕСТ", "TEST"), info->field == 9, 1);

    if (info->edit) {  /* same mark as on the Find tab: thick accent frame = turning edits it */
        static const int16_t r[9][4] = {
            {12, 48, 90, 36}, {200, 48, 70, 40}, {280, 48, 70, 40},
            {12, 92, 90, 36}, {200, 92, 70, 40}, {280, 92, 70, 40},
            {0, 136, 56, 28}, {104, 176, 272, 36}, {104, 216, 142, 36},
        };
        int f = info->field;
        if (f >= 0 && f <= 8) {
            int x = r[f][0];
            if (f == 6) {
                x = 24 + info->day_cursor * 62;
            }
            search_frame(UX(x - 4), UY(r[f][1] - 4), UX(r[f][2] + 8), UY(r[f][3] + 8), 3, COL_ACCENT);
        }
    }

    draw_nav_buttons(0);
    display_flush();
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

static void search_frame(int x, int y, int w, int h, int t, uint16_t c)
{
    display_fill_rect(x, y, w, t, c);
    display_fill_rect(x, y + h - t, w, t, c);
    display_fill_rect(x, y, t, h, c);
    display_fill_rect(x + w - t, y, t, h, c);
}

void display_draw_search(const display_search_info_t *info)
{
    if (!info) {
        return;
    }
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    display_fill_bg();
    display_draw_utf8_ex(UX(10), UY(30), COL_TEXT, TR("Поиск", "Search"), 2);
    display_draw_button(SRC_PWR_X, SRC_PWR_Y, SRC_PWR_W, SRC_PWR_H, TR("ВКЛ", "ON"), 0, 1);

    const int f = info->field;
    const int ed = info->edit;
    display_draw_button(UX(20), UY(48), UX(80), UY(36), "<", f == 0, 1);
    display_draw_button(UX(380), UY(48), UX(80), UY(36), ">", f == 0, 1);
    if (f == 0 && ed) {  // thick accent frame = turning changes the category
        search_frame(UX(16), UY(44), UX(88), UY(44), 3, COL_ACCENT);
        search_frame(UX(376), UY(44), UX(88), UY(44), 3, COL_ACCENT);
    }
    display_draw_button(UX(110), UY(48), UX(260), UY(36), info->busy ? "..." : TR("ИСКАТЬ", "SEARCH"), f == 1, 1);
    char head[96];
    snprintf(head, sizeof(head), "%s  %s",
             info->category_name ? info->category_name : "",
             info->status ? info->status : "");
    display_draw_utf8(UX(16), UY(102), COL_MUTED, head);

    int show = 4;
    int start = info->selected - 1;
    if (start < 0) {
        start = 0;
    }
    if (start > info->count - show) {
        start = info->count - show;
    }
    if (start < 0) {
        start = 0;
    }
    int y = UY(118);
    for (int i = 0; i < show && start + i < info->count; i++) {
        int idx = start + i;
        int cur = (idx == info->selected);
        int filled = cur && f == 2 && ed;  // filled cursor only while moving in the list
        if (filled) {
            display_fill_rect(UX(8), y - UY(16), UX(464), UY(28), COL_ACCENT);
        } else if (cur) {
            search_frame(UX(8), y - UY(16), UX(464), UY(28), 1, f == 2 ? COL_ACCENT : COL_MUTED);
        }
        char row[80];
        int marked = info->is_marked ? info->is_marked(idx) : 0;
        snprintf(row, sizeof(row), "%s%s", marked ? "[+] " : "[ ] ",
                 info->name ? info->name(idx) : "");
        char shown[72];
        utf8_fit(row, shown, sizeof(shown), UX(450), 1);
        display_draw_utf8(UX(16), y, filled ? 0x0000 : COL_TEXT, shown);
        y += UY(30);
    }
    if (f == 2) {  // whole list focused: thin frame, thick while editing
        search_frame(UX(4), UY(98), UX(472), UY(128), ed ? 3 : 1, ed ? COL_ACCENT : COL_TEXT);
    }
    char addlab[32];
    snprintf(addlab, sizeof(addlab), TR("ДОБАВИТЬ %d", "ADD %d"), info->marked);
    display_draw_button(UX(20), UY(236), UX(70), UY(28), "<<", f == 3, 1);
    display_draw_button(UX(390), UY(236), UX(70), UY(28), ">>", f == 5, 1);
    display_draw_button(UX(100), UY(236), UX(280), UY(28), addlab, f == 4, 1);
    draw_nav_buttons(0);
    display_flush();
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

static void menu_layout(int count, int *x0, int *y0, int *bw, int *bh, int *gx, int *gy, int *cols)
{
    int c = count > 12 ? 4 : 3; /* 13+ cells: five rows of three would be too low */
    if (count < 1) {
        count = 1;
    }
    int rows = (count + c - 1) / c;
    int mx = 12;
    int top = 44;
    int bot = s_touch_ui ? (s_h - NAV_BTN_Y + 10) : 14;
    if (bot < 10) {
        bot = 10;
    }
    int aw = s_w - 2 * mx;
    int ah = s_h - top - bot;
    if (aw < 60) {
        aw = s_w - 8;
        mx = 4;
    }
    if (ah < 40) {
        ah = 40;
    }
    int gapx = aw / 36;
    int gapy = ah / 28;
    if (gapx < 6) {
        gapx = 6;
    }
    if (gapy < 6) {
        gapy = 6;
    }
    int w = (aw - (c - 1) * gapx) / c;
    int h = (ah - (rows - 1) * gapy) / rows;
    if (w < 48) {
        w = 48;
    }
    if (h < 28) {
        h = 28;
    }
    *x0 = mx;
    *y0 = top;
    *bw = w;
    *bh = h;
    *gx = gapx;
    *gy = gapy;
    *cols = c;
}

void display_menu_cell(int index, int count, int *x, int *y, int *w, int *h)
{
    int x0, y0, bw, bh, gx, gy, cols;
    menu_layout(count, &x0, &y0, &bw, &bh, &gx, &gy, &cols);
    int col = index % cols;
    int row = index / cols;
    if (x) {
        *x = x0 + col * (bw + gx);
    }
    if (y) {
        *y = y0 + row * (bh + gy);
    }
    if (w) {
        *w = bw;
    }
    if (h) {
        *h = bh;
    }
}

/* "Glass" button: the tint is only mixed into what is already drawn (wallpaper), so the
 * picture shows through; a light rim and a soft highlight on the upper part make the edge
 * readable, like a pane of glass or a drop of water. alpha: 0..256 */
static void glass_round_rect(int x, int y, int w, int h, int r, uint16_t tint, int alpha)
{
    if (!s_fb || w <= 2 || h <= 2) {
        return;
    }
    if (r * 2 > w) {
        r = w / 2;
    }
    if (r * 2 > h) {
        r = h / 2;
    }
    for (int j = 0; j < h; j++) {
        int yy = y + j;
        if (yy < 0 || yy >= s_h) {
            continue;
        }
        /* corner inset of this row */
        int k = (j < r) ? (r - 1 - j) : (j >= h - r ? j - (h - r) : -1);
        int ins = 0;
        if (k >= 0) {
            int dx = 0;
            while (dx * dx + k * k <= r * r) {
                dx++;
            }
            ins = r - (dx > 0 ? dx - 1 : 0);
        }
        int x0 = x + ins;
        int x1 = x + w - ins;  /* exclusive */
        uint16_t *row = s_fb + (size_t)yy * (size_t)s_w;
        /* soft highlight on the upper third, fading down */
        int hl = (j < h / 3) ? (28 - (j * 28) / (h / 3 + 1)) : 0;
        bool edge_row = (j == 0 || j == h - 1);
        for (int xx = x0; xx < x1; xx++) {
            if (xx < 0 || xx >= s_w) {
                continue;
            }
            uint16_t px = blend565(row[xx], tint, alpha);
            if (hl > 0) {
                px = blend565(px, 0xFFFF, hl);
            }
            if (edge_row || xx == x0 || xx == x1 - 1) {
                px = blend565(px, 0xFFFF, 70);  /* thin bright rim */
            }
            row[xx] = px;
        }
    }
}

void display_draw_menu(const char *const *labels, int count, int selected)
{
    display_draw_menu_ex(labels, count, selected, 0);
}

void display_draw_menu_ex(const char *const *labels, int count, int selected, int lit)
{
    display_draw_menu_icons(labels, NULL, count, selected, lit);
}

/* icon (TAB_ICON_N square) at (x, y), alpha-blended over the frame buffer */
static void tab_icon_draw(int icon, int x, int y)
{
    if (!s_fb || icon < 0 || icon >= DISP_ICON_N) {
        return;
    }
    const int n = TAB_ICON_N;
    const uint16_t *cp = (n == 24) ? k_tab_icon_c_24[icon] : k_tab_icon_c_20[icon];
    const uint8_t *ap = (n == 24) ? k_tab_icon_a_24[icon] : k_tab_icon_a_20[icon];
    for (int j = 0; j < n; j++) {
        int py = y + j;
        if (py < 0 || py >= s_h) {
            continue;
        }
        for (int i = 0; i < n; i++) {
            int px = x + i;
            int k = j * n + i;
            int a = ap[k];
            if (px < 0 || px >= s_w || a == 0) {
                continue;
            }
            uint16_t *d = s_fb + (size_t)py * (size_t)s_w + (size_t)px;
            uint16_t c = cp[k];
            if (a == 255) {
                *d = c;
                continue;
            }
            int fr = (c >> 11) & 31, fg = (c >> 5) & 63, fb = c & 31;
            int br = (*d >> 11) & 31, bg = (*d >> 5) & 63, bb = *d & 31;
            br += (fr - br) * a / 255;
            bg += (fg - bg) * a / 255;
            bb += (fb - bb) * a / 255;
            *d = (uint16_t)((br << 11) | (bg << 5) | bb);
        }
    }
}

void display_draw_menu_icons(const char *const *labels, const signed char *icons, int count, int selected,
                             int lit)
{
    if (!labels) {
        return;
    }
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    display_fill_bg();
    int x0, y0, bw, bh, gx, gy, cols;
    menu_layout(count, &x0, &y0, &bw, &bh, &gx, &gy, &cols);
    /* icon + label under it need TAB_ICON_N + 2 + 16 px; a lower cell shows the icon alone */
    const int icon_lab = bh >= TAB_ICON_N + 2 + 16 + 2;
    const char *hdr = TR("Вкладки", "Tabs");
    char hdr_buf[64];
    if (icons && !icon_lab && selected >= 0 && selected < count && icons[selected] >= 0 && labels[selected]) {
        snprintf(hdr_buf, sizeof(hdr_buf), "%s: %s", hdr, labels[selected]);
        hdr = hdr_buf;
    }
    display_draw_utf8_ex(10, 30, COL_HEADER, hdr, 2);
    for (int i = 0; i < count; i++) {
        int c = i % cols;
        int r = i / cols;
        int x = x0 + c * (bw + gx);
        int y = y0 + r * (bh + gy);
        int on = (i == selected);
        int sc = (bh >= 40) ? 2 : 1;
        /* barely tinted glass; the selected tab a bit denser */
        glass_round_rect(x, y, bw, bh, 8, on ? COL_WATER_ON : COL_WATER, on ? 96 : 34);
        if (i < 31 && ((lit >> i) & 1)) {  /* switch on: a green wash over the glass */
            glass_round_rect(x + 2, y + 2, bw - 4, bh - 4, 6, 0x07E0, on ? 60 : 80);
        }
        const char *lab = labels[i] ? labels[i] : "";
        if (icons && icons[i] >= 0) {
            if (icon_lab) {
                int top = y + (bh - (TAB_ICON_N + 2 + 16)) / 2;
                tab_icon_draw(icons[i], x + (bw - TAB_ICON_N) / 2, top);
                int tw = display_utf8_width_ex(lab, 1);
                display_draw_utf8_ex(x + (bw - tw) / 2, top + TAB_ICON_N + 2 + 12, COL_HEADER, lab, 1);
            } else {
                tab_icon_draw(icons[i], x + (bw - TAB_ICON_N) / 2, y + (bh - TAB_ICON_N) / 2);
            }
            continue;
        }
        const char *nl = strchr(lab, '\n');
        if (nl) {  /* two lines, scale 1, centred */
            char l1[48];
            size_t n1 = (size_t)(nl - lab);
            if (n1 >= sizeof(l1)) {
                n1 = sizeof(l1) - 1;
            }
            memcpy(l1, lab, n1);
            l1[n1] = 0;
            const char *l2 = nl + 1;
            int cy = y + bh / 2;
            display_draw_utf8_ex(x + (bw - display_utf8_width_ex(l1, 1)) / 2, cy - 2, COL_HEADER, l1, 1);
            display_draw_utf8_ex(x + (bw - display_utf8_width_ex(l2, 1)) / 2, cy + 14, COL_HEADER, l2, 1);
            continue;
        }
        int tw = display_utf8_width_ex(lab, sc);
        while (sc > 1 && tw > bw - 8) {
            sc = 1;
            tw = display_utf8_width_ex(lab, sc);
        }
        int th = 16 * sc;
        display_draw_utf8_ex(x + (bw - tw) / 2, y + bh / 2 + th / 4, COL_HEADER, lab, sc);
    }
    draw_nav_buttons(-1);
    display_flush();
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

/* text of the clock page; over a cover with a black shadow, a cover can have any colour */
static void saver_text(const uint16_t *bg, int x, int y, const char *s, int sc)
{
    if (bg) {
        display_draw_utf8_ex(x + sc, y + sc, 0x0000, s, sc);
    }
    display_draw_utf8_ex(x, y, COL_ACCENT, s, sc);
}

void display_draw_saver_clock(const uint16_t *bg, const char *time, const char *weekday, const char *date)
{
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    if (bg && s_fb) {
        memcpy(s_fb, bg, (size_t)s_w * (size_t)s_h * sizeof(uint16_t));
    } else {
        display_fill_bg();
    }
    int small = (TFT_W <= 320 || TFT_H <= 240);
    int sc = small ? 1 : 2;
    int foot = small ? (TFT_H - 8) : (TFT_H - 10);
    if (weekday && weekday[0]) {
        saver_text(bg, 8, foot, weekday, sc);
    }
    if (time && time[0]) {
        /* full size where it fits; tiny panels (ST7735 160x128) scale it down so
         * HH:MM:SS is not cut at the right edge */
        int pct = 100;
        int tw = display_logisoso_width(time);
        int room = s_w - 8;
        if (tw > room && tw > 0) {
            pct = room * 100 / tw;
            tw = display_logisoso_width_pct(time, pct);
            while (pct > 10 && tw > room) {
                pct -= 2;
                tw = display_logisoso_width_pct(time, pct);
            }
        }
        int x = (s_w - tw) / 2;
        if (x < 2) {
            x = 2;
        }
        for (int sh = bg ? 2 : 0; sh >= 0; sh -= 2) { /* shadow first, then the digits */
            uint16_t col = sh ? 0x0000 : COL_ACCENT;
            if (pct == 100) {
                display_draw_logisoso(x + sh, UY(200) + sh, col, time);
            } else {
                display_draw_logisoso_pct(x + sh, UY(200) + sh, col, time, pct);
            }
        }
    }
    if (date && date[0]) {
        int dw = display_utf8_width_ex(date, sc);
        saver_text(bg, s_w - dw - 8, foot, date, sc);
    }
    display_flush();
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

static int s_setup_tile[4][4];

void display_lock(void)
{
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    ticker_place(0, 0, 0);
}

void display_unlock(void)
{
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

int display_setup_tile_hit(int x, int y)
{
    for (int i = 0; i < 4; i++) {
        int x0 = s_setup_tile[i][0], y0 = s_setup_tile[i][1];
        int x1 = s_setup_tile[i][2], y1 = s_setup_tile[i][3];
        if (x1 > x0 && y1 > y0 && x >= x0 && x < x1 && y >= y0 && y < y1) {
            return i;
        }
    }
    return -1;
}

void display_draw_setup_ap(const display_setup_ap_info_t *info)
{
    if (!info) {
        return;
    }
    if (s_mu) {
        xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
    }
    display_fill_bg();
    ticker_place(0, 0, 0);
    display_draw_utf8(10, 26, COL_TEXT, TR("NecRadio  офлайн", "NecRadio  offline"));

    int mid = s_h / 2;
    int top = 36;
    int th = UY(48);
    if (th < 40) {
        th = 40;
    }
    int gap = 4;
    int shown = 0;  /* tiles of modules not in the kit are left out (info->hide) */
    for (int i = 0; i < 4; i++) {
        if (i == 3 || !(info->hide & (1 << i))) {
            shown++;
        }
    }
    int tw = (s_w - 12 - (shown - 1) * gap) / shown;
    if (tw < 40) {
        tw = 40;
    }
    const char *lab[] = { "FM", "BT", "SD-USB", TR("Настройки", "Settings") };
    int pick = info->pick;
    if (!s_ap_car_on) {
        pick = -1;
    } else {
        if (pick < 0) {
            pick = 0;
        }
        if (pick > 3) {
            pick = 3;
        }
    }
    int sc = 1;
    int slot = 0;
    for (int i = 0; i < 4; i++) {
        if (i < 3 && (info->hide & (1 << i))) {
            memset(s_setup_tile[i], 0, sizeof(s_setup_tile[i]));  /* no hit area */
            continue;
        }
        int x = 6 + slot * (tw + gap);
        slot++;
        int on = (i == pick);
        s_setup_tile[i][0] = x;
        s_setup_tile[i][1] = top;
        s_setup_tile[i][2] = x + tw;
        s_setup_tile[i][3] = top + th;
        display_fill_round_rect(x, top, tw, th, 8, on ? COL_ACCENT : COL_BG_DARK);
        const char *t = lab[i];
        int lw = display_utf8_width_ex(t, sc);
        int tx = x + (tw - lw) / 2;
        int ty = top + th / 2 + 6;
        display_draw_utf8_ex(tx, ty, on ? 0x0000 : COL_HEADER, t, sc);
    }

    int vy = top + th + 6;
    draw_ap_vol_row(vy, s_w - 8);
    int div = vy + NAV_BTN_H + 8;
    if (div > mid - 4) {
        div = mid - 4;
    }
    display_fill_rect(8, div, s_w - 16, 2, COL_BTN_BORDER);
    display_draw_utf8(10, div + 18, COL_HEADER, TR("Настройка WiFi", "WiFi setup"));
    if (info->ap_status && info->ap_status[0]) {
        display_draw_utf8(130, div + 18, COL_MUTED, info->ap_status);
    }
    display_draw_utf8(10, div + 42, COL_TEXT, TR("1. WiFi телефона: NecRadio-Setup", "1. Phone WiFi: NecRadio-Setup"));
    display_draw_utf8(10, div + 64, COL_TEXT, TR("2. 2.4 ГГц, без пароля", "2. 2.4 GHz, no password"));
    display_draw_utf8(10, div + 86, COL_TEXT, TR("3. Откройте http://192.168.4.1", "3. Open http://192.168.4.1"));
    display_draw_utf8(10, div + 108, COL_TEXT, TR("4. Введите сеть и пароль WiFi", "4. Enter home WiFi name and password"));
    display_draw_utf8(10, div + 132, COL_MUTED, TR("Ручка=громк держ=вкладки клик=выбор", "Knob=vol  hold=tabs  click=open"));
    if (s_ap_layout) {
        paint_vu(s_ap_vl, s_ap_vr, s_ap_vp);
    }
    display_flush();
    if (s_mu) {
        xSemaphoreGiveRecursive(s_mu);
    }
}

int display_width(void)
{
    return s_w;
}

int display_height(void)
{
    return s_h;
}
