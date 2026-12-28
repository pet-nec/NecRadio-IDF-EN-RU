#include "nr_svc.h"
#include "fm.h"

#include "app_cores.h"
#include "board.h"
#include "btlink.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "player.h"
#include "wifi_sta.h"

#include <stdio.h>
#include <string.h>

static const char *TAG = "fm";

#define RDA5807_ADDR      0x10
#define RDA5807_ADDR_RAND 0x11
#define FM_REG05_BASE     0x88B0
/* KIT_FM_I2S_OUT (run time): RDA5807FP: 04H bit 6 I2S_ENABLE (+ DE 50 us). 06H: bit 12 slave, bit 11 WS_LR (ws=0 -> L,
 * as the ESP32 Philips frame), bit 9 signed 16-bit, bits 7:4 = 0111 44.1 kHz (master only),
 * bits 1:0 L/R data delayed 1 SCK (Philips). Loud crackle instead of music: try 0x1A70. */
#ifndef FM_I2S_REG06
#define FM_I2S_REG06      0x1A73
#endif
#define FM_REG04          (KIT_FM_I2S_OUT ? 0x0840 : 0x0800)
#define FM_REG06          (KIT_FM_I2S_OUT ? FM_I2S_REG06 : 0x0000)

enum {
    FMQ_START = 1,
    FMQ_STOP,
    FMQ_TUNE,
    FMQ_TUNE_BY,
    FMQ_SEEK,
    FMQ_SCAN,
    FMQ_VOL,
    FMQ_FAV_ADD,
    FMQ_FAV_DEL,
    FMQ_FAV_TUNE,
    FMQ_FAV_STEP,
    FMQ_SCAN_TUNE,
    FMQ_RDS,
};

typedef struct {
    int cmd;
    int a;
} fmq_t;

static i2c_master_dev_handle_t s_seq;
static i2c_master_dev_handle_t s_rand;
static SemaphoreHandle_t s_mu;
static QueueHandle_t s_q;

static volatile int s_present;
static volatile int s_on;
static volatile int s_freq = 10170;
static volatile int s_rssi;
static volatile int s_stereo;
static volatile int s_scanning;
/* RDS (station name sent by the station): web FM tab switch, off by default. Every new
 * RDS text redraws the whole screen (full QSPI frame), heard as noise in FM. */
static volatile bool s_rds_on;
/* 02H when on: DHIZ, DMUTE, NEW_METHOD, ENABLE, + RDS_EN (bit 3) with RDS on */
#define FM_REG02_ON (s_rds_on ? 0xC00D : 0xC005)
static uint16_t s_reg02 = 0xC005;
/* Forced mono on a weak signal, with hysteresis: one threshold (25) flipped mono/stereo
 * and rewrote all registers every 50 ms when RSSI sat near it (audible drop-outs). */
#define FM_MONO_ON_RSSI  22
#define FM_MONO_OFF_RSSI 28
static int s_mono;
static int s_bad_chan;      /* polls in a row where the chip is not on s_freq */
static int s_i2c_err;       /* failed status reads since the last log line */
static int64_t s_i2c_err_log;
static int s_chk_tick;      /* chip_check() runs every 20 polls (~1 s) */
static int s_chk_bad;
static int s_chk_first;     /* first check after start: a mismatch means no 02H read-back */
static int s_chk_off;
/* FM off: ENABLE=0 and also DHIZ=0 (audio pins high impedance) + DMUTE=0 (muted).
 * The old 0xC00C kept the outputs driven and unmuted while powered down: LOUT/ROUT share
 * the amplifier input with the I2S DAC, so the idle chip loaded that line and could add
 * its own hiss / 32 kHz whine to internet radio, SD and Bluetooth. */
#define FM_REG02_OFF 0x0000
static char s_rds[16];
static char s_rds_ps[9];
static uint8_t s_rds_got;
static int s_scan_n;
static int s_scan_freq[FM_SCAN_MAX];
static int s_scan_kick;
static int s_scan_last;
static int s_scan_steps;
static int64_t s_scan_wait;
static int s_fav_n;
static int s_fav_i;
static int s_fav_freq[FM_FAV_MAX];
static char s_fav_name[FM_FAV_MAX][16];
static void (*s_redraw)(void);
static volatile int64_t s_freq_save_due;

static void ask_redraw(void)
{
    if (s_redraw) {
        s_redraw();
    }
}

void fm_set_redraw(void (*fn)(void))
{
    s_redraw = fn;
}

static int clamp_freq(int f)
{
    if (f < FM_FREQ_MIN) {
        f = FM_FREQ_MIN;
    }
    if (f > FM_FREQ_MAX) {
        f = FM_FREQ_MAX;
    }
    return f;
}

void fm_freq_label(int freq, char *buf, size_t n)
{
    if (!buf || !n) {
        return;
    }
    freq = clamp_freq(freq);
    snprintf(buf, n, "%d.%02d", freq / 100, freq % 100);
}

