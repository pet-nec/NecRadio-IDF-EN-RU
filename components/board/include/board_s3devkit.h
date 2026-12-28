#pragma once

/* Pins below are defaults: the flasher may override them in kit_config.h.
   ESP32-S3-WROOM-1 DevKit. Panel is one DISP_ line in board_select.h.
   SPI is shared by the TFT, the XPT2046 touch and the SD socket.
   VCC 3.3V, GND GND.
   CS 10, RST 8, DC 9, MOSI 11, SCK 12, MISO 13, BL 1.
   Touch: T_CS 7, T_IRQ 3, T_CLK/SCK 12, T_DIN/MOSI 11, T_DO/MISO 13.
   SD: CS 15, same MOSI/MISO/SCK.
   Encoder A 4, B 5, button 6.
   PCM5102: BCK 41, LCK 42, DIN 40. SCK of the module to GND.
   FM RDA5807: SDA 2, SCL 21 (not 15 — that is SD CS).
   RDA5807FP I2S (flasher option): GPIO3 SCK->41, GPIO1 WS->42, GPIO2 SD->39.
   Bluetooth companion UART: TX 43, RX 44 (header pins TX/RX).
   Extra buttons to GND: 16, 17, 48. GPIO48 is the RGB LED; it is left free
   when that button is fitted. */

#define BOARD_NAME "ESP32-S3-DevKit"

#ifndef I2S_BCLK_INT
#define I2S_BCLK_INT 41
#endif
#ifndef I2S_LRC_INT
#define I2S_LRC_INT 42
#endif
#ifndef I2S_DOUT_INT
#define I2S_DOUT_INT 40
#endif
#define I2S_BCLK_EXT I2S_BCLK_INT
#define I2S_LRC_EXT I2S_LRC_INT
#define I2S_DOUT_EXT I2S_DOUT_INT
#define I2S_BCLK I2S_BCLK_INT
#define I2S_LRC I2S_LRC_INT
#define I2S_DOUT I2S_DOUT_INT

#ifndef ENC_A
#define ENC_A 4
#endif
#ifndef ENC_B
#define ENC_B 5
#endif
#ifndef ENC_BTN
#define ENC_BTN 6
#endif
#ifndef TFT_DC
#define TFT_DC 9
#endif
#ifndef TFT_CS
#define TFT_CS 10
#endif
#ifndef TFT_SCK
#define TFT_SCK 12
#endif
#ifndef TFT_MOSI
#define TFT_MOSI 11
#endif
#ifndef TFT_MISO
#define TFT_MISO 13
#endif
#ifndef TFT_RST
#define TFT_RST 8
#endif
#ifndef BL_PIN
#define BL_PIN 1
#endif
/* above hearing: 5 kHz backlight current pulses reached the amplifier as a whine */
#define BL_LEDC_FREQ 25000
#define BL_LEDC_RES 8

#define TOUCH_XPT2046
/* the flasher may move them, or set T_CS -1 = no touch panel */
#ifndef T_CS
#define T_CS 7
#endif
#ifndef T_IRQ
#define T_IRQ 3
#endif

/* SD card: by default on the panel SPI (own CS only). The flasher may give it its own
 * SPI bus (SD_SCK != TFT_SCK -> SPI3 in sdcard.c) or set SD_CS -1 = no card. */
#ifndef SD_CS
#define SD_CS 15
#endif
#ifndef SD_MOSI
#define SD_MOSI TFT_MOSI
#endif
#ifndef SD_MISO
#define SD_MISO TFT_MISO
#endif
#ifndef SD_SCK
#define SD_SCK TFT_SCK
#endif
#ifndef RGB_PIN
#define RGB_PIN 48
#endif
/* Big WS2812 status LED: 0 = kept dark (its PWM current is heard as hum in the audio),
 * 1 = green while playing / blue on Wi-Fi. */
#ifndef KIT_RGB_LED
#define KIT_RGB_LED 0
#endif

#ifndef FM_SDA
#define FM_SDA 2
#endif
#ifndef FM_SCL
#define FM_SCL 21
#endif
/* RDA5807FP only (the M has no I2S): its audio as I2S into the PCM5102.
 * RDA in I2S slave: chip GPIO3 = SCK -> I2S_BCLK, GPIO1 = WS -> I2S_LRC (shared with the
 * DAC), GPIO2 = SD -> FM_I2S_DIN. Flasher checkbox writes KIT_FM_I2S 1. */
#ifndef KIT_FM_I2S
#define KIT_FM_I2S 0
#endif
#ifndef FM_I2S_DIN
#define FM_I2S_DIN 39
#endif
#if KIT_FM_I2S && FM_I2S_DIN >= 0
#define FM_I2S_OUT
#endif
#ifndef BT_UART_TX
#define BT_UART_TX 43  /* DevKit header pin TX (U0TXD) */
#endif
#ifndef BT_UART_RX
#define BT_UART_RX 44  /* DevKit header pin RX (U0RXD) */
#endif
/* Extra buttons to GND. GPIO48 is the onboard RGB LED; board.c leaves that
 * pin alone when button 3 is fitted, so the two do not fight. */
#ifndef HW_BTN1
#define HW_BTN1 16
#endif
#ifndef HW_BTN2
#define HW_BTN2 17
#endif
#ifndef HW_BTN3
#define HW_BTN3 48
#endif
#define BT_UART_NUM 1
#define BT_UART_BAUD 115200
