/* Extra buttons (to GND) and an NEC IR remote (VS1838 & co.), both optional:
 * the flasher writes HW_BTN_COUNT / HW_BTNn / HW_BTNn_ACT / IR_ENABLED / IR_PIN into
 * kit_config.h. Every key becomes a ui_remote() action, handled in the UI task like the
 * encoder, so it works the same in radio, SD, FM, BT and DLNA. */
#include "hwextra.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"
#include "ui.h"

#define IR_MAP_MAX 32

typedef struct {
    uint16_t addr;
    uint8_t cmd;
    char act[24];
} ir_bind_t;

static ir_bind_t s_map[IR_MAP_MAX];
static int s_n;
static bool s_learn;
static uint16_t s_last_addr;
static uint8_t s_last_cmd;
static bool s_last_ok;
static bool s_defaults = true;
/* receiver diagnostics for /api/ir: frames seen at all, and the shape of the last one */
static uint32_t s_rx_frames;
static uint32_t s_rx_last_n;
static uint32_t s_rx_d[4];
static int s_rx_lvl0 = -1;
static int s_rx_last_r = -1;
static char s_last_act[24];

static void ir_persist(void)
{
    nvs_handle_t h;
    if (nvs_open("irmap", NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_u8(h, "n", (uint8_t)s_n);
    for (int i = 0; i < IR_MAP_MAX; i++) {
        char k[8];
        snprintf(k, sizeof(k), "m%d", i);
        if (i < s_n) {
            char v[40];
            snprintf(v, sizeof(v), "%u,%u,%s", (unsigned)s_map[i].addr, (unsigned)s_map[i].cmd,
                     s_map[i].act);
            nvs_set_str(h, k, v);
        } else {
            nvs_erase_key(h, k);
        }
    }
    nvs_commit(h);
    nvs_close(h);
}

static void ir_load(void)
{
    s_n = 0;
    s_defaults = true;
    nvs_handle_t h;
    if (nvs_open("irmap", NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    uint8_t n = 0;
    nvs_get_u8(h, "n", &n);
    if (n > IR_MAP_MAX) {
        n = IR_MAP_MAX;
    }
    for (int i = 0; i < n; i++) {
        char k[8], v[40];
        size_t len = sizeof(v);
        snprintf(k, sizeof(k), "m%d", i);
        if (nvs_get_str(h, k, v, &len) != ESP_OK || !v[0]) {
            continue;
        }
        char *c1 = strchr(v, ',');
        if (!c1) {
            continue;
        }
        char *c2 = strchr(c1 + 1, ',');
        if (!c2) {
            continue;
        }
        *c1 = 0;
        *c2 = 0;
        s_map[s_n].addr = (uint16_t)atoi(v);
        s_map[s_n].cmd = (uint8_t)atoi(c1 + 1);
        strlcpy(s_map[s_n].act, c2 + 1, sizeof(s_map[s_n].act));
        s_n++;
    }
    nvs_close(h);
    s_defaults = (s_n == 0);
}

bool ir_set_learn(bool on)
{
    s_learn = on;
    if (on) {
        s_last_ok = false;
    }
    return true;
}

bool ir_bind(uint16_t addr, uint8_t cmd, const char *act)
{
    if (!act || !act[0] || strlen(act) >= sizeof(s_map[0].act)) {
        return false;
    }
    for (int i = 0; i < s_n; i++) {
        if (s_map[i].addr == addr && s_map[i].cmd == cmd) {
            strlcpy(s_map[i].act, act, sizeof(s_map[i].act));
            ir_persist();
            s_defaults = false;
            return true;
        }
    }
    if (s_n >= IR_MAP_MAX) {
        return false;
    }
    s_map[s_n].addr = addr;
    s_map[s_n].cmd = cmd;
    strlcpy(s_map[s_n].act, act, sizeof(s_map[s_n].act));
    s_n++;
    ir_persist();
    s_defaults = false;
    return true;
}

bool ir_delete(int idx)
{
    if (idx < 0 || idx >= s_n) {
        return false;
    }
    for (int i = idx; i < s_n - 1; i++) {
        s_map[i] = s_map[i + 1];
    }
    s_n--;
    ir_persist();
    s_defaults = (s_n == 0);
    return true;
}

static const char *builtin_act(uint8_t cmd)
{
    switch (cmd) {
    case 0x18:
    case 0x15:
    case 0x09:
        return "volup";
    case 0x52:
    case 0x19:
    case 0x07:
        return "voldown";
    case 0x08:
    case 0x44:
    case 0x43:
        return "prev";
    case 0x5A:
    case 0x5E:
    case 0x0D:
        return "next";
    case 0x1C:
    case 0x46:
    case 0x16:
    case 0x40:
        return "playpause";
    default:
        return NULL;
    }
}

static const char *lookup_act(uint16_t addr, uint8_t cmd)
{
    for (int i = 0; i < s_n; i++) {
        if (s_map[i].addr == addr && s_map[i].cmd == cmd) {
            return s_map[i].act;
        }
    }
    if (s_defaults) {
        return builtin_act(cmd);
    }
    return NULL;
}

static bool act_repeats_name(const char *a)
{
    return a && (!strcmp(a, "volup") || !strcmp(a, "voldown") || !strcmp(a, "brightup") ||
                 !strcmp(a, "brightdown") || !strcmp(a, "enc_left") || !strcmp(a, "enc_right"));
}

int ir_status_json(char *buf, int n)
{
    if (!buf || n < 64) {
        return 0;
    }
    int pin = -1;
    bool hw = false;
    if (KIT_IR) {
        pin = IR_PIN;
        hw = (IR_PIN >= 0);
    }
    int w = snprintf(buf, n,
                     "{\"hw\":%s,\"pin\":%d,\"learn\":%s,\"lastOk\":%s,\"lastAddr\":%u,\"lastCmd\":%u,"
                     "\"rxFrames\":%u,\"rxSymbols\":%u,\"rxLevel0\":%d,\"rxDecode\":%d,\"rxUs\":[%u,%u,%u,%u],\"maps\":[",
                     hw ? "true" : "false", pin, s_learn ? "true" : "false",
                     s_last_ok ? "true" : "false", (unsigned)s_last_addr, (unsigned)s_last_cmd,
                     (unsigned)s_rx_frames, (unsigned)s_rx_last_n, s_rx_lvl0, s_rx_last_r,
                     (unsigned)s_rx_d[0], (unsigned)s_rx_d[1], (unsigned)s_rx_d[2], (unsigned)s_rx_d[3]);
    for (int i = 0; i < s_n && w > 0 && w < n - 80; i++) {
        w += snprintf(buf + w, n - w, "%s{\"i\":%d,\"addr\":%u,\"cmd\":%u,\"act\":\"%s\"}", i ? "," : "",
                      i, (unsigned)s_map[i].addr, (unsigned)s_map[i].cmd, s_map[i].act);
    }
    if (w > 0 && w < n - 2) {
        w += snprintf(buf + w, n - w, "]}");
    }
    return w;
}

#include "driver/rmt_rx.h"

static const char *TAG = "hwextra";

#ifndef HW_BTN_COUNT
#define HW_BTN_COUNT 0
#endif
#ifndef HW_BTN1
#define HW_BTN1 -1
#endif
#ifndef HW_BTN2
#define HW_BTN2 -1
#endif
#ifndef HW_BTN3
#define HW_BTN3 -1
#endif
#ifndef HW_BTN1_ACT
#define HW_BTN1_ACT UI_RC_PREV
#endif
#ifndef HW_BTN2_ACT
#define HW_BTN2_ACT UI_RC_PLAYPAUSE
#endif
#ifndef HW_BTN3_ACT
#define HW_BTN3_ACT UI_RC_NEXT
#endif
#ifndef IR_PIN
#define IR_PIN -1
#endif

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static bool act_repeats(int a)
{
    return a == UI_RC_VOLUP || a == UI_RC_VOLDOWN || a == UI_RC_ENC_LEFT || a == UI_RC_ENC_RIGHT ||
           a == UI_RC_BRIGHTUP || a == UI_RC_BRIGHTDOWN;
}

/* ------------------------------------------------------------------ buttons */

#define BTN_N (HW_BTN_COUNT > 3 ? 3 : HW_BTN_COUNT)

typedef struct {
    int pin;
    int act;
    bool down;       /* debounced state */
    int stable_ms;   /* how long the raw level differs from the debounced one */
    bool long_done;
    int64_t t_down;
    int64_t t_rep;
} btn_t;

static btn_t s_btn[3];

static void buttons_init(void)
{
    s_btn[0].pin = HW_BTN1;
    s_btn[0].act = HW_BTN1_ACT;
    s_btn[1].pin = HW_BTN2;
    s_btn[1].act = HW_BTN2_ACT;
    s_btn[2].pin = HW_BTN3;
    s_btn[2].act = HW_BTN3_ACT;
    for (int i = 0; i < BTN_N; i++) {
        if (s_btn[i].pin < 0) {
            continue;
        }
        gpio_config_t c = {
            .pin_bit_mask = 1ULL << s_btn[i].pin,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_ENABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        if (gpio_config(&c) != ESP_OK) {
            ESP_LOGW(TAG, "button %d: GPIO%d not usable", i + 1, s_btn[i].pin);
            s_btn[i].pin = -1;
        }
    }
    if (BTN_N > 0) {
        ESP_LOGI(TAG, "buttons %d: GPIO %d/%d/%d", BTN_N, s_btn[0].pin, s_btn[1].pin, s_btn[2].pin);
    }
}

#define POLL_MS 10
#define DEBOUNCE_MS 30

static void buttons_poll(void)
{
    int64_t now = now_ms();
    for (int i = 0; i < BTN_N; i++) {
        btn_t *b = &s_btn[i];
        if (b->pin < 0) {
            continue;
        }
        bool raw = gpio_get_level(b->pin) == 0;
        if (raw != b->down) {
            b->stable_ms += POLL_MS;
            if (b->stable_ms < DEBOUNCE_MS) {
                continue;
            }
            b->stable_ms = 0;
            b->down = raw;
            if (raw) {  /* pressed */
                b->t_down = now;
                b->t_rep = now;
                b->long_done = false;
                if (b->act != UI_RC_ENC_CLICK) {
                    ui_remote(b->act);
                }
            } else if (b->act == UI_RC_ENC_CLICK && !b->long_done) {
                ui_remote(UI_RC_ENC_CLICK);  /* released before the long press */
            }
            continue;
        }
        b->stable_ms = 0;
        if (!b->down) {
            continue;
        }
        if (b->act == UI_RC_ENC_CLICK && !b->long_done && now - b->t_down > 700) {
            b->long_done = true;
            ui_remote(UI_RC_MENU);  /* like holding the encoder */
        }
        if (act_repeats(b->act) && now - b->t_down > 400 && now - b->t_rep > 120) {
            b->t_rep = now;
            ui_remote(b->act);
        }
    }
}

/* ------------------------------------------------------------------ IR (NEC over RMT) */


#define IR_SYMBOLS 64
static rmt_channel_handle_t s_rx;
static rmt_symbol_word_t s_ir_buf[IR_SYMBOLS];
static QueueHandle_t s_ir_q;
static const rmt_receive_config_t s_rx_cfg = {
    .signal_range_min_ns = 1250,       /* shorter pulses are noise */
    .signal_range_max_ns = 12000000,   /* 12 ms of silence ends a frame */
};

static bool IRAM_ATTR ir_done_isr(rmt_channel_handle_t ch, const rmt_rx_done_event_data_t *ed, void *ctx)
{
    (void)ch;
    (void)ctx;
    BaseType_t woke = pdFALSE;
    size_t n = ed->num_symbols;
    xQueueSendFromISR(s_ir_q, &n, &woke);
    return woke == pdTRUE;
}

static bool near(uint32_t v, uint32_t want)
{
    uint32_t tol = want * 30 / 100;
    return v + tol >= want && v <= want + tol;
}

/* NEC frame: 9 ms mark + 4.5 ms space, 32 bits LSB first (mark 560, space 560 = 0 /
 * 1690 = 1). Repeat: 9 ms mark + 2.25 ms space. Returns 1 = frame, 2 = repeat, 0 = other. */
static int nec_decode(const rmt_symbol_word_t *s, size_t n, uint16_t *addr, uint8_t *cmd)
{
    if (n < 2 || !near(s[0].duration0, 9000)) {
        return 0;
    }
    if (near(s[0].duration1, 2250)) {
        return 2;
    }
    if (!near(s[0].duration1, 4500) || n < 33) {
        return 0;
    }
    uint32_t v = 0;
    for (int i = 0; i < 32; i++) {
        const rmt_symbol_word_t *b = &s[1 + i];
        if (!near(b->duration0, 560)) {
            return 0;
        }
        if (near(b->duration1, 1690)) {
            v |= 1UL << i;
        } else if (!near(b->duration1, 560)) {
            return 0;
        }
    }
    uint8_t a0 = v & 0xFF, a1 = (v >> 8) & 0xFF, c0 = (v >> 16) & 0xFF, c1 = (v >> 24) & 0xFF;
    if ((uint8_t)(c0 ^ c1) != 0xFF) {
        return 0;
    }
    *addr = (uint8_t)(a0 ^ a1) == 0xFF ? a0 : (uint16_t)(a0 | (a1 << 8));  /* extended NEC */
    *cmd = c0;
    return 1;
}

static bool ir_init(void)
{
    if (!KIT_IR || IR_PIN < 0) {
        return false;
    }
    s_ir_q = xQueueCreate(4, sizeof(size_t));
    rmt_rx_channel_config_t cfg = {
        .gpio_num = IR_PIN,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 1000000,  /* 1 tick = 1 us */
        .mem_block_symbols = 48,   /* one S3 RX block; an NEC frame is 34 symbols */
    };
    esp_err_t e = s_ir_q ? rmt_new_rx_channel(&cfg, &s_rx) : ESP_ERR_NO_MEM;
    if (e == ESP_OK) {
        gpio_set_pull_mode(IR_PIN, GPIO_PULLUP_ONLY);  /* VS1838 output idles high */
        rmt_rx_event_callbacks_t cbs = {.on_recv_done = ir_done_isr};
        e = rmt_rx_register_event_callbacks(s_rx, &cbs, NULL);
    }
    if (e == ESP_OK) {
        e = rmt_enable(s_rx);
    }
    if (e == ESP_OK) {
        e = rmt_receive(s_rx, s_ir_buf, sizeof(s_ir_buf), &s_rx_cfg);
    }
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "IR on GPIO%d failed: %s", IR_PIN, esp_err_to_name(e));
        return false;
    }
    ESP_LOGI(TAG, "IR remote (NEC) on GPIO%d", IR_PIN);
    return true;
}

static void ir_poll(void)
{
    static int64_t last_at;
    size_t n;
    if (!s_rx || xQueueReceive(s_ir_q, &n, 0) != pdTRUE) {
        return;
    }
    uint16_t addr = 0;
    uint8_t cmd = 0;
    int r = nec_decode(s_ir_buf, n, &addr, &cmd);
    s_rx_frames++;
    s_rx_last_n = (uint32_t)n;
    s_rx_last_r = r;
    if (n > 0) {
        s_rx_lvl0 = s_ir_buf[0].level0;
        s_rx_d[0] = s_ir_buf[0].duration0;
        s_rx_d[1] = s_ir_buf[0].duration1;
        s_rx_d[2] = n > 1 ? s_ir_buf[1].duration0 : 0;
        s_rx_d[3] = n > 1 ? s_ir_buf[1].duration1 : 0;
    }
    ESP_LOGI(TAG, "IR rx %u symbols, first %u/%u us -> %s", (unsigned)n, (unsigned)s_rx_d[0],
             (unsigned)s_rx_d[1], r == 1 ? "NEC" : (r == 2 ? "repeat" : "not NEC"));
    /* re-arm right away; the next frame comes >= 40 ms later and we decoded already */
    rmt_receive(s_rx, s_ir_buf, sizeof(s_ir_buf), &s_rx_cfg);
    int64_t now = now_ms();
    if (r == 1) {
        s_last_addr = addr;
        s_last_cmd = cmd;
        s_last_ok = true;
        if (s_learn) {
            ESP_LOGI(TAG, "IR learn addr=0x%X cmd=0x%02X", addr, cmd);
            s_last_act[0] = 0;
            return;
        }
        const char *act = lookup_act(addr, cmd);
        ESP_LOGI(TAG, "IR addr=0x%X cmd=0x%02X%s", addr, cmd, act ? "" : " (not bound)");
        if (act) {
            strlcpy(s_last_act, act, sizeof(s_last_act));
            last_at = now;
            ui_ir_act(act);
        } else {
            s_last_act[0] = 0;
        }
    } else if (r == 2) {
        if (s_learn) {
            return;
        }
        if (s_last_act[0] && act_repeats_name(s_last_act) && now - last_at < 250) {
            last_at = now;
            ui_ir_act(s_last_act);
        } else {
            s_last_act[0] = 0;
        }
    }
}


/* ------------------------------------------------------------------ task */

static void hwextra_task(void *arg)
{
    (void)arg;
    for (;;) {
        buttons_poll();
        ir_poll();
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }
}

void hwextra_start(void)
{
    ir_load();
    buttons_init();
    bool ir = ir_init();
    if (BTN_N <= 0 && !ir) {
        return;  /* nothing fitted: no task */
    }
    /* small task, internal stack (only posts to the UI queue); allocated only when
     * buttons or IR are fitted: internal RAM is what WiFi needs at start */
    if (xTaskCreatePinnedToCore(hwextra_task, "hwextra", 3072, NULL, 4, NULL, 1) != pdPASS) {
        ESP_LOGE(TAG, "no RAM for the buttons/IR task");
    }
}
