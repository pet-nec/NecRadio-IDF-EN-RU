#pragma once
/* Included at the end of board_select.h. The flasher's build values (kit_config.h, the
 * DISP_ line, board defaults) become run-time values from g_kit / g_panel, loaded by
 * kit_cfg_load() (NVS on universal update images). See kit_cfg.h.
 * Only kit_cfg.c (KIT_CFG_IMPL) keeps the build values.
 *
 * These names are C expressions now: never test them with #if. */
#include "kit_cfg.h"

#ifndef KIT_CFG_IMPL

/* ---- both boards: fitted parts, language, extra buttons, IR ---- */
#undef KIT_EXT_DAC
#define KIT_EXT_DAC ((int)g_kit.ext_dac)
#undef KIT_ENCODER
#define KIT_ENCODER ((int)g_kit.encoder)
#undef KIT_TOUCH
#define KIT_TOUCH ((int)g_kit.touch)
#undef KIT_INVERT
#define KIT_INVERT ((int)g_kit.invert)
#undef KIT_FM_I2S
#define KIT_FM_I2S ((int)g_kit.fm_i2s)
#undef NR_LANG_EN
#define NR_LANG_EN ((int)g_kit.lang_en)
#undef USB_HOST_ENABLED
#define USB_HOST_ENABLED ((int)g_kit.usb_host)
#undef HW_BTN_COUNT
#define HW_BTN_COUNT ((int)g_kit.hw_btn_count)
#undef HW_BTN1
#define HW_BTN1 ((int)g_kit.hw_btn[0])
#undef HW_BTN2
#define HW_BTN2 ((int)g_kit.hw_btn[1])
#undef HW_BTN3
#define HW_BTN3 ((int)g_kit.hw_btn[2])
#undef HW_BTN1_ACT
#define HW_BTN1_ACT ((int)g_kit.hw_btn_act[0])
#undef HW_BTN2_ACT
#define HW_BTN2_ACT ((int)g_kit.hw_btn_act[1])
#undef HW_BTN3_ACT
#define HW_BTN3_ACT ((int)g_kit.hw_btn_act[2])
#undef IR_PIN
#define IR_PIN ((int)g_kit.ir_pin)

/* former #ifdef switches: test these with if () */
#undef BT_ENABLED
#undef FM_ENABLED
#undef IR_ENABLED
#undef FM_I2S_OUT
#define KIT_BT ((int)g_kit.bt)
#define KIT_FM ((int)g_kit.fm)
#define KIT_IR ((int)g_kit.ir)
#define KIT_DISP ((int)g_kit.disp)
#define KIT_PANEL_18BIT ((int)g_panel.spi_18bit)
#undef PANEL_SPI_18BIT

#if defined(NEC_BOARD_S3DEVKIT)
/* RDA5807FP audio as I2S into the DAC */
#define KIT_FM_I2S_OUT (g_kit.fm_i2s && g_kit.fm_i2s_din >= 0)

/* ---- DevKit pins ---- */
#undef TFT_DC
#define TFT_DC ((int)g_kit.tft_dc)
#undef TFT_CS
#define TFT_CS ((int)g_kit.tft_cs)
#undef TFT_RST
#define TFT_RST ((int)g_kit.tft_rst)
#undef TFT_MOSI
#define TFT_MOSI ((int)g_kit.tft_mosi)
#undef TFT_SCK
#define TFT_SCK ((int)g_kit.tft_sck)
#undef TFT_MISO
#define TFT_MISO ((int)g_kit.tft_miso)
#undef BL_PIN
#define BL_PIN ((int)g_kit.bl)
#undef ENC_A
#define ENC_A ((int)g_kit.enc_a)
#undef ENC_B
#define ENC_B ((int)g_kit.enc_b)
#undef ENC_BTN
#define ENC_BTN ((int)g_kit.enc_btn)
#undef I2S_BCLK_INT
#define I2S_BCLK_INT ((int)g_kit.i2s_bclk)
#undef I2S_LRC_INT
#define I2S_LRC_INT ((int)g_kit.i2s_lrc)
#undef I2S_DOUT_INT
#define I2S_DOUT_INT ((int)g_kit.i2s_dout)
#undef FM_SDA
#define FM_SDA ((int)g_kit.fm_sda)
#undef FM_SCL
#define FM_SCL ((int)g_kit.fm_scl)
#undef FM_I2S_DIN
#define FM_I2S_DIN ((int)g_kit.fm_i2s_din)
#undef BT_UART_TX
#define BT_UART_TX ((int)g_kit.bt_tx)
#undef BT_UART_RX
#define BT_UART_RX ((int)g_kit.bt_rx)
#undef T_CS
#define T_CS ((int)g_kit.t_cs)
#undef T_IRQ
#define T_IRQ ((int)g_kit.t_irq)
#undef SD_CS
#define SD_CS ((int)g_kit.sd_cs)
#undef SD_SCK
#define SD_SCK ((int)g_kit.sd_sck)
#undef SD_MOSI
#define SD_MOSI ((int)g_kit.sd_mosi)
#undef SD_MISO
#define SD_MISO ((int)g_kit.sd_miso)

