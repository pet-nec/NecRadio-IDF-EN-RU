#pragma once
/* Kit configuration at run time (pins, panel, fitted parts, language).
 *
 * The flasher writes kit_config.h / board_select.h. A full flash ("Прошить", merge-bin)
 * builds with KIT_UNIVERSAL 0: those values are the truth and are copied into NVS
 * (namespace "kit") on boot. The web update bin ("Собрать bin для обновления") builds
 * with KIT_UNIVERSAL 1: it ignores its own build values and takes the ones stored in
 * NVS by the last full flash, so one update bin fits every kit of the same board type
 * (JC3248 or DevKit) whatever its display and pins.
 *
 * Code reads the values through the usual macros (TFT_DC, KIT_TOUCH, TFT_W, ...):
 * kit_runtime.h turns them into g_kit fields. kit_cfg.c alone sees the build values. */
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* SPI panels of the DevKit (KDISP_AXS15231B = the JC3248 QSPI panel) */
enum {
    KDISP_NONE = 0,
    KDISP_ILI9341,
    KDISP_ILI9342,
    KDISP_ST7789_240x320,
    KDISP_ST7789_240x240,
    KDISP_ST7735,
    KDISP_ST7796,
    KDISP_ILI9488,
    KDISP_ILI9486,
    KDISP_GC9A01,
    KDISP_AXS15231B,
    KDISP_COUNT
};

#define KIT_BOARD_JC3248 1
#define KIT_BOARD_DEVKIT 2
#define KIT_BOARD_CUSTOM 3

typedef struct {
    uint8_t disp;  /* KDISP_ */
    int8_t tft_dc, tft_cs, tft_rst, tft_mosi, tft_sck, tft_miso, bl;
    int8_t enc_a, enc_b, enc_btn;
    int8_t i2s_bclk, i2s_lrc, i2s_dout;
    int8_t fm_sda, fm_scl, fm_i2s_din;
    int8_t bt_tx, bt_rx;
    int8_t hw_btn[3];
    uint8_t hw_btn_act[3];
    uint8_t hw_btn_count;
    int8_t ir_pin;
    int8_t t_cs, t_irq;
    int8_t sd_cs, sd_sck, sd_mosi, sd_miso;
    uint8_t ext_dac, encoder, touch, lang_en, fm_i2s, invert, usb_host, ir, bt, fm;
    uint8_t reserved[8];
} kit_cfg_t;

/* panel geometry and SPI timing (board_panel.h as a table) */
typedef struct {
    int16_t native_w, native_h, tft_w, tft_h;
    uint8_t gfx_rotation, madctl, ips, spi_mode, spi_18bit;
    int32_t spi_hz;
    const char *name;
} kit_panel_t;

extern kit_cfg_t g_kit;
extern kit_panel_t g_panel;

/* Call once right after nvs_flash_init(), before anything else touches hardware. */
void kit_cfg_load(void);
/* 1 = this firmware is a universal update image (takes the kit from NVS) */
int kit_cfg_universal(void);
/* 1 = the kit came from NVS, 0 = build values */
int kit_cfg_from_nvs(void);

#ifdef __cplusplus
}
#endif
