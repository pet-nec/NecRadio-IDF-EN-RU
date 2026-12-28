#pragma once

/* JC3248W535 wiring. The panel, touch, SD slot, backlight and the onboard speaker are
   fixed. The pins on the headers (encoder, external DAC, FM, BT UART, buttons, IR) are
   defaults: the flasher may override them in kit_config.h, and kit_runtime.h reads them
   from g_kit at run time.
   NS4168 speaker: BCLK 42, LRC 2, DOUT 41.
   External DAC: BCLK 9, DOUT 14, LRC 46. GPIO46 is a normal output on the S3 (input-only
   is the ESP32-S2 / classic ESP32); it is a strapping pin, so nothing may pull it high
   at reset - a DAC input does not. board_init() checks the pad drives 1 and 0.
   Shared with the Bluetooth companion (its D26, D25, D22). Main frees these
   while Bluetooth is on. Companion stays Hi-Z while the main board plays.
   17 TX, 18 RX: UART to the companion.
   5, 6, 7: encoder.
   15 SDA, 16 SCL: FM module. */
#define BOARD_NAME "JC3248W535EN"

#define I2S_HAS_INTERNAL
#define I2S_BCLK_INT  42
#define I2S_LRC_INT    2
#define I2S_DOUT_INT  41
#ifndef I2S_BCLK_EXT
#define I2S_BCLK_EXT   9
#endif
#ifndef I2S_LRC_EXT
#define I2S_LRC_EXT   46
#endif
#ifndef I2S_DOUT_EXT
#define I2S_DOUT_EXT  14
#endif
#define I2S_BCLK  I2S_BCLK_INT
#define I2S_LRC   I2S_LRC_INT
#define I2S_DOUT  I2S_DOUT_INT

#ifndef ENC_A
#define ENC_A    5
#endif
#ifndef ENC_B
#define ENC_B    6
#endif
#ifndef ENC_BTN
#define ENC_BTN  7
#endif

#define LCD_QSPI_CS   45
#define LCD_QSPI_CLK  47
#define LCD_QSPI_D0   21
#define LCD_QSPI_D1   48
#define LCD_QSPI_D2   40
#define LCD_QSPI_D3   39
#define LCD_RST       -1
#define LCD_NATIVE_W  320
#define LCD_NATIVE_H  480
#define GFX_ROTATION  3
#define TFT_W         480
#define TFT_H         320

#define TOUCH_SDA  4
#define TOUCH_SCL  8
#define TOUCH_INT  3
#define TOUCH_RST  -1
#define AXS_ADDR   0x3B

#define SD_CS    10
#define SD_MOSI  11
#define SD_MISO  13
#define SD_SCK   12

#define BL_PIN 1
/* above hearing: 5 kHz backlight current pulses reached the amplifier as a whine */
#define BL_LEDC_FREQ 25000
#define BL_LEDC_RES 8

#ifndef FM_SDA
#define FM_SDA 15
#endif
#ifndef FM_SCL
#define FM_SCL 16
#endif

#ifndef BT_UART_TX
#define BT_UART_TX 17
#endif
#ifndef BT_UART_RX
#define BT_UART_RX 18
#endif
#define BT_UART_NUM 1
#define BT_UART_BAUD 115200
