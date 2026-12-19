/* Kit configuration: build values (flasher) vs. the copy kept in NVS. See kit_cfg.h. */
#define KIT_CFG_IMPL 1
#include "board.h"
#include "kit_cfg.h"
#include "ui.h"  /* UI_RC_ names used by HW_BTNn_ACT in kit_config.h */

#include "esp_log.h"
#include "nvs.h"
#include "sdkconfig.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#if CONFIG_ESP_CONSOLE_NONE
#include "driver/usb_serial_jtag.h"
#endif

static const char *TAG = "kit";

#ifndef KIT_UNIVERSAL
#define KIT_UNIVERSAL 0
#endif
#ifndef KIT_EXT_DAC
#define KIT_EXT_DAC 1
#endif
#ifndef KIT_ENCODER
#define KIT_ENCODER 1
#endif
#ifndef KIT_INVERT
#define KIT_INVERT 0
#endif
#ifndef KIT_FM_I2S
#define KIT_FM_I2S 0
#endif
#ifndef NR_LANG_EN
#define NR_LANG_EN 0
#endif
#ifndef USB_HOST_ENABLED
#define USB_HOST_ENABLED 1
#endif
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
#ifndef FM_I2S_DIN
#define FM_I2S_DIN -1
#endif

#if defined(NEC_BOARD_JC3248)
#define KIT_BOARD_ID KIT_BOARD_JC3248
#elif defined(NEC_BOARD_S3DEVKIT)
#define KIT_BOARD_ID KIT_BOARD_DEVKIT
#else
#define KIT_BOARD_ID KIT_BOARD_CUSTOM
#endif

#if defined(DISP_AXS15231B_QSPI)
#define KIT_DISP_BUILD KDISP_AXS15231B
#elif defined(DISP_ILI9341)
#define KIT_DISP_BUILD KDISP_ILI9341
#elif defined(DISP_ILI9342)
#define KIT_DISP_BUILD KDISP_ILI9342
#elif defined(DISP_ST7789_240x320)
#define KIT_DISP_BUILD KDISP_ST7789_240x320
#elif defined(DISP_ST7789_240x240)
#define KIT_DISP_BUILD KDISP_ST7789_240x240
#elif defined(DISP_ST7735)
#define KIT_DISP_BUILD KDISP_ST7735
#elif defined(DISP_ST7796)
#define KIT_DISP_BUILD KDISP_ST7796
#elif defined(DISP_ILI9488)
#define KIT_DISP_BUILD KDISP_ILI9488
#elif defined(DISP_ILI9486)
#define KIT_DISP_BUILD KDISP_ILI9486
#elif defined(DISP_GC9A01)
#define KIT_DISP_BUILD KDISP_GC9A01
#else
#define KIT_DISP_BUILD KDISP_NONE
#endif

#if defined(BT_ENABLED)
#define KIT_BT_BUILD 1
#else
#define KIT_BT_BUILD 0
#endif
#if defined(FM_ENABLED)
#define KIT_FM_BUILD 1
#else
#define KIT_FM_BUILD 0
#endif
#if defined(IR_ENABLED)
#define KIT_IR_BUILD 1
#else
#define KIT_IR_BUILD 0
#endif

