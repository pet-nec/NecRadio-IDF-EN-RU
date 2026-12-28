#include "nr_svc.h"
#include "btlink.h"

#include "app_cores.h"
#include "board.h"
#include "driver/uart.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "player.h"
#include "nr_lang.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char *TAG = "bt";

static volatile int s_present;
static volatile int s_on;
static volatile int s_connected;
static volatile int s_playing;
static char s_phone[64];
static char s_title[96];
static char s_artist[96];
static char s_bt_codec[8];
static int s_bt_hz;
static char s_line[192];
static size_t s_line_n;
static int64_t s_last_rx;
static int64_t s_last_ping;
static void (*s_redraw)(void);
/* Track time for the web progress bar. The companion sends no position, so it is counted
 * here: reset on a new title, running while STATE is "playing". Optional "POS:<ms>" and
 * "LEN:<ms>" lines (AVRCP play position / track length) correct it when the companion has them. */
static int64_t s_trk_acc_us;
static int64_t s_trk_run_at;
static int s_trk_len_ms;

static void trk_run(int playing)
{
    int64_t now = esp_timer_get_time();
    if (playing && !s_trk_run_at) {
        s_trk_run_at = now;
    } else if (!playing && s_trk_run_at) {
        s_trk_acc_us += now - s_trk_run_at;
        s_trk_run_at = 0;
    }
}

static void trk_reset(void)
{
    s_trk_acc_us = 0;
    s_trk_run_at = s_playing ? esp_timer_get_time() : 0;
    s_trk_len_ms = 0;
}

static void ask_redraw(void)
{
    if (s_redraw) {
        s_redraw();
    }
}

void bt_set_redraw(void (*fn)(void))
{
    s_redraw = fn;
}

static void bt_send(const char *s)
{
    if (!s) {
        return;
    }
    uart_write_bytes(BT_UART_NUM, s, strlen(s));
    uart_write_bytes(BT_UART_NUM, "\n", 1);
}

/* A real companion sends text lines (ASCII commands, UTF-8 titles). With no module the
 * floating RX pin gives random bytes: they flooded the log every second and even marked
 * the module as present. */
static bool line_is_text(const char *line)
{
    const unsigned char *p = (const unsigned char *)line;
    while (*p) {
        unsigned char c = *p;
        if (c < 0x20 || c == 0x7f) {
            if (c != '\t') {
                return false;
            }
            p++;
            continue;
        }
        if (c < 0x80) {
            p++;
            continue;
        }
        int more = (c >= 0xc2 && c <= 0xdf) ? 1 : (c >= 0xe0 && c <= 0xef) ? 2 : (c >= 0xf0 && c <= 0xf4) ? 3 : -1;
        if (more < 0) {
            return false;
        }
        p++;
        for (int i = 0; i < more; i++, p++) {
            if ((*p & 0xc0) != 0x80) {
                return false;
            }
        }
    }
    return true;
}

static void handle_line(char *line)
{
    size_t n = strlen(line);
    while (n && (line[n - 1] == '\r' || line[n - 1] == ' ')) {
        line[--n] = 0;
    }
    if (!n || !line_is_text(line)) {
        return;
    }
    ESP_LOGI(TAG, "<< %s", line);
    s_last_rx = esp_timer_get_time();
    s_present = 1;
    if (strcmp(line, "PONG") == 0) {
        return;
    }
    if (strncmp(line, "STATE:", 6) == 0) {
        const char *st = line + 6;
        int was_on = s_on;
        s_on = (strcasecmp(st, "off") != 0);
        s_connected = (strcasecmp(st, "connected") == 0 || strcasecmp(st, "playing") == 0);
        s_playing = (strcasecmp(st, "playing") == 0);
        if (s_on && !was_on) {
            player_source_started(SRC_BT);
        } else         if (!s_on && was_on) {
            player_source_stopped(SRC_BT);
        }
        if (!s_connected) {
            s_bt_codec[0] = 0;
            s_bt_hz = 0;
            trk_reset();
        }
        trk_run(s_playing);
        ask_redraw();
        return;
    }
    if (strncmp(line, "AUDIO:", 6) == 0) {
        const char *p = line + 6;
        while (*p == ' ') {
            p++;
        }
        size_t i = 0;
        while (p[i] && p[i] != ' ' && i + 1 < sizeof(s_bt_codec)) {
            s_bt_codec[i] = p[i];
            i++;
        }
        s_bt_codec[i] = 0;
        s_bt_hz = atoi(p + i);
        ask_redraw();
        return;
    }
    if (strncmp(line, "NAME:", 5) == 0) {
        strlcpy(s_phone, line + 5, sizeof(s_phone));
        ask_redraw();
        return;
    }
    if (strncmp(line, "POS:", 4) == 0) {
        s_trk_acc_us = (int64_t)atoi(line + 4) * 1000;
        s_trk_run_at = s_playing ? esp_timer_get_time() : 0;
        return;
    }
    if (strncmp(line, "LEN:", 4) == 0) {
        s_trk_len_ms = atoi(line + 4);
        if (s_trk_len_ms < 0) {
            s_trk_len_ms = 0;
        }
        return;
    }
    if (strncmp(line, "TITLE:", 6) == 0) {
        if (strcmp(s_title, line + 6) != 0) {
            trk_reset();
        }
        strlcpy(s_title, line + 6, sizeof(s_title));
        ask_redraw();
        return;
    }
    if (strncmp(line, "ARTIST:", 7) == 0) {
        strlcpy(s_artist, line + 7, sizeof(s_artist));
        ask_redraw();
    }
}