/* ---- DevKit panel: any of the SPI panels, picked at run time ---- */
#undef DISP_ILI9341
#undef DISP_ILI9342
#undef DISP_ST7789_240x320
#undef DISP_ST7789_240x240
#undef DISP_ST7735
#undef DISP_ST7796
#undef DISP_ILI9488
#undef DISP_ILI9486
#undef DISP_GC9A01
#ifndef PANEL_SPI
#define PANEL_SPI 1
#endif
#undef LCD_NATIVE_W
#define LCD_NATIVE_W ((int)g_panel.native_w)
#undef LCD_NATIVE_H
#define LCD_NATIVE_H ((int)g_panel.native_h)
#undef GFX_ROTATION
#define GFX_ROTATION ((int)g_panel.gfx_rotation)
#undef TFT_W
#define TFT_W ((int)g_panel.tft_w)
#undef TFT_H
#define TFT_H ((int)g_panel.tft_h)
#undef PANEL_NAME
#define PANEL_NAME (g_panel.name)
#undef PANEL_MADCTL
#define PANEL_MADCTL ((int)g_panel.madctl)
#undef PANEL_IPS
#define PANEL_IPS ((int)g_panel.ips)
#undef PANEL_SPI_MODE
#define PANEL_SPI_MODE ((int)g_panel.spi_mode)
#undef PANEL_SPI_HZ
#define PANEL_SPI_HZ ((int)g_panel.spi_hz)

#elif defined(NEC_BOARD_JC3248)
/* panel, touch, SD and speaker are fixed by the board; header pins come from g_kit
 * (i2s_* = the external DAC there, the speaker keeps I2S_*_INT) */
#define KIT_FM_I2S_OUT 0
#undef ENC_A
#define ENC_A ((int)g_kit.enc_a)
#undef ENC_B
#define ENC_B ((int)g_kit.enc_b)
#undef ENC_BTN
#define ENC_BTN ((int)g_kit.enc_btn)
#undef I2S_BCLK_EXT
#define I2S_BCLK_EXT ((int)g_kit.i2s_bclk)
#undef I2S_LRC_EXT
#define I2S_LRC_EXT ((int)g_kit.i2s_lrc)
#undef I2S_DOUT_EXT
#define I2S_DOUT_EXT ((int)g_kit.i2s_dout)
#undef FM_SDA
#define FM_SDA ((int)g_kit.fm_sda)
#undef FM_SCL
#define FM_SCL ((int)g_kit.fm_scl)
#undef BT_UART_TX
#define BT_UART_TX ((int)g_kit.bt_tx)
#undef BT_UART_RX
#define BT_UART_RX ((int)g_kit.bt_rx)
#ifndef FM_I2S_DIN
#define FM_I2S_DIN -1
#endif

#else /* custom: wiring and panel fixed by the board */
#define KIT_FM_I2S_OUT 0
#ifndef FM_I2S_DIN
#define FM_I2S_DIN -1
#endif
#endif

/* SD card slot (SD_CS >= 0) or USB flash-drive host: the SD-USB tab exists.
 * KIT_FM / KIT_BT / KIT_SD_USB decide which tabs the display and the web show. */
#define KIT_SD_USB ((SD_CS) >= 0 || USB_HOST_ENABLED)

#endif /* !KIT_CFG_IMPL */