static const kit_cfg_t s_build = {
    .disp = KIT_DISP_BUILD,
#if defined(NEC_BOARD_S3DEVKIT)
    .tft_dc = TFT_DC,
    .tft_cs = TFT_CS,
    .tft_rst = TFT_RST,
    .tft_mosi = TFT_MOSI,
    .tft_sck = TFT_SCK,
    .tft_miso = TFT_MISO,
    .bl = BL_PIN,
    .enc_a = ENC_A,
    .enc_b = ENC_B,
    .enc_btn = ENC_BTN,
    .i2s_bclk = I2S_BCLK_INT,
    .i2s_lrc = I2S_LRC_INT,
    .i2s_dout = I2S_DOUT_INT,
    .fm_sda = FM_SDA,
    .fm_scl = FM_SCL,
    .bt_tx = BT_UART_TX,
    .bt_rx = BT_UART_RX,
    .t_cs = T_CS,
    .t_irq = T_IRQ,
    .sd_cs = SD_CS,
    .sd_sck = SD_SCK,
    .sd_mosi = SD_MOSI,
    .sd_miso = SD_MISO,
#elif defined(NEC_BOARD_JC3248)
    /* panel, touch, SD and speaker are on the board; the header pins can move.
     * i2s_* hold the EXTERNAL DAC pins here (the speaker pins are fixed). */
    .tft_dc = -1, .tft_cs = -1, .tft_rst = -1, .tft_mosi = -1, .tft_sck = -1, .tft_miso = -1,
    .bl = -1,
    .enc_a = ENC_A,
    .enc_b = ENC_B,
    .enc_btn = ENC_BTN,
    .i2s_bclk = I2S_BCLK_EXT,
    .i2s_lrc = I2S_LRC_EXT,
    .i2s_dout = I2S_DOUT_EXT,
    .fm_sda = FM_SDA,
    .fm_scl = FM_SCL,
    .bt_tx = BT_UART_TX,
    .bt_rx = BT_UART_RX,
    .t_cs = -1, .t_irq = -1, .sd_cs = -1, .sd_sck = -1, .sd_mosi = -1, .sd_miso = -1,
#else
    .tft_dc = -1, .tft_cs = -1, .tft_rst = -1, .tft_mosi = -1, .tft_sck = -1, .tft_miso = -1,
    .bl = -1, .enc_a = -1, .enc_b = -1, .enc_btn = -1, .i2s_bclk = -1, .i2s_lrc = -1,
    .i2s_dout = -1, .fm_sda = -1, .fm_scl = -1, .bt_tx = -1, .bt_rx = -1, .t_cs = -1,
    .t_irq = -1, .sd_cs = -1, .sd_sck = -1, .sd_mosi = -1, .sd_miso = -1,
#endif
    .fm_i2s_din = FM_I2S_DIN,
    .hw_btn = {HW_BTN1, HW_BTN2, HW_BTN3},
    .hw_btn_act = {HW_BTN1_ACT, HW_BTN2_ACT, HW_BTN3_ACT},
    .hw_btn_count = HW_BTN_COUNT,
    .ir_pin = IR_PIN,
    .ext_dac = KIT_EXT_DAC ? 1 : 0,
    .encoder = KIT_ENCODER ? 1 : 0,
    .touch = KIT_TOUCH ? 1 : 0,
    .lang_en = NR_LANG_EN ? 1 : 0,
    .fm_i2s = KIT_FM_I2S ? 1 : 0,
    .invert = KIT_INVERT ? 1 : 0,
    .usb_host = USB_HOST_ENABLED ? 1 : 0,
    .ir = KIT_IR_BUILD,
    .bt = KIT_BT_BUILD,
    .fm = KIT_FM_BUILD,
};

/* board_panel.h as a table, indexed by KDISP_ */
static const kit_panel_t s_panels[KDISP_COUNT] = {
    [KDISP_NONE] = {320, 240, 320, 240, 0, 0xE8, 0, 0, 0, 40000000, "none"},
    [KDISP_ILI9341] = {320, 240, 320, 240, 0, 0xE8, 0, 0, 0, 40000000, "ILI9341"},
    [KDISP_ILI9342] = {320, 240, 320, 240, 0, 0xC8, 1, 0, 0, 40000000, "ILI9342"},
    [KDISP_ST7789_240x320] = {240, 320, 320, 240, 1, 0x60, 1, 3, 0, 40000000, "ST7789 240x320"},
    [KDISP_ST7789_240x240] = {240, 240, 240, 240, 0, 0x00, 1, 3, 0, 40000000, "ST7789 240x240"},
    [KDISP_ST7735] = {128, 160, 160, 128, 1, 0xA8, 0, 0, 0, 26000000, "ST7735"},
    [KDISP_ST7796] = {320, 480, 480, 320, 1, 0x68, 0, 3, 0, 40000000, "ST7796"},
    [KDISP_ILI9488] = {320, 480, 480, 320, 1, 0x28, 0, 0, 1, 27000000, "ILI9488"},
    [KDISP_ILI9486] = {320, 480, 480, 320, 1, 0x28, 0, 0, 0, 20000000, "ILI9486"},
    [KDISP_GC9A01] = {240, 240, 240, 240, 0, 0x08, 1, 0, 0, 40000000, "GC9A01"},
    [KDISP_AXS15231B] = {320, 480, 480, 320, 3, 0x00, 0, 0, 0, 40000000, "AXS15231B"},
};

kit_cfg_t g_kit;  /* filled by kit_cfg_load() */
kit_panel_t g_panel;
static int s_from_nvs;

typedef struct {
    uint32_t magic;
    uint8_t ver;
    uint8_t board;
    uint16_t size;
    kit_cfg_t cfg;
} kit_blob_t;

#define KIT_MAGIC 0x434B524EUL /* "NRKC" */
#define KIT_NS "kit"
#define KIT_KEY "cfg"

int kit_cfg_universal(void)
{
    return KIT_UNIVERSAL;
}

int kit_cfg_from_nvs(void)
{
    return s_from_nvs;
}

static int read_nvs(kit_cfg_t *out)
{
    nvs_handle_t h;
    if (nvs_open(KIT_NS, NVS_READONLY, &h) != ESP_OK) {
        return 0;
    }
    kit_blob_t b;
    memset(&b, 0, sizeof(b));
    size_t n = sizeof(b);
    esp_err_t err = nvs_get_blob(h, KIT_KEY, &b, &n);
    nvs_close(h);
    if (err != ESP_OK || n < offsetof(kit_blob_t, cfg) || b.magic != KIT_MAGIC) {
        return 0;
    }
    if (b.board != KIT_BOARD_ID) {
        ESP_LOGE(TAG, "NVS kit is for board %u, this firmware is for board %u: ignored",
                 b.board, KIT_BOARD_ID);
        return 0;
    }
    /* an older, shorter record: its part over the build values */
    *out = s_build;
    size_t have = n - offsetof(kit_blob_t, cfg);
    if (have > b.size) {
        have = b.size;
    }
    if (have > sizeof(kit_cfg_t)) {
        have = sizeof(kit_cfg_t);
    }
    memcpy(out, &b.cfg, have);
    return 1;
}