static void bt_task(void *arg)
{
    (void)arg;
    uint8_t c;
    for (;;) {
        int n = uart_read_bytes(BT_UART_NUM, &c, 1, pdMS_TO_TICKS(50));
        if (n == 1) {
            if (c == '\n' || c == '\r') {
                if (s_line_n) {
                    s_line[s_line_n] = 0;
                    handle_line(s_line);
                    s_line_n = 0;
                }
            } else if (s_line_n + 1 < sizeof(s_line)) {
                s_line[s_line_n++] = (char)c;
            }
        }
        int64_t now = esp_timer_get_time();
        if (s_present && s_last_rx && now - s_last_rx > 8000000) {
            s_present = 0;
            s_connected = 0;
            s_playing = 0;
            s_bt_codec[0] = 0;
            s_bt_hz = 0;
            ask_redraw();
        }
        int ping_us = s_playing ? 5000000 : 2500000;
        if (now - s_last_ping > ping_us) {
            s_last_ping = now;
            bt_send("PING");
        }
    }
}

esp_err_t bt_link_start_uart(void)
{
    if (!KIT_BT) {
        // companion not fitted (flasher option): leave the UART pins alone
        ESP_LOGI(TAG, "disabled");
        return ESP_OK;
    }
    uart_config_t cfg = {
        .baud_rate = BT_UART_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < 4096) {
        ESP_LOGW(TAG, "skip UART, int heap %u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = uart_driver_install(BT_UART_NUM, 1024, 256, 0, NULL, 0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "uart install %s", esp_err_to_name(err));
        return err;
    }
    uart_param_config(BT_UART_NUM, &cfg);
    uart_set_pin(BT_UART_NUM, BT_UART_TX, BT_UART_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    s_present = 0;
    s_on = 0;
    s_connected = 0;
    s_playing = 0;
    s_phone[0] = 0;
    s_title[0] = 0;
    s_artist[0] = 0;
    s_bt_codec[0] = 0;
    s_bt_hz = 0;
    s_line_n = 0;
    s_last_ping = 0;
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(
        bt_task, "bt", 3072, NULL, NR_PRIO_INPUT, NULL, NR_CORE_INPUT,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "task create failed");
        return ESP_ERR_NO_MEM;
    }
    bt_send("PING");
    /* Companion must not drive the shared DAC until Bluetooth is turned on. */
    bt_send("OFF");
    ESP_LOGI(TAG, "UART%d %d TX=%d RX=%d", BT_UART_NUM, BT_UART_BAUD, BT_UART_TX, BT_UART_RX);
    return ESP_OK;
}

void bt_link_exclusive_leaving(void)
{
    if (!s_on) {
        return;
    }
    bt_send("OFF");
    s_on = 0;
    s_playing = 0;
    player_source_stopped(SRC_BT);
    vTaskDelay(pdMS_TO_TICKS(80));
    player_i2s_claim();
}

void bt_link_start(void)
{
    if (!nr_svc_on(SRC_BT)) {
        return;
    }
    if (!KIT_BT) {
        return;  // no companion: do not release I2S for nothing
    }
    player_exclusive_source(SRC_BT);
    player_i2s_release();
    vTaskDelay(pdMS_TO_TICKS(40));
    bt_send("ON");
    vTaskDelay(pdMS_TO_TICKS(200));
    player_bt_follow();
    bt_set_volume(player_volume());
    s_on = 1;
    player_source_started(SRC_BT);
    ask_redraw();
    ESP_LOGI(TAG, "ON");
}

void bt_link_stop(void)
{
    bt_send("OFF");
    s_on = 0;
    s_playing = 0;
    player_source_stopped(SRC_BT);
    vTaskDelay(pdMS_TO_TICKS(80));
    player_i2s_claim();
    ask_redraw();
    ESP_LOGI(TAG, "OFF");
}

void bt_avrcp(const char *cmd)
{
    if (!cmd || !cmd[0] || !s_present || !s_on) {
        return;
    }
    bt_send(cmd);
}

static int bt_a2dp_level(int percent)
{
    /* 0..127 on the companion is an exponential curve. 42 there is about 7% loud. */
    static const uint8_t map[11] = {0, 48, 76, 89, 98, 105, 111, 116, 120, 124, 127};
    if (percent <= 0) {
        return 0;
    }
    if (percent >= 100) {
        return 127;
    }
    int i = percent / 10;
    int frac = percent % 10;
    return map[i] + (map[i + 1] - map[i]) * frac / 10;
}

void bt_set_volume(int percent)
{
    char buf[16];
    int level = player_bt_on_speaker() ? 127 : bt_a2dp_level(percent);
    snprintf(buf, sizeof(buf), "VOL:%d", level);
    bt_send(buf);
}

bool bt_present(void)
{
    return s_present;
}

bool bt_is_on(void)
{
    return s_on;
}

bool bt_connected(void)
{
    return s_connected;
}

bool bt_playing(void)
{
    return s_playing;
}

void bt_track_pos(int *pos_ms, int *dur_ms)
{
    if (!s_playing) {
        trk_run(0);  /* stopped by a path that does not go through STATE (OFF, timeout) */
    }
    int64_t us = s_trk_acc_us;
    int64_t at = s_trk_run_at;
    if (at) {
        us += esp_timer_get_time() - at;
    }
    int pos = (int)(us / 1000);
    int dur = s_trk_len_ms;
    if (dur > 0 && pos > dur) {
        pos = dur;
    }
    if (pos_ms) {
        *pos_ms = pos;
    }
    if (dur_ms) {
        *dur_ms = dur;
    }
}

const char *bt_phone(void)
{
    return s_phone;
}

const char *bt_title(void)
{
    return s_title;
}

const char *bt_artist(void)
{
    return s_artist;
}

const char *bt_status_text(void)
{
    if (!s_present) {
        return TR("НЕТ МОДУЛЯ", "NO MODULE");
    }
    if (!s_on) {
        return TR("ВЫКЛ", "OFF");
    }
    if (s_playing) {
        return TR("ИГРАЕТ", "PLAYING");
    }
    if (s_connected) {
        return TR("ПОДКЛЮЧЁН", "CONNECTED");
    }
    return TR("ОЖИДАНИЕ", "WAITING");
}

void bt_media_text(char *buf, size_t n, int compact)
{
    if (!buf || !n) {
        return;
    }
    buf[0] = 0;
    if (!s_playing || !s_bt_codec[0]) {
        return;
    }
    if (s_bt_hz >= 8000) {
        int khz10 = (s_bt_hz + 50) / 100;
        if (khz10 % 10 == 0) {
            snprintf(buf, n, compact ? TR("%s %dкГц", "%s %dkHz") : TR("%s %d кГц", "%s %d kHz"), s_bt_codec, khz10 / 10);
        } else {
            snprintf(buf, n, compact ? TR("%s %d.%dкГц", "%s %d.%dkHz") : TR("%s %d.%d кГц", "%s %d.%d kHz"), s_bt_codec, khz10 / 10, khz10 % 10);
        }
    } else {
        snprintf(buf, n, "%s", s_bt_codec);
    }
}
