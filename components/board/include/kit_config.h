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
/* JC3248 header pins chosen in the flasher (defaults in board_jc3248.h) */
#define ENC_A 5
#define ENC_B 6
#define ENC_BTN 7
#define I2S_BCLK_EXT 9
#define I2S_LRC_EXT 46
#define I2S_DOUT_EXT 14
#define FM_SDA 15
#define FM_SCL 16
#define BT_UART_TX 17
#define BT_UART_RX 18
#define HW_BTN1 0
#define HW_BTN2 43
#define HW_BTN3 38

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
#define USB_HOST_ENABLED 1
#define IR_ENABLED
#define IR_PIN 44
