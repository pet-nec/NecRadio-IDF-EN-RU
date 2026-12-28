#pragma once

/* Own wiring. Pick one DISP_ in board_select.h, then set these pins.
   The defaults match the S3 DevKit map so the project still builds. */

#define BOARD_NAME "custom"

#define I2S_BCLK 41
#define I2S_LRC 42
#define I2S_DOUT 40
#define I2S_BCLK_INT I2S_BCLK
#define I2S_LRC_INT I2S_LRC
#define I2S_DOUT_INT I2S_DOUT
#define I2S_BCLK_EXT I2S_BCLK
#define I2S_LRC_EXT I2S_LRC
#define I2S_DOUT_EXT I2S_DOUT

#define ENC_A 4
#define ENC_B 5
#define ENC_BTN 6

#define TFT_DC 9
#define TFT_CS 10
#define TFT_SCK 12
#define TFT_MOSI 11
#define TFT_MISO 13
#define TFT_RST 8

#define BL_PIN 1
/* above hearing: 5 kHz backlight current pulses reached the amplifier as a whine */
#define BL_LEDC_FREQ 25000
#define BL_LEDC_RES 8

#define TOUCH_XPT2046
#define T_CS 7
#define T_IRQ 3

#define SD_CS 15
#define SD_MOSI TFT_MOSI
#define SD_MISO TFT_MISO
#define SD_SCK TFT_SCK

#define FM_SDA 2
#define FM_SCL 21
#define BT_UART_TX 17
#define BT_UART_RX 18
#define BT_UART_NUM 1
#define BT_UART_BAUD 115200
