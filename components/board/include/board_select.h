#pragma once

/* Board and panel are chosen in flash.ps1. */

#define NEC_BOARD_JC3248
/* #define NEC_BOARD_S3DEVKIT */
/* #define NEC_BOARD_CUSTOM */

#define BT_ENABLED
#define FM_ENABLED
#define TOUCH_ENABLED
#define SHOW_BUTTONS

/* DevKit: exactly one display. JC3248: leave this block commented. */
/* JC3248: panel is on the board. Do not pick a DISP_ line. */
/*
#define DISP_ILI9341
#define DISP_ILI9342
#define DISP_ST7789_240x320
#define DISP_ST7789_240x240
#define DISP_ST7735
#define DISP_ST7796
#define DISP_ILI9488
#define DISP_ILI9486
#define DISP_GC9A01
*/

/* flasher options (pins, fitted parts) must be seen before the board header */
#include "kit_config.h"
#if defined(NEC_BOARD_JC3248)
#define DISP_AXS15231B_QSPI
#include "board_jc3248.h"
#elif defined(NEC_BOARD_S3DEVKIT)
#if defined(DISP_AXS15231B_QSPI)
#error DevKit: pick NEC_BOARD_S3DEVKIT and one SPI DISP_, not the JC3248 panel
#endif
#include "board_s3devkit.h"
#elif defined(NEC_BOARD_CUSTOM)
#include "board_custom.h"
#else
#error board_select.h: choose NEC_BOARD_JC3248, NEC_BOARD_S3DEVKIT or NEC_BOARD_CUSTOM
#endif

#if (defined(DISP_AXS15231B_QSPI) + defined(DISP_ILI9341) + defined(DISP_ILI9342) +                \
     defined(DISP_ST7789_240x320) + defined(DISP_ST7789_240x240) + defined(DISP_ST7735) +         \
     defined(DISP_ST7796) + defined(DISP_ILI9488) + defined(DISP_ILI9486) + defined(DISP_GC9A01)) != 1
#error board_select.h: JC3248 needs no DISP_ line. DevKit/Custom: uncomment exactly one DISP_
#endif

#include "board_panel.h"
