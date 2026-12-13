#pragma once
/* Written by the flasher. 1 = fitted, 0 = not in this kit. */
#define KIT_EXT_DAC 1
#define KIT_ENCODER 1
#define KIT_TOUCH 1
/* interface language (display + web): 0 = Russian, 1 = English */
#define NR_LANG_EN 0
/* 1 = universal web-update image: pins, display, parts and language come from the NVS
 * copy saved by the last full flash, the values here are only a fallback (kit_cfg.h) */
#define KIT_UNIVERSAL 0
/* DevKit pins chosen in the flasher (defaults in board_s3devkit.h) */
#define TFT_DC 9
#define TFT_CS 10
#define TFT_RST -1
#define TFT_MOSI 11
#define TFT_SCK 12
#define TFT_MISO 13
#define BL_PIN 1
#define ENC_A 6
#define ENC_B 5
#define ENC_BTN 4
#define I2S_BCLK_INT 16
#define I2S_LRC_INT 18
#define I2S_DOUT_INT 17
#define FM_SDA 40
#define FM_SCL 21
#define FM_I2S_DIN 39
#define BT_UART_TX 43
#define BT_UART_RX 44
#define HW_BTN1 8
#define HW_BTN2 45
#define HW_BTN3 48
#define IR_PIN 42
/* 1 = RDA5807FP sound as I2S into the DAC (SD on FM_I2S_DIN); 0 = analog RDA5807M */
#define KIT_FM_I2S 0
#define T_CS 7
#define T_IRQ 3
#define SD_CS 15
/* SD on its own SPI bus (SPI3) */
#define SD_SCK 14
#define SD_MOSI 47
#define SD_MISO 2

/* 1 = invert colours of the SPI panel (flasher checkbox) */
#define KIT_INVERT 0
/* picture and touch rotation are set from the web, not the flasher */
#define KIT_ROTATE180 0
#define KIT_TOUCH180 0

/* extra buttons to GND (0..3) and NEC IR remote, see components/hwextra */
#define HW_BTN_COUNT 3
#define HW_BTN1_ACT UI_RC_PREV
#define HW_BTN2_ACT UI_RC_PLAYPAUSE
#define HW_BTN3_ACT UI_RC_NEXT

/* 1 = USB connector is a host for a flash drive (PC port gone: flash with BOOT+RST) */
#define USB_HOST_ENABLED 0
#define IR_ENABLED