void fm_freq_text(char *buf, size_t n)
{
    fm_freq_label(s_freq, buf, n);
}

static bool fm_write(uint8_t reg, uint16_t val)
{
    if (!s_rand) {
        return false;
    }
    uint8_t b[3] = {reg, (uint8_t)(val >> 8), (uint8_t)val};
    esp_err_t e = i2c_master_transmit(s_rand, b, sizeof(b), 50);
    static int s_wlog;
    if (e != ESP_OK && s_wlog < 12) {
        s_wlog++;
        ESP_LOGW(TAG, "write %02XH=0x%04X: %s", reg, val, esp_err_to_name(e));
    }
    return e == ESP_OK;
}

static bool fm_read_ok(uint8_t reg, uint16_t *out);

/* Software power-down (02H = 0: ENABLE=0, outputs high impedance, muted) with a check:
 * one lost I2C write left the chip running and adding noise to the other sources.
 * A read-back that fails or shows ENABLE still set is retried; a chip that does not
 * read 02H back (see chip_check) is taken as off once the write was acknowledged. */
static void fm_power_down(void)
{
    for (int i = 0; i < 3; i++) {
        if (fm_write(0x02, FM_REG02_OFF)) {
            uint16_t r2 = 0;
            if (!fm_read_ok(0x02, &r2) || !(r2 & 0x0001)) {
                ESP_LOGI(TAG, "chip asleep (02H=0x%04X)", r2);
                return;
            }
            ESP_LOGW(TAG, "02H=0x%04X after power-down, retry", r2);
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    ESP_LOGW(TAG, "power-down not confirmed: I2C wiring / pull-ups?");
}

static uint16_t fm_read(uint8_t reg)
{
    if (!s_rand) {
        return 0;
    }
    uint8_t wr = reg;
    uint8_t rd[2] = {0, 0};
    if (i2c_master_transmit_receive(s_rand, &wr, 1, rd, 2, 50) != ESP_OK) {
        return 0;
    }
    return ((uint16_t)rd[0] << 8) | rd[1];
}

static bool fm_read_ok(uint8_t reg, uint16_t *out)
{
    if (!s_rand) {
        return false;
    }
    uint8_t wr = reg;
    uint8_t rd[2] = {0, 0};
    if (i2c_master_transmit_receive(s_rand, &wr, 1, rd, 2, 50) != ESP_OK) {
        return false;
    }
    *out = ((uint16_t)rd[0] << 8) | rd[1];
    return true;
}

static int chip_vol(int vol)
{
    if (vol <= 0) {
        return 0;
    }
    if (vol > 100) {
        vol = 100;
    }
    int chip = 1 + ((vol - 1) * 14) / 99;
    if (chip < 1) {
        chip = 1;
    }
    if (chip > 15) {
        chip = 15;
    }
    return chip;
}

static void apply_chip(void)
{
    if (!s_present) {
        return;
    }
    /* The chip volume follows the encoder in every mode. With the RDA5807FP I2S option
     * it used to be fixed at 15 (level only on the I2S path), so the analog LOUT/ROUT
     * of the FP stayed at full volume and the encoder did nothing there. */
    int chip = chip_vol(player_volume());
    if (chip <= 0) {
        s_reg02 &= ~0x4000;
        chip = 0;
    } else {
        s_reg02 |= 0x4000;
    }
    if (s_mono) {
        s_reg02 |= 0x2000;
    } else {
        s_reg02 &= ~0x2000;
    }
    uint16_t r5 = (uint16_t)((FM_REG05_BASE & ~0x000F) | (chip & 0x0F));
    if (!s_scanning) {
        fm_write(0x02, s_reg02);
    }
    fm_write(0x04, FM_REG04);
    fm_write(0x05, r5);
    uint16_t chan = (uint16_t)((clamp_freq(s_freq) - 8700) / 10);
    uint16_t r3 = (uint16_t)(chan << 6);
    uint8_t seq[8] = {
        (uint8_t)(s_reg02 >> 8), (uint8_t)s_reg02,
        (uint8_t)(r3 >> 8), (uint8_t)r3,
        (uint8_t)(FM_REG04 >> 8), (uint8_t)FM_REG04,
        (uint8_t)(r5 >> 8), (uint8_t)r5,
    };
    if (s_seq) {
        i2c_master_transmit(s_seq, seq, sizeof(seq), 50);
    }
}

static void save_freq_now(void)
{
    nvs_handle_t nvs;
    if (nvs_open("fm", NVS_READWRITE, &nvs) != ESP_OK) {
        return;
    }
    nvs_set_i32(nvs, "freq", s_freq);
    nvs_commit(nvs);
    nvs_close(nvs);
}

static void save_freq_deferred(void)
{
    s_freq_save_due = esp_timer_get_time() + 1500000;
}

static void save_favs(void)
{
    nvs_handle_t nvs;
    if (nvs_open("fm", NVS_READWRITE, &nvs) != ESP_OK) {
        return;
    }
    nvs_set_i32(nvs, "fn", s_fav_n);
    for (int i = 0; i < FM_FAV_MAX; i++) {
        char fk[12], nk[12];
        snprintf(fk, sizeof(fk), "f%d", i);
        snprintf(nk, sizeof(nk), "n%d", i);
        if (i < s_fav_n) {
            nvs_set_i32(nvs, fk, s_fav_freq[i]);
            nvs_set_str(nvs, nk, s_fav_name[i]);
        } else {
            nvs_erase_key(nvs, fk);
            nvs_erase_key(nvs, nk);
        }
    }
    nvs_commit(nvs);
    nvs_close(nvs);
}

static void load_nvs(void)
{
    nvs_handle_t nvs;
    if (nvs_open("fm", NVS_READONLY, &nvs) != ESP_OK) {
        return;
    }
    int32_t f = s_freq;
    if (nvs_get_i32(nvs, "freq", &f) == ESP_OK) {
        s_freq = clamp_freq((int)f);
    }
    int32_t n = 0;
    nvs_get_i32(nvs, "fn", &n);
    if (n < 0) {
        n = 0;
    }
    if (n > FM_FAV_MAX) {
        n = FM_FAV_MAX;
    }
    int w = 0;
    for (int i = 0; i < n; i++) {
        char fk[12], nk[12];
        snprintf(fk, sizeof(fk), "f%d", i);
        snprintf(nk, sizeof(nk), "n%d", i);
        int32_t ff = 0;
        if (nvs_get_i32(nvs, fk, &ff) != ESP_OK || ff < FM_FREQ_MIN || ff > FM_FREQ_MAX) {
            continue;
        }
        s_fav_freq[w] = (int)ff;
        size_t ln = sizeof(s_fav_name[w]);
        if (nvs_get_str(nvs, nk, s_fav_name[w], &ln) != ESP_OK) {
            fm_freq_label(s_fav_freq[w], s_fav_name[w], sizeof(s_fav_name[w]));
        }
        w++;
    }
    s_fav_n = w;
    nvs_close(nvs);
}

static void clear_rds(void)
{
    s_rds[0] = 0;
    memset(s_rds_ps, 0, sizeof(s_rds_ps));
    s_rds_got = 0;
}

static void lock(void)
{
    if (s_mu) {
        xSemaphoreTake(s_mu, portMAX_DELAY);
    }
}

static void unlock(void)
{
    if (s_mu) {
        xSemaphoreGive(s_mu);
    }
}

static void post(int cmd, int a)
{
    if (!s_q) {
        return;
    }
    fmq_t m = {.cmd = cmd, .a = a};
    xQueueSend(s_q, &m, 0);
}

static void do_tune(int freq)
{
    s_freq = clamp_freq(freq);
    if (!s_present) {
        return;
    }
    uint16_t chan = (uint16_t)((s_freq - 8700) / 10);
    fm_write(0x03, (uint16_t)((chan << 6) | 0x10));
    vTaskDelay(pdMS_TO_TICKS(80));
    clear_rds();
    save_freq_deferred();
    if (s_on) {
        apply_chip();
    }
}

void fm_set_freq(int freq)
{
    s_freq = clamp_freq(freq);
    post(FMQ_TUNE, s_freq);
    ask_redraw();
}

void fm_tune_by(int step)
{
    s_freq = clamp_freq(s_freq + step);
    post(FMQ_TUNE_BY, step);
    ask_redraw();
}

void fm_set_volume(int percent)
{
    (void)percent;
    post(FMQ_VOL, 0);
}

static void do_start(void)
{
    if (!s_present || !nr_svc_on(SRC_FM)) {
        return;
    }
    player_exclusive_source(SRC_FM);
    s_on = 1;
    player_source_started(SRC_FM);
    s_reg02 = FM_REG02_ON;
    s_bad_chan = 0;
    s_chk_tick = 0;
    s_chk_bad = 0;
    s_chk_first = 1;
    fm_write(0x02, s_reg02);
    vTaskDelay(pdMS_TO_TICKS(40));
    fm_write(0x06, FM_REG06);
    uint16_t chan = (uint16_t)((clamp_freq(s_freq) - 8700) / 10);
    fm_write(0x03, (uint16_t)((chan << 6) | 0x10));
    vTaskDelay(pdMS_TO_TICKS(80));
    apply_chip();
    if (KIT_FM_I2S_OUT && !player_fm_i2s_start()) {
        ESP_LOGW(TAG, "I2S audio path did not start");
    }
    ESP_LOGI(TAG, "ON %d", s_freq);
}

static void do_stop(void)
{
    s_scanning = 0;
    s_scan_kick = 0;
    if (KIT_FM_I2S_OUT) {
        player_fm_i2s_stop();
    }
    if (s_present) {
        fm_power_down();
    }
    s_on = 0;
    if (player_source() == SRC_FM) {
        player_source_stopped(SRC_FM);
    }
    ESP_LOGI(TAG, "OFF");
}

void fm_start(void)
{
    post(FMQ_START, 0);
    ask_redraw();
}

void fm_stop(void)
{
    s_on = 0;
    post(FMQ_STOP, 0);
    ask_redraw();
}

void fm_exclusive_leaving(void)
{
    if (s_on || s_scanning) {
        post(FMQ_STOP, 1);
    }
}

static void do_seek(int dir)
{
    if (!s_present) {
        return;
    }
    if (!s_on) {
        do_start();
    }
    if (dir >= 0) {
        s_reg02 |= 0x0200;
    } else {
        s_reg02 &= ~0x0200;
    }
    s_reg02 |= 0x0100;
    fm_write(0x02, s_reg02);
    int64_t t0 = esp_timer_get_time();
    while (esp_timer_get_time() - t0 < 1200000) {
        uint16_t a = fm_read(0x0A);
        if (a & 0x4000) {
            uint16_t chan = a & 0x03FF;
            s_freq = clamp_freq(8700 + (int)chan * 10);
            s_stereo = (a & 0x0400) ? 1 : 0;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    s_reg02 &= ~0x0100;
    fm_write(0x02, s_reg02);
    clear_rds();
    save_freq_deferred();
    apply_chip();
}

void fm_set_rds(bool on)
{
    s_rds_on = on;
    post(FMQ_RDS, on ? 1 : 0);
    ask_redraw();
}

bool fm_rds_enabled(void)
{
    return s_rds_on;
}

/* Wi-Fi bursts a few cm from the tuner overload its input and its AGC cuts the gain.
 * While FM is on the Wi-Fi modem sleeps between beacons, or is stopped completely
 * with this switch (web FM tab, FM screen, settings fm_wifi_off). */
static volatile bool s_wifi_off;

void fm_set_wifi_off(bool off)
{
    s_wifi_off = off;
    ask_redraw();
}

bool fm_wifi_off_enabled(void)
{
    return s_wifi_off;
}

void fm_seek(int dir)
{
    post(FMQ_SEEK, dir >= 0 ? 1 : -1);
}

static void scan_add(int f)
{
    for (int i = 0; i < s_scan_n; i++) {
        if (s_scan_freq[i] == f) {
            return;
        }
    }
    if (s_scan_n >= FM_SCAN_MAX) {
        return;
    }
    s_scan_freq[s_scan_n++] = f;
}

static void scan_stop_locked(void)
{
    if (!s_scanning) {
        return;
    }
    s_scanning = 0;
    s_scan_kick = 0;
    s_reg02 &= ~0x0100;
    if (s_present) {
        fm_write(0x02, s_reg02);
    }
    ESP_LOGI(TAG, "scan done %d", s_scan_n);
}

static void do_scan_start(void)
{
    if (!s_present) {
        return;
    }
    if (s_scanning) {
        scan_stop_locked();
        return;
    }
    if (!s_on) {
        do_start();
    }
    s_scan_n = 0;
    s_scan_last = s_freq;
    s_scan_steps = 0;
    s_scanning = 1;
    s_scan_kick = 1;
    ESP_LOGI(TAG, "scan start");
}

static void do_fav_add(void)
{
    int f = clamp_freq(s_freq);
    for (int i = 0; i < s_fav_n; i++) {
        if (s_fav_freq[i] == f) {
            s_fav_i = i;
            return;
        }
    }
    if (s_fav_n >= FM_FAV_MAX) {
        return;
    }
    s_fav_freq[s_fav_n] = f;
    if (s_rds[0]) {
        strlcpy(s_fav_name[s_fav_n], s_rds, sizeof(s_fav_name[s_fav_n]));
    } else {
        fm_freq_label(f, s_fav_name[s_fav_n], sizeof(s_fav_name[s_fav_n]));
    }
    s_fav_i = s_fav_n;
    s_fav_n++;
    save_favs();
}

static void do_fav_del(int idx)
{
    if (idx < 0 || idx >= s_fav_n) {
        return;
    }
    for (int i = idx; i < s_fav_n - 1; i++) {
        s_fav_freq[i] = s_fav_freq[i + 1];
        memcpy(s_fav_name[i], s_fav_name[i + 1], sizeof(s_fav_name[i]));
    }
    s_fav_n--;
    if (s_fav_i >= s_fav_n) {
        s_fav_i = s_fav_n - 1;
    }
    if (s_fav_i < 0) {
        s_fav_i = 0;
    }
    save_favs();
}

static void do_fav_tune(int idx)
{
    if (idx < 0 || idx >= s_fav_n) {
        return;
    }
    s_fav_i = idx;
    if (!s_on) {
        do_start();
    }
    do_tune(s_fav_freq[idx]);
    if (s_fav_name[idx][0]) {
        strlcpy(s_rds, s_fav_name[idx], sizeof(s_rds));
    }
}

void fm_scan_start(void)
{
    post(FMQ_SCAN, 0);
    ask_redraw();
}

void fm_scan_tune(int idx)
{
    post(FMQ_SCAN_TUNE, idx);
    ask_redraw();
}

void fm_fav_add(void)
{
    post(FMQ_FAV_ADD, 0);
    ask_redraw();
}

void fm_fav_del(int idx)
{
    post(FMQ_FAV_DEL, idx);
    ask_redraw();
}

void fm_fav_tune(int idx)
{
    post(FMQ_FAV_TUNE, idx);
    ask_redraw();
}

void fm_fav_step(int dir)
{
    post(FMQ_FAV_STEP, dir);
    ask_redraw();
}

bool fm_present(void)
{
    return s_present;
}

bool fm_is_on(void)
{
    return s_on;
}

bool fm_scanning(void)
{
    return s_scanning;
}

bool fm_stereo(void)
{
    return s_stereo;
}

int fm_freq(void)
{
    return s_freq;
}

int fm_rssi(void)
{
    return s_rssi;
}

int fm_scan_count(void)
{
    return s_scan_n;
}

int fm_scan_freq(int idx)
{
    if (idx < 0 || idx >= s_scan_n) {
        return 0;
    }
    return s_scan_freq[idx];
}

int fm_fav_count(void)
{
    return s_fav_n;
}

int fm_fav_index(void)
{
    return s_fav_i;
}

int fm_fav_freq(int idx)
{
    if (idx < 0 || idx >= s_fav_n) {
        return 0;
    }
    return s_fav_freq[idx];
}

const char *fm_fav_name(int idx)
{
    if (idx < 0 || idx >= s_fav_n) {
        return "";
    }
    return s_fav_name[idx];
}

const char *fm_rds(void)
{
    return s_rds;
}

static void scan_poll(void)
{
    if (!s_scanning || !s_present) {
        return;
    }
    if (s_scan_kick) {
        s_scan_kick = 0;
        if (!s_on) {
            do_start();
        }
        s_reg02 |= 0x0200;
        s_reg02 |= 0x0100;
        fm_write(0x02, s_reg02);
        s_scan_wait = esp_timer_get_time();
        return;
    }
    uint16_t a = fm_read(0x0A);
    bool stc = a & 0x4000;
    if (!stc && esp_timer_get_time() - s_scan_wait < 1400000) {
        return;
    }
    s_reg02 &= ~0x0100;
    fm_write(0x02, s_reg02);
    uint16_t chan = a & 0x03FF;
    int f = clamp_freq(8700 + (int)chan * 10);
    uint16_t b = fm_read(0x0B);
    bool true_st = b & 0x0100;
    int rssi = (b >> 9) & 0x7F;
    s_rssi = rssi;
    s_mono = rssi < FM_MONO_ON_RSSI;
    s_freq = f;
    s_scan_steps++;
    bool wrapped = (s_scan_last > 0 && f < s_scan_last);
    s_scan_last = f;
    ask_redraw();
    if (true_st && rssi >= 18) {
        scan_add(f);
        scan_stop_locked();
        save_freq_deferred();
        apply_chip();
        return;
    }
    if (wrapped || s_scan_steps >= 50) {
        scan_stop_locked();
        apply_chip();
        return;
    }
    s_scan_kick = 1;
}

static void retune_now(void)
{
    uint16_t chan = (uint16_t)((clamp_freq(s_freq) - 8700) / 10);
    fm_write(0x03, (uint16_t)((chan << 6) | 0x10));
    vTaskDelay(pdMS_TO_TICKS(80));
    apply_chip();
}

/* About once a second: is the chip still powered up and unmuted as we left it? A supply
 * dip resets the RDA5807 to its defaults (disabled, muted): silence until the next FM
 * start. Then set it up again on the same frequency. */
static void chip_check(void)
{
    if (s_chk_off || ++s_chk_tick < 20) {
        return;
    }
    s_chk_tick = 0;
    uint16_t r2 = 0;
    if (!fm_read_ok(0x02, &r2)) {
        return;
    }
    const uint16_t mask = 0xC001; /* DHIZ, DMUTE, ENABLE */
    if ((r2 & mask) == (s_reg02 & mask)) {
        s_chk_bad = 0;
        s_chk_first = 0;
        return;
    }
    if (s_chk_first) {
        s_chk_off = 1;
        ESP_LOGW(TAG, "02H reads 0x%04X right after start (want 0x%04X): chip state check off", r2, s_reg02);
        return;
    }
    if (++s_chk_bad < 2) {
        return;
    }
    s_chk_bad = 0;
    ESP_LOGW(TAG, "chip lost its setup (02H=0x%04X, want 0x%04X), reset? set up again on %d", r2, s_reg02,
             s_freq);
    fm_write(0x02, s_reg02);
    vTaskDelay(pdMS_TO_TICKS(40));
    fm_write(0x06, FM_REG06);
    retune_now();
}

static void poll_status(void)
{
    if (!s_present || !s_on) {
        return;
    }
    uint16_t a = 0;
    uint16_t b = 0;
    if (!fm_read_ok(0x0A, &a) || !fm_read_ok(0x0B, &b)) {
        /* a failed read used to give RSSI 0 -> mono flip -> full register rewrite */
        s_i2c_err++;
        int64_t now = esp_timer_get_time();
        if (now - s_i2c_err_log > 5000000) {
            ESP_LOGW(TAG, "I2C read failed x%d (SDA=%d SCL=%d): wiring / pull-ups?", s_i2c_err, FM_SDA, FM_SCL);
            s_i2c_err_log = now;
            s_i2c_err = 0;
        }
        return;
    }
    int rssi = (b >> 9) & 0x7F;
    s_rssi = rssi;
    int mono = s_mono;
    if (rssi < FM_MONO_ON_RSSI) {
        mono = 1;
    } else if (rssi > FM_MONO_OFF_RSSI) {
        mono = 0;
    }
    if (mono != s_mono) {
        s_mono = mono;
        ESP_LOGI(TAG, "%s, rssi %d", mono ? "mono" : "stereo", rssi);
        apply_chip();
    }
    s_stereo = ((a & 0x0400) && !s_mono) ? 1 : 0;
    /* The frequency is s_freq (the user's choice); READCHAN is only checked against it.
     * It used to be copied into s_freq on every poll, so one garbled I2C read moved the
     * radio: the next encoder step or FM start went on from the wrong channel. */
    int want_chan = (clamp_freq(s_freq) - 8700) / 10;
    int chip_chan = (int)(a & 0x03FF);
    if ((a & 0x4000) && chip_chan != want_chan && uxQueueMessagesWaiting(s_q) == 0) {
        if (++s_bad_chan >= 4) {
            s_bad_chan = 0;
            ESP_LOGW(TAG, "chip on %d instead of %d: tune back", 8700 + chip_chan * 10, s_freq);
            retune_now();
            return;
        }
    } else {
        s_bad_chan = 0;
    }
    chip_check();
    if (s_rds_on && (a & 0x8000)) {
        uint16_t c = fm_read(0x0C);
        uint16_t d = fm_read(0x0D);
        uint8_t gt = (c >> 12) & 0x0F;
        if (gt == 0) {
            int idx = c & 0x03;
            char c0 = (char)((d >> 8) & 0xFF);
            char c1 = (char)(d & 0xFF);
            if (c0 >= 32 && c0 < 127) {
                s_rds_ps[idx * 2] = c0;
            }
            if (c1 >= 32 && c1 < 127) {
                s_rds_ps[idx * 2 + 1] = c1;
            }
            s_rds_got |= (uint8_t)(1 << idx);
            s_rds_ps[8] = 0;
            if (s_rds_got == 0x0F) {
                char n[9];
                strlcpy(n, s_rds_ps, sizeof(n));
                char *p = n;
                while (*p == ' ') {
                    p++;
                }
                size_t L = strlen(p);
                while (L && p[L - 1] == ' ') {
                    p[--L] = 0;
                }
                if (L && strcmp(p, s_rds) != 0) {
                    strlcpy(s_rds, p, sizeof(s_rds));
                    ask_redraw();
                }
            }
        }
    }
}

static void handle_cmd(fmq_t m)
{
    switch (m.cmd) {
    case FMQ_START:
        do_start();
        break;
    case FMQ_STOP:
        if (m.a) {
            ESP_LOGI(TAG, "stop: another source takes the output");
        }
        do_stop();
        break;
    case FMQ_TUNE:
        do_tune(m.a);
        break;
    case FMQ_TUNE_BY:
        if (s_scanning) {
            scan_stop_locked();
        }
        if (!s_on && s_present) {
            do_start();
        }
        do_tune(s_freq);
        break;
    case FMQ_SEEK:
        if (s_scanning) {
            scan_stop_locked();
        }
        do_seek(m.a);
        break;
    case FMQ_SCAN:
        do_scan_start();
        break;
    case FMQ_VOL:
        if (s_present && (s_on || s_scanning)) {
            apply_chip();
        }
        break;
    case FMQ_RDS:
        clear_rds();
        if (s_rds_on) {
            s_reg02 |= 0x0008;
        } else {
            s_reg02 &= ~0x0008;
        }
        if (s_present && s_on && !s_scanning) {
            fm_write(0x02, s_reg02);
        }
        ESP_LOGI(TAG, "RDS %s", s_rds_on ? "on" : "off");
        break;
    case FMQ_FAV_ADD:
        do_fav_add();
        break;
    case FMQ_FAV_DEL:
        do_fav_del(m.a);
        break;
    case FMQ_FAV_TUNE:
        do_fav_tune(m.a);
        break;
    case FMQ_FAV_STEP: {
        if (s_fav_n <= 0) {
            break;
        }
        int i = s_fav_i + m.a;
        if (i < 0) {
            i = s_fav_n - 1;
        }
        if (i >= s_fav_n) {
            i = 0;
        }
        do_fav_tune(i);
        break;
    }
    case FMQ_SCAN_TUNE:
        if (m.a < 0 || m.a >= s_scan_n) {
            break;
        }
        if (s_scanning) {
            scan_stop_locked();
        }
        if (!s_on) {
            do_start();
        }
        do_tune(s_scan_freq[m.a]);
        break;
    default:
        break;
    }
}

/* I2C quiet: every transfer on the RDA5807 bus is heard as a faint tick in its audio, and
 * the status poll ran 20 times a second. Some seconds after the last command (time enough
 * for the mono/stereo choice, the chip check and, with RDS on, the station name) the poll
 * stops and the bus stays idle until the next command. While quiet, RSSI / stereo / RDS
 * on screen keep their last values and a chip reset is only noticed at the next action. */
#define FM_QUIET_AFTER_US     (8 * 1000000LL)
#define FM_QUIET_RDS_MAX_US   (30 * 1000000LL)

static bool poll_wanted(int64_t now, int64_t last_cmd)
{
    if (s_scanning || s_bad_chan) {
        return true;
    }
    if (now - last_cmd < FM_QUIET_AFTER_US) {
        return true;
    }
    return s_rds_on && s_rds_got != 0x0F && now - last_cmd < FM_QUIET_RDS_MAX_US;
}

static void fm_task(void *arg)
{
    (void)arg;
    int64_t last_cmd = esp_timer_get_time();
    bool quiet = false;
    for (;;) {
        fmq_t m;
        while (xQueueReceive(s_q, &m, 0) == pdTRUE) {
            lock();
            handle_cmd(m);
            unlock();
            ask_redraw();
            last_cmd = esp_timer_get_time();
        }
        lock();
        bool want = poll_wanted(esp_timer_get_time(), last_cmd);
        if (s_on && want == quiet) {
            quiet = !want;
            ESP_LOGI(TAG, "I2C %s", quiet ? "quiet (no polling until the next command)" : "polling");
        }
        if (s_scanning) {
            scan_poll();
        } else if (want) {
            poll_status();
        }
        int64_t due = s_freq_save_due;
        if (due && esp_timer_get_time() >= due) {
            s_freq_save_due = 0;
            save_freq_now();
        }
        unlock();
        /* acts only on a change (and retries itself while Wi-Fi is still starting) */
        wifi_sta_quiet(s_on ? (s_wifi_off ? 2 : 1) : 0);
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

esp_err_t fm_init(void)
{
    if (!KIT_FM) {
        s_present = 0;
        ESP_LOGI(TAG, "disabled");
        return ESP_OK;
    }
    s_mu = xSemaphoreCreateMutex();
    s_q = xQueueCreate(8, sizeof(fmq_t));
    load_nvs();

    /* try the flasher pins, then the same two wires swapped (the usual wiring slip);
     * when nothing answers, scan the bus so the log says what is there at all */
    i2c_master_bus_handle_t bus = NULL;
    esp_err_t err = ESP_FAIL;
    bool found = false;
    {
        /* idle bus check: with pull-ups both lines must read 1; 0 = shorted / held low */
        int pins[2] = {FM_SDA, FM_SCL};
        int lv[2][3];
        for (int i = 0; i < 2; i++) {
            gpio_reset_pin(pins[i]);
            gpio_set_direction(pins[i], GPIO_MODE_INPUT);
            gpio_set_pull_mode(pins[i], GPIO_PULLUP_ONLY);
        }
        vTaskDelay(pdMS_TO_TICKS(5));
        for (int i = 0; i < 2; i++) {
            lv[i][0] = gpio_get_level(pins[i]);
        }
        for (int i = 0; i < 2; i++) {
            gpio_set_pull_mode(pins[i], GPIO_PULLDOWN_ONLY);
        }
        vTaskDelay(pdMS_TO_TICKS(5));
        for (int i = 0; i < 2; i++) {
            lv[i][1] = gpio_get_level(pins[i]);
            gpio_set_pull_mode(pins[i], GPIO_FLOATING);
        }
        ESP_LOGI(TAG, "idle lines: SDA(GPIO%d) pull-up %d pull-down %d, SCL(GPIO%d) pull-up %d pull-down %d",
                 pins[0], lv[0][0], lv[0][1], pins[1], lv[1][0], lv[1][1]);
    }
    const int try_pins[2][2] = {{FM_SDA, FM_SCL}, {FM_SCL, FM_SDA}};
    for (int k = 0; k < 2 && !found; k++) {
        i2c_master_bus_config_t bus_cfg = {
            .i2c_port = I2C_NUM_1,
            .sda_io_num = try_pins[k][0],
            .scl_io_num = try_pins[k][1],
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .flags = {.enable_internal_pullup = true},
        };
        err = i2c_new_master_bus(&bus_cfg, &bus);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "i2c bus SDA=%d SCL=%d: %s", try_pins[k][0], try_pins[k][1], esp_err_to_name(err));
            bus = NULL;
            continue;
        }
        found = i2c_master_probe(bus, RDA5807_ADDR, 80) == ESP_OK ||
                i2c_master_probe(bus, RDA5807_ADDR_RAND, 80) == ESP_OK;
        if (found) {
            if (k == 1) {
                ESP_LOGW(TAG, "RDA5807M answers with SDA/SCL SWAPPED: wires SDA->GPIO%d SCL->GPIO%d",
                         try_pins[k][0], try_pins[k][1]);
            }
            break;
        }
        char seen[96] = "";
        int sn = 0;
        for (int a = 0x08; a < 0x78 && sn < (int)sizeof(seen) - 6; a++) {
            if (i2c_master_probe(bus, (uint16_t)a, 20) == ESP_OK) {
                sn += snprintf(seen + sn, sizeof(seen) - sn, " 0x%02X", a);
            }
        }
        ESP_LOGW(TAG, "scan SDA=%d SCL=%d:%s", try_pins[k][0], try_pins[k][1], sn ? seen : " nothing answers");
        i2c_del_master_bus(bus);
        bus = NULL;
    }
    s_present = found ? 1 : 0;
    ESP_LOGI(TAG, "RDA5807M %s SDA=%d SCL=%d", found ? "found" : "NOT found", FM_SDA, FM_SCL);
    if (found) {
        /* all register access goes through 0x11 (random access): say which address answers */
        bool a10 = i2c_master_probe(bus, RDA5807_ADDR, 80) == ESP_OK;
        bool a11 = i2c_master_probe(bus, RDA5807_ADDR_RAND, 80) == ESP_OK;
        ESP_LOGI(TAG, "address 0x10 %s, 0x11 %s", a10 ? "ACK" : "no answer", a11 ? "ACK" : "no answer");
    }
    if (KIT_FM_I2S_OUT) {
        ESP_LOGI(TAG, "RDA5807FP I2S mode: SD -> GPIO%d, SCK/WS from the DAC lines", FM_I2S_DIN);
    }
    if (!found) {
        xTaskCreatePinnedToCore(fm_task, "fm", 4096, NULL, NR_PRIO_INPUT, NULL, NR_CORE_INPUT);
        return ESP_OK;
    }

    i2c_device_config_t seq_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = RDA5807_ADDR,
        .scl_speed_hz = 100000,
    };
    i2c_device_config_t rand_cfg = seq_cfg;
    rand_cfg.device_address = RDA5807_ADDR_RAND;
    err = i2c_master_bus_add_device(bus, &seq_cfg, &s_seq);
    if (err != ESP_OK) {
        return err;
    }
    err = i2c_master_bus_add_device(bus, &rand_cfg, &s_rand);
    if (err != ESP_OK) {
        return err;
    }

    {
        uint16_t r0 = 0, r2 = 0, r3 = 0;
        bool ok0 = fm_read_ok(0x00, &r0);
        bool ok2 = fm_read_ok(0x02, &r2);
        bool ok3 = fm_read_ok(0x03, &r3);
        ESP_LOGI(TAG, "before reset: 00H %s0x%04X 02H %s0x%04X 03H %s0x%04X", ok0 ? "" : "FAIL ", r0,
                 ok2 ? "" : "FAIL ", r2, ok3 ? "" : "FAIL ", r3);
        uint8_t b[3] = {0x02, 0x00, 0x02};
        esp_err_t we = i2c_master_transmit(s_rand, b, sizeof(b), 50);
        uint16_t r = 0;
        bool rd = fm_read_ok(0x00, &r);
        ESP_LOGI(TAG, "soft reset write: %s, chip id read: %s 0x%04X", esp_err_to_name(we), rd ? "ok" : "FAIL", r);
    }
    vTaskDelay(pdMS_TO_TICKS(50));
    s_reg02 = FM_REG02_ON;
    fm_write(0x02, s_reg02);
    vTaskDelay(pdMS_TO_TICKS(80));
    apply_chip();
    fm_write(0x06, FM_REG06);
    fm_power_down();
    s_on = 0;

    BaseType_t ok = xTaskCreatePinnedToCore(fm_task, "fm", 4096, NULL, NR_PRIO_INPUT, NULL, NR_CORE_INPUT);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "task failed");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