static void write_nvs(const kit_cfg_t *c)
{
    nvs_handle_t h;
    if (nvs_open(KIT_NS, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGW(TAG, "NVS open failed");
        return;
    }
    kit_blob_t b;
    memset(&b, 0, sizeof(b));
    b.magic = KIT_MAGIC;
    b.ver = 1;
    b.board = KIT_BOARD_ID;
    b.size = sizeof(kit_cfg_t);
    b.cfg = *c;
    if (nvs_set_blob(h, KIT_KEY, &b, sizeof(b)) == ESP_OK && nvs_commit(h) == ESP_OK) {
        ESP_LOGI(TAG, "kit saved to NVS");
    } else {
        ESP_LOGW(TAG, "kit not saved to NVS");
    }
    nvs_close(h);
}

#if CONFIG_ESP_CONSOLE_NONE
/* Universal images are built without a console (the USB port may be a flash-drive host
 * on some kits). On kits where USB stays the PC port, send the log there at run time. */
static vprintf_like_t s_prev_vprintf;

static int usj_vprintf(const char *fmt, va_list ap)
{
    char buf[256];
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    if (n > (int)sizeof(buf) - 1) {
        n = (int)sizeof(buf) - 1;
    }
    if (n > 0) {
        usb_serial_jtag_write_bytes(buf, (size_t)n, 0);
    }
    return n;
}

static void usj_log_start(void)
{
    usb_serial_jtag_driver_config_t c = {
        .tx_buffer_size = 4096,
        .rx_buffer_size = 256,
    };
    if (usb_serial_jtag_driver_install(&c) == ESP_OK) {
        s_prev_vprintf = esp_log_set_vprintf(usj_vprintf);
        (void)s_prev_vprintf;
    }
}
#endif

void kit_cfg_load(void)
{
    g_kit = s_build;
    kit_cfg_t nv;
    int have = read_nvs(&nv);
    if (KIT_UNIVERSAL) {
        if (have) {
            g_kit = nv;
            s_from_nvs = 1;
        } else {
            ESP_LOGW(TAG, "universal image, no kit in NVS: using the build values");
        }
    } else {
        g_kit = s_build;
        if (!have || memcmp(&nv, &s_build, sizeof(kit_cfg_t)) != 0) {
            write_nvs(&s_build);
        }
    }
#if defined(NEC_BOARD_JC3248)
    g_kit.disp = KDISP_AXS15231B;  /* the panel is part of the board */
    /* Kits saved before JC3248 pins could move have -1 there: board defaults. */
    int8_t *pin[] = {&g_kit.enc_a, &g_kit.enc_b, &g_kit.enc_btn, &g_kit.i2s_bclk, &g_kit.i2s_lrc,
                     &g_kit.i2s_dout, &g_kit.fm_sda, &g_kit.fm_scl, &g_kit.bt_tx, &g_kit.bt_rx};
    const int8_t def[] = {s_build.enc_a, s_build.enc_b, s_build.enc_btn, s_build.i2s_bclk,
                          s_build.i2s_lrc, s_build.i2s_dout, s_build.fm_sda, s_build.fm_scl,
                          s_build.bt_tx, s_build.bt_rx};
    for (size_t i = 0; i < sizeof(def); i++) {
        if (*pin[i] < 0 || *pin[i] > 48) {
            *pin[i] = def[i];
        }
    }
#else
    if (g_kit.disp == KDISP_AXS15231B || g_kit.disp >= KDISP_COUNT) {
        g_kit.disp = KIT_DISP_BUILD;
    }
#endif
    if (g_kit.hw_btn_count > 3) {
        g_kit.hw_btn_count = 3;
    }
    g_panel = s_panels[g_kit.disp];
#if CONFIG_ESP_CONSOLE_NONE
    if (!g_kit.usb_host) {
        usj_log_start();
    }
#endif
    ESP_LOGI(TAG, "%s kit (%s): panel %s %dx%d, lang %s, DAC %d, enc %d, touch %d, FM %d%s, BT %d, "
             "IR %d, btns %d, USB host %d",
             KIT_UNIVERSAL ? "universal" : "full", s_from_nvs ? "NVS" : "build", g_panel.name,
             g_panel.tft_w, g_panel.tft_h, g_kit.lang_en ? "en" : "ru", g_kit.ext_dac, g_kit.encoder,
             g_kit.touch, g_kit.fm, g_kit.fm_i2s ? " I2S" : "", g_kit.bt, g_kit.ir,
             g_kit.hw_btn_count, g_kit.usb_host);
}
