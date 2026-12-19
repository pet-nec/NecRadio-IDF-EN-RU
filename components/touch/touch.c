#include "touch.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_cores.h"
#include "board.h"
#include "display.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "settings.h"
#include "ui.h"
#include "nr_lang.h"

static const char *TAG = "touch";

/* ---- 4-point calibration (XPT2046 and AXS15231B) ----
 * screen_x = ax * raw[src_x] + bx, screen_y = ay * raw[src_y] + by. XPT2046: raw[0] = X ADC (0xD1),
 * raw[1] = Y ADC (0x91); AXS15231B: raw[0] / raw[1] = the panel's own X / Y. Picking the source axis per screen axis also covers swapped /
 * mirrored modules. The quarter-turn found here is saved and applied on top. */
typedef struct {
    uint32_t magic;
    int32_t src_x;
    int32_t src_y;
    float ax, bx, ay, by;
} touch_cal_t;
#if defined(TOUCH_XPT2046)
#define TOUCH_CAL_MAGIC 0x54434131u /* "TCA1" */
#else
#define TOUCH_CAL_MAGIC 0x54434132u /* "TCA2": capacitive raw units */
#endif
static touch_cal_t s_cal;
static volatile bool s_cal_ok;
static volatile bool s_cal_req;

static void cal_load(void)
{
    nvs_handle_t h;
    if (nvs_open("touch", NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    touch_cal_t c;
    size_t n = sizeof(c);
    if (nvs_get_blob(h, "cal", &c, &n) == ESP_OK && n == sizeof(c) && c.magic == TOUCH_CAL_MAGIC &&
        c.src_x != c.src_y && c.ax != 0.0f && c.ay != 0.0f) {
        s_cal = c;
        s_cal_ok = true;
        ESP_LOGI(TAG, "calibration: x=%.4f*r%d%+.1f y=%.4f*r%d%+.1f", (double)c.ax, (int)c.src_x, (double)c.bx,
                 (double)c.ay, (int)c.src_y, (double)c.by);
    }
    nvs_close(h);
}

static void cal_save(const touch_cal_t *c)
{
    nvs_handle_t h;
    if (nvs_open("touch", NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    if (c) {
        nvs_set_blob(h, "cal", c, sizeof(*c));
    } else {
        nvs_erase_key(h, "cal");
    }
    nvs_commit(h);
    nvs_close(h);
}

static int clamp_i(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Extra rotation on the touch, in clockwise quarters. Uncalibrated taps also
 * follow a 180 picture rotation, so turning the display keeps the buttons
 * under the finger. Calibration already absorbed the picture. */
static int s_touch_q = KIT_TOUCH180 ? 2 : 0;
static int s_touch_mx;

void touch_set_rot_q(int quarters)
{
    s_touch_q = quarters & 3;
}

int touch_get_rot_q(void)
{
    return s_touch_q;
}

/* Rotate a UI point clockwise by q*90 and keep it inside the screen. */
static void rot_point(int *x, int *y, int q)
{
    int x0 = *x;
    int y0 = *y;
    int wm = TFT_W - 1;
    int hm = TFT_H - 1;
    if (wm < 1 || hm < 1) {
        return;
    }
    switch (q & 3) {
    case 1:
        *x = (hm - y0) * wm / hm;
        *y = x0 * hm / wm;
        break;
    case 2:
        *x = wm - x0;
        *y = hm - y0;
        break;
    case 3:
        *x = y0 * wm / hm;
        *y = (wm - x0) * hm / wm;
        break;
    default:
        break;
    }
    if (*x < 0) {
        *x = 0;
    }
    if (*y < 0) {
        *y = 0;
    }
    if (*x > wm) {
        *x = wm;
    }
    if (*y > hm) {
        *y = hm;
    }
}

void touch_set_mirror_x(int on)
{
    s_touch_mx = on ? 1 : 0;
}

int touch_get_mirror_x(void)
{
    return s_touch_mx;
}

static void flip_touch(int *x, int *y, int calibrated)
{
    int q = s_touch_q & 3;
    if (!calibrated && display_rot180()) {
        q = (q + 2) & 3;
    }
    rot_point(x, y, q);
    if (s_touch_mx) {
        *x = (TFT_W - 1) - *x;
    }
}


#if !defined(TOUCH_XPT2046)
static i2c_master_dev_handle_t s_dev;
static const uint8_t k_cmd[11] = {0xB5, 0xAB, 0xA5, 0x5A, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00};
static int s_raw_x, s_raw_y;
#endif

#if defined(TOUCH_XPT2046)
static spi_device_handle_t s_xpt;

static int map_u(int v, int out_max)
{
    if (v < 300) {
        v = 300;
    }
    if (v > 3700) {
        v = 3700;
    }
    return (v - 300) * out_max / (3700 - 300);
}

static uint16_t xpt_raw(uint8_t cmdbyte)
{
    uint8_t tx[3] = {cmdbyte, 0, 0};
    uint8_t rx[3] = {0};
    spi_transaction_t t = {
        .length = 24,
        .tx_buffer = tx,
        .rx_buffer = rx,
    };
    if (spi_device_polling_transmit(s_xpt, &t) != ESP_OK) {
        return 0;
    }
    return (uint16_t)((((uint16_t)rx[1] << 8) | rx[2]) >> 3);
}

/* one raw sample, bus must be held: false = not pressed */
static bool xpt_sample(int *rx, int *ry)
{
    if (xpt_raw(0xB1) < 200) {
        return false;
    }
    *rx = xpt_raw(0xD1);
    *ry = xpt_raw(0x91);
    /* End with PD1:PD0 = 00 (power-down between conversions): only in that mode does
     * the XPT2046 drive PENIRQ (T_IRQ). The old last command 0x91 (PD = 01, ADC on)
     * switched PENIRQ off for good, so after the very first touch T_IRQ stayed high
     * and read_touch() never looked at the panel again. */
    xpt_raw(0x90);
    return true;
}

static bool read_touch(int *x, int *y)
{
    static TickType_t last_poll;
    static bool last_ok;
    static int last_x, last_y;

    if (!s_xpt) {
        return false;
    }
    TickType_t now = xTaskGetTickCount();
    if ((now - last_poll) < pdMS_TO_TICKS(8)) {
        if (last_ok) {
            *x = last_x;
            *y = last_y;
            return true;
        }
        return false;
    }
    last_poll = now;
    if (display_is_flushing() || !display_bus_try()) {
        if (last_ok) {
            *x = last_x;
            *y = last_y;
            return true;
        }
        return false;
    }
    /* T_IRQ low = pen down. A T_IRQ wire that is not soldered / on another pin stays high
     * (pull-up) and the panel would never be read: every 10th poll check the pressure
     * anyway, and if the panel is pressed while T_IRQ says "up", stop trusting T_IRQ. */
    static bool irq_broken;
    static int irq_skip;
    if (T_IRQ >= 0 && !irq_broken && gpio_get_level(T_IRQ) != 0) {
        if (++irq_skip < 10) {
            display_bus_give();
            last_ok = false;
            return false;
        }
        irq_skip = 0;
        int a, b;
        bool pressed = xpt_sample(&a, &b) && gpio_get_level(T_IRQ) != 0;
        if (!pressed) {
            display_bus_give();
            last_ok = false;
            return false;
        }
        irq_broken = true;
        ESP_LOGW(TAG, "T_IRQ (GPIO%d) does not follow the panel: check that wire; polling by pressure now",
                 T_IRQ);
    }
    int raw[2];
    if (!xpt_sample(&raw[0], &raw[1])) {
        display_bus_give();
        last_ok = false;
        return false;
    }
    display_bus_give();
    if (s_cal_ok) {
        *x = clamp_i((int)(s_cal.ax * (float)raw[s_cal.src_x] + s_cal.bx), 0, TFT_W - 1);
        *y = clamp_i((int)(s_cal.ay * (float)raw[s_cal.src_y] + s_cal.by), 0, TFT_H - 1);
        flip_touch(x, y, 1);
        last_ok = true;
        last_x = *x;
        last_y = *y;
        return true;
    }
    int nx = map_u(raw[0], LCD_NATIVE_W - 1);
    int ny = map_u(raw[1], LCD_NATIVE_H - 1);
    if (GFX_ROTATION == 1) {
        *x = ny;
        *y = (LCD_NATIVE_W - 1) - nx;
    } else if (GFX_ROTATION == 3) {
        *x = (LCD_NATIVE_H - 1) - ny;
        *y = nx;
    } else {
        *x = nx;
        *y = ny;
    }
    {
        /* ST7735: the UI canvas is twice the panel (display_spi.c) */
        int pw = (GFX_ROTATION & 1) ? LCD_NATIVE_H : LCD_NATIVE_W;
        int ph = (GFX_ROTATION & 1) ? LCD_NATIVE_W : LCD_NATIVE_H;
        if (pw > 0 && ph > 0 && (TFT_W != pw || TFT_H != ph)) {
            *x = *x * TFT_W / pw;
            *y = *y * TFT_H / ph;
        }
    }
    if (*x < 0) {
        *x = 0;
    }
    if (*y < 0) {
        *y = 0;
    }
    if (*x > TFT_W - 1) {
        *x = TFT_W - 1;
    }
    if (*y > TFT_H - 1) {
        *y = TFT_H - 1;
    }
    flip_touch(x, y, 0);
    last_ok = true;
    last_x = *x;
    last_y = *y;
    return true;
}
#else
/* one raw sample, bus must be held: false = not pressed / read error */
static bool axs_sample(int *rx, int *ry)
{
    uint8_t data[8] = {0};
    if (i2c_master_transmit(s_dev, k_cmd, sizeof(k_cmd), 10) != ESP_OK) {
        return false;
    }
    esp_rom_delay_us(80);
    if (i2c_master_receive(s_dev, data, sizeof(data), 10) != ESP_OK) {
        return false;
    }
    if (data[0] != 0 || data[1] == 0) {
        return false;
    }
    *rx = ((data[2] & 0x0F) << 8) | data[3];
    *ry = ((data[4] & 0x0F) << 8) | data[5];
    return true;
}

static bool read_touch(int *x, int *y)
{
    static TickType_t last_poll;
    static bool last_ok;
    static int last_x, last_y;
    static int misses;

    if (!s_dev) {
        return false;
    }

    TickType_t now = xTaskGetTickCount();
    if ((now - last_poll) < pdMS_TO_TICKS(8)) {
        if (last_ok) {
            *x = last_x;
            *y = last_y;
            return true;
        }
        return false;
    }
    last_poll = now;

    /* AXS I2C + QSPI on the same chip: skip if UI holds the bus / is flushing. */
    if (display_is_flushing() || !display_bus_try()) {
        if (last_ok) {
            *x = last_x;
            *y = last_y;
            return true;
        }
        return false;
    }

    int raw_x = 0, raw_y = 0;
    bool pressed = axs_sample(&raw_x, &raw_y);
    display_bus_give();
    if (!pressed) {
        misses++;
        if (misses < 2 && last_ok) {
            *x = last_x;
            *y = last_y;
            return true;
        }
        last_ok = false;
        return false;
    }
    misses = 0;
    s_raw_x = raw_x;
    s_raw_y = raw_y;
    if (s_cal_ok) {
        int raw[2] = {raw_x, raw_y};
        last_ok = true;
        last_x = clamp_i((int)(s_cal.ax * (float)raw[s_cal.src_x] + s_cal.bx), 0, TFT_W - 1);
        last_y = clamp_i((int)(s_cal.ay * (float)raw[s_cal.src_y] + s_cal.by), 0, TFT_H - 1);
        flip_touch(&last_x, &last_y, 1);
        *x = last_x;
        *y = last_y;
        return true;
    }
    /* Same as Universal AXS + GFX_ROTATION 3, matching pack_native_stripe. */
#if GFX_ROTATION == 3
    int ux = (LCD_NATIVE_H - 1) - raw_y;
    int uy = raw_x;
#else
    int ux = raw_y;
    int uy = LCD_NATIVE_W - raw_x;
#endif
    if (ux < 0) {
        ux = 0;
    }
    if (uy < 0) {
        uy = 0;
    }
    if (ux > TFT_W - 1) {
        ux = TFT_W - 1;
    }
    if (uy > TFT_H - 1) {
        uy = TFT_H - 1;
    }
    flip_touch(&ux, &uy, 0);
    last_ok = true;
    last_x = ux;
    last_y = uy;
    *x = ux;
    *y = uy;
    return true;
}
#endif

/* raw sample for calibration, bus must be held */
static bool raw_sample(int *a, int *b)
{
#if defined(TOUCH_XPT2046)
    return s_xpt && xpt_sample(a, b);
#else
    return s_dev && axs_sample(a, b);
#endif
}

#define CAL_BG 0x0000
#define CAL_FG 0xFFFF
#define CAL_ACC 0xFC60 /* orange */

static void cal_screen(int tx, int ty, int step, const char *msg, uint16_t mcol)
{
    display_fill(CAL_BG);
    const char *t1 = TR("Калибровка тачскрина", "Touch calibration");
    display_draw_utf8((TFT_W - display_utf8_width(t1)) / 2, TFT_H / 2 - 24, CAL_ACC, t1);
    if (msg && msg[0]) {
        display_draw_utf8((TFT_W - display_utf8_width(msg)) / 2, TFT_H / 2 + 4, mcol, msg);
    }
    if (step > 0) {
        char st[48];
        snprintf(st, sizeof(st), TR("Точка %d из 4", "Point %d of 4"), step);
        display_draw_utf8((TFT_W - display_utf8_width(st)) / 2, TFT_H / 2 + 30, CAL_FG, st);
    }
    if (tx >= 0) {
        display_fill_rect(tx - 14, ty - 1, 29, 3, CAL_ACC);
        display_fill_rect(tx - 1, ty - 14, 3, 29, CAL_ACC);
        display_draw_round_rect(tx - 6, ty - 6, 13, 13, 6, CAL_FG);
    }
    display_flush();
}

/* averaged raw point of one firm press; false on timeout (60 s) */
static bool cal_press(int *rx, int *ry)
{
    int64_t t0 = esp_timer_get_time();
    /* wait for release first (the previous point / the button that started us) */
    for (int free_ms = 0; free_ms < 300;) {
        int a, b;
        bool p = false;
        if (!display_is_flushing() && display_bus_try()) {
            p = raw_sample(&a, &b);
            display_bus_give();
        }
        free_ms = p ? 0 : free_ms + 10;
        vTaskDelay(pdMS_TO_TICKS(10));
        if (esp_timer_get_time() - t0 > 60000000) {
            return false;
        }
    }
    long sx = 0, sy = 0;
    int n = 0, gap = 0;
    while (esp_timer_get_time() - t0 < 60000000) {
        int a, b;
        bool p = false;
        if (!display_is_flushing() && display_bus_try()) {
            p = raw_sample(&a, &b);
            display_bus_give();
        }
        if (p) {
            gap = 0;
            if (n < 64) { /* skip the first few, the contact is still settling */
                if (n >= 4) {
                    sx += a;
                    sy += b;
                }
                n++;
            }
        } else if (n > 0 && ++gap > 5) {
            break; /* released */
        }
        vTaskDelay(pdMS_TO_TICKS(8));
    }
    if (n < 12) {
        return false; /* too short / bounce */
    }
    *rx = (int)(sx / (n - 4));
    *ry = (int)(sy / (n - 4));
    return true;
}

/* least squares s = a*r + b over 4 points; returns |correlation| */
static float cal_fit(const int *r, const int *sc, float *a, float *b)
{
    float mr = 0, ms = 0;
    for (int i = 0; i < 4; i++) {
        mr += (float)r[i];
        ms += (float)sc[i];
    }
    mr /= 4;
    ms /= 4;
    float cov = 0, vr = 0, vs = 0;
    for (int i = 0; i < 4; i++) {
        float dr = (float)r[i] - mr, ds = (float)sc[i] - ms;
        cov += dr * ds;
        vr += dr * dr;
        vs += ds * ds;
    }
    if (vr < 1.0f || vs < 1.0f) {
        *a = 0;
        *b = 0;
        return 0;
    }
    *a = cov / vr;
    *b = ms - *a * mr;
    float c = cov / sqrtf(vr * vs);
    return c < 0 ? -c : c;
}

/* Fit raw samples to one target pair. True when the four taps agree. */
static bool cal_solve(const int *rx, const int *ry, const int *fx, const int *fy,
                      touch_cal_t *c, float *qx, float *qy, int *worst)
{
    int r0[4], r1[4];
    for (int i = 0; i < 4; i++) {
        r0[i] = rx[i];
        r1[i] = ry[i];
    }
    float ax0, bx0, ax1, bx1, ay0, by0, ay1, by1;
    float cx0 = cal_fit(r0, fx, &ax0, &bx0), cx1 = cal_fit(r1, fx, &ax1, &bx1);
    float cy0 = cal_fit(r0, fy, &ay0, &by0), cy1 = cal_fit(r1, fy, &ay1, &by1);
    bool x_from0 = (cx0 + cy1) >= (cx1 + cy0);
    c->src_x = x_from0 ? 0 : 1;
    c->src_y = x_from0 ? 1 : 0;
    c->ax = x_from0 ? ax0 : ax1;
    c->bx = x_from0 ? bx0 : bx1;
    c->ay = x_from0 ? ay1 : ay0;
    c->by = x_from0 ? by1 : by0;
    *qx = x_from0 ? cx0 : cx1;
    *qy = x_from0 ? cy1 : cy0;
    int w = 0;
    for (int i = 0; i < 4; i++) {
        int r[2] = {rx[i], ry[i]};
        int ex = abs((int)(c->ax * (float)r[c->src_x] + c->bx) - fx[i]);
        int ey = abs((int)(c->ay * (float)r[c->src_y] + c->by) - fy[i]);
        if (ex > w) {
            w = ex;
        }
        if (ey > w) {
            w = ey;
        }
    }
    *worst = w;
    return *qx > 0.92f && *qy > 0.92f && w <= 36 && c->ax != 0.0f && c->ay != 0.0f;
}

/* Lower is better: axes already point the right way, then a smaller miss. */
static int cal_rank(const touch_cal_t *c, int worst)
{
    int penalty = 0;
    if (!(c->ax > 0.0f && c->ay > 0.0f)) {
        penalty += 100000;
    }
    if (c->src_x != 0) {
        penalty += 10000;
    }
    return penalty + worst;
}

static void touch_calibrate_run(void)
{
    ESP_LOGI(TAG, "calibration start");
    ui_pause(true);
    vTaskDelay(pdMS_TO_TICKS(150)); /* let a running UI frame finish */
    const int m = 30;
    const int tx[4] = {m, TFT_W - 1 - m, TFT_W - 1 - m, m};
    const int ty[4] = {m, m, TFT_H - 1 - m, TFT_H - 1 - m};
    int rx[4], ry[4];
    bool ok = true;
    for (int i = 0; i < 4 && ok; i++) {
        cal_screen(tx[i], ty[i], i + 1, TR("Нажмите точно в центр крестика", "Tap the exact centre of the cross"), CAL_FG);
        ok = cal_press(&rx[i], &ry[i]);
        ESP_LOGI(TAG, "cal point %d screen %d,%d raw %d,%d", i + 1, tx[i], ty[i], rx[i], ry[i]);
    }
    touch_cal_t c = {.magic = TOUCH_CAL_MAGIC};
    const char *res = TR("Нет нажатия - калибровка отменена", "No touch - calibration cancelled");
    uint16_t rc = 0xF800;
    char resbuf[64];
    if (ok) {
        /* Try every quarter-turn and the horizontal mirror. Keep the one where
         * the raw axes already point at the crosses, and turn that rotation on. */
        int q0 = s_touch_q & 3;
        int m0 = s_touch_mx ? 1 : 0;
        int best_rank = 0;
        int best_q = q0;
        int best_mx = m0;
        bool found = false;
        for (int step = 0; step < 8; step++) {
            int q = (q0 + (step & 3)) & 3;
            int mx = m0 ^ (step >> 2);
            int fx[4], fy[4];
            touch_cal_t tryc = {.magic = TOUCH_CAL_MAGIC};
            float qx = 0, qy = 0;
            int worst = 0;
            for (int i = 0; i < 4; i++) {
                fx[i] = tx[i];
                fy[i] = ty[i];
                if (mx) {
                    fx[i] = (TFT_W - 1) - fx[i];
                }
                rot_point(&fx[i], &fy[i], (4 - q) & 3);
            }
            if (!cal_solve(rx, ry, fx, fy, &tryc, &qx, &qy, &worst)) {
                ESP_LOGI(TAG, "cal q=%d mx=%d reject qx=%.3f qy=%.3f worst=%d", q * 90, mx,
                         (double)qx, (double)qy, worst);
                continue;
            }
            int rank = cal_rank(&tryc, worst);
            ESP_LOGI(TAG, "cal q=%d mx=%d qx=%.3f qy=%.3f worst=%d rank=%d", q * 90, mx,
                     (double)qx, (double)qy, worst, rank);
            if (!found || rank < best_rank) {
                found = true;
                best_rank = rank;
                best_q = q;
                best_mx = mx;
                c = tryc;
            }
        }
        if (found) {
            s_touch_q = best_q;
            s_touch_mx = best_mx;
            settings_t *st = settings_get();
            st->touch_rot = (uint8_t)best_q;
            st->touch_mx = best_mx != 0;
            settings_save();
            s_cal = c;
            s_cal_ok = true;
            cal_save(&c);
            if (best_q == 0 && !best_mx) {
                res = TR("Готово, калибровка сохранена", "Done, calibration saved");
            } else if (best_mx) {
                snprintf(resbuf, sizeof(resbuf), TR("Готово, поворот %d и зеркало", "Done, rotated %d and mirrored"), best_q * 90);
                res = resbuf;
            } else {
                snprintf(resbuf, sizeof(resbuf), TR("Готово, поворот %d", "Done, rotated %d"), best_q * 90);
                res = resbuf;
            }
            rc = 0x07E0;
            ESP_LOGI(TAG, "calibration uses touch %d deg mirror %d", best_q * 90, best_mx);
        } else {
            res = TR("Точки неточные - попробуйте ещё раз", "Points not accurate - try again");
        }
    }
    cal_screen(-1, -1, 0, res, rc);
    vTaskDelay(pdMS_TO_TICKS(1800));
    ui_pause(false);
    ESP_LOGI(TAG, "calibration end: %s", s_cal_ok ? "calibrated" : "default mapping");
}

void touch_calibrate_request(void)
{
    s_cal_req = true;
}

void touch_calibrate_reset(void)
{
    s_cal_ok = false;
    cal_save(NULL);
    ESP_LOGI(TAG, "calibration reset to default mapping");
}

bool touch_calibration_supported(void)
{
#if defined(TOUCH_XPT2046)
    return s_xpt != NULL;
#else
    return s_dev != NULL;
#endif
}

bool touch_is_calibrated(void)
{
    return s_cal_ok;
}

/* Same as Arduino loop(): handleTouch() then uiRedrawPending. Never QSPI here. */
static void touch_task(void *arg)
{
    (void)arg;
    bool down = false;
    int sx = 0, sy = 0, lx = 0, ly = 0;
    int anchored = 0;
    int64_t down_at = 0;
    int64_t last_act = 0;
#if defined(TOUCH_XPT2046)
    int64_t boot_t0 = esp_timer_get_time();
    bool boot_window = s_xpt != NULL;
#endif

    while (1) {
        int x = 0, y = 0;
        if (s_cal_req) {
            s_cal_req = false;
            down = false;
            ui_touch_hold(0);
            touch_calibrate_run();
            continue;
        }
#if defined(TOUCH_XPT2046)
        /* no web needed: finger held 3 s right after power-on starts the calibration
         * (when taps are so far off that the menus cannot be used) */
        if (boot_window) {
            int64_t now = esp_timer_get_time();
            if (now - boot_t0 > 8000000) {
                boot_window = false;
            } else if (down && now - down_at > 3000000) {
                boot_window = false;
                down = false;
                ui_touch_hold(0);
                touch_calibrate_run();
                continue;
            }
        }
#endif
        if (!ui_touch_enabled()) {
            if (down) {
                down = false;
                ui_touch_hold(0);
            }
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        bool hit = read_touch(&x, &y);
        if (hit) {
            if (!down) {
                down = true;
                ui_touch_hold(1);
                sx = x;
                sy = y;
                lx = x;
                ly = y;
                anchored = 0;
                down_at = esp_timer_get_time();
            } else {
                if (!anchored && esp_timer_get_time() - down_at >= 12000) {
                    sx = x;
                    sy = y;
                    anchored = 1;
                }
                lx = x;
                ly = y;
            }
        } else if (down) {
            down = false;
            ui_touch_hold(0);
            int dx = lx - sx;
            int dy = ly - sy;
            int64_t now = esp_timer_get_time();
            if (now - last_act >= 220000) {
                last_act = now;
                if (anchored && abs(dx) > 40 && abs(dx) >= abs(dy)) {
                    ui_post_swipe(dx < 0 ? 1 : -1);
                } else {
                    ui_post_tap(lx, ly);
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

esp_err_t touch_init(void)
{
#if defined(TOUCH_XPT2046)
    if (T_CS < 0) {
        ESP_LOGI(TAG, "no touch panel (flasher option)");
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (T_IRQ >= 0) {
        gpio_config_t irq = {
            .pin_bit_mask = 1ULL << T_IRQ,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_ENABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        gpio_config(&irq);
    }
    spi_device_interface_config_t dev = {
        .clock_speed_hz = 2000000, /* XPT2046 is specified to ~2.5 MHz; 4 MHz gave noisy X/Y */
        .mode = 0,
        .spics_io_num = T_CS,
        .queue_size = 1,
    };
    esp_err_t err = spi_bus_add_device(SPI2_HOST, &dev, &s_xpt);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "XPT2046 %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "XPT2046 CS=%d IRQ=%d", T_CS, T_IRQ);
    /* make sure PENIRQ is on from the start (PD = 00) */
    if (display_bus_try()) {
        xpt_raw(0x90);
        display_bus_give();
    }
    cal_load();
    return ESP_OK;
#else
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = TOUCH_SDA,
        .scl_io_num = TOUCH_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags = {.enable_internal_pullup = true},
    };
    i2c_master_bus_handle_t bus;
    esp_err_t err = i2c_new_master_bus(&bus_cfg, &bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c bus %s", esp_err_to_name(err));
        return err;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = AXS_ADDR,
        .scl_speed_hz = 400000,
    };
    err = i2c_master_bus_add_device(bus, &dev_cfg, &s_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c dev %s", esp_err_to_name(err));
        return err;
    }

    err = i2c_master_probe(bus, AXS_ADDR, 100);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "AXS15231B 0x%02X not on I2C", AXS_ADDR);
        return err;
    }
    ESP_LOGI(TAG, "AXS15231B 0x%02X SDA=%d SCL=%d", AXS_ADDR, TOUCH_SDA, TOUCH_SCL);
    cal_load();
    return ESP_OK;
#endif
}

void touch_start(void)
{
    /* Internal stack only — I2C from a PSRAM stack panics the S3.
     * The calibration screen is drawn from this task, hence a bit more than 4 KB. */
    ui_set_touch_cal(touch_calibrate_request, touch_is_calibrated);
    BaseType_t ok = xTaskCreatePinnedToCore(touch_task, "touch", 5120, NULL, NR_PRIO_INPUT, NULL, NR_CORE_INPUT);
    if (ok != pdPASS) {
        ok = xTaskCreatePinnedToCore(touch_task, "touch", 4096, NULL, NR_PRIO_INPUT, NULL, NR_CORE_INPUT);
    }
    if (ok != pdPASS) {
        ok = xTaskCreatePinnedToCore(touch_task, "touch", 3072, NULL, NR_PRIO_INPUT, NULL, NR_CORE_INPUT);
    }
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "task create failed");
    }
}
