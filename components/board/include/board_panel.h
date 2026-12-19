#pragma once

/* UI size and SPI panel timing. JC3248 already defines its geometry. */

#if defined(DISP_ILI9341)
#define LCD_NATIVE_W 320
#define LCD_NATIVE_H 240
#define GFX_ROTATION 0
#define TFT_W 320
#define TFT_H 240
#define PANEL_SPI 1
#define PANEL_NAME "ILI9341"
/* landscape like Universal (Arduino_GFX rotation 3): MX|MY|MV|BGR. 0x40 was portrait:
 * the 320-wide window ran past the 240 columns and the colours were swapped */
#define PANEL_MADCTL 0xE8
#define PANEL_IPS 0
#define PANEL_SPI_MODE 0
#define PANEL_SPI_HZ 40000000
#elif defined(DISP_ILI9342)
#define LCD_NATIVE_W 320
#define LCD_NATIVE_H 240
#define GFX_ROTATION 0
#define TFT_W 320
#define TFT_H 240
#define PANEL_SPI 1
#define PANEL_NAME "ILI9342"
#define PANEL_MADCTL 0xC8
#define PANEL_IPS 1
#define PANEL_SPI_MODE 0
#define PANEL_SPI_HZ 40000000
#elif defined(DISP_ST7789_240x320)
#define LCD_NATIVE_W 240
#define LCD_NATIVE_H 320
#define GFX_ROTATION 1
#define TFT_W 320
#define TFT_H 240
#define PANEL_SPI 1
#define PANEL_NAME "ST7789 240x320"
#define PANEL_MADCTL 0x60
#define PANEL_IPS 1
#define PANEL_SPI_MODE 3
#define PANEL_SPI_HZ 40000000
#elif defined(DISP_ST7789_240x240)
#define LCD_NATIVE_W 240
#define LCD_NATIVE_H 240
#define GFX_ROTATION 0
#define TFT_W 240
#define TFT_H 240
#define PANEL_SPI 1
#define PANEL_NAME "ST7789 240x240"
#define PANEL_MADCTL 0x00
#define PANEL_IPS 1
#define PANEL_SPI_MODE 3
#define PANEL_SPI_HZ 40000000
#elif defined(DISP_ST7735)
#define LCD_NATIVE_W 128
#define LCD_NATIVE_H 160
#define GFX_ROTATION 1
/* UI canvas 320x256 (layout of the 320x240 panels), sent to the panel at half size */
#define TFT_W 320
#define TFT_H 256
#define PANEL_SPI 1
#define PANEL_NAME "ST7735"
#define PANEL_MADCTL 0xA0
#define PANEL_IPS 0
#define PANEL_SPI_MODE 0
#define PANEL_SPI_HZ 26000000
#elif defined(DISP_ST7796)
#define LCD_NATIVE_W 320
#define LCD_NATIVE_H 480
#define GFX_ROTATION 1
#define TFT_W 480
#define TFT_H 320
#define PANEL_SPI 1
#define PANEL_NAME "ST7796"
#define PANEL_MADCTL 0x68
#define PANEL_IPS 0
#define PANEL_SPI_MODE 3
#define PANEL_SPI_HZ 40000000
#elif defined(DISP_ILI9488)
#define LCD_NATIVE_W 320
#define LCD_NATIVE_H 480
#define GFX_ROTATION 1
#define TFT_W 480
#define TFT_H 320
#define PANEL_SPI 1
#define PANEL_NAME "ILI9488"
#define PANEL_MADCTL 0x28
#define PANEL_IPS 0
#define PANEL_SPI_MODE 0
#define PANEL_SPI_HZ 27000000
#define PANEL_SPI_18BIT 1
#elif defined(DISP_ILI9486)
#define LCD_NATIVE_W 320
#define LCD_NATIVE_H 480
#define GFX_ROTATION 1
#define TFT_W 480
#define TFT_H 320
#define PANEL_SPI 1
#define PANEL_NAME "ILI9486"
#define PANEL_MADCTL 0x28
#define PANEL_IPS 0
#define PANEL_SPI_MODE 0
#define PANEL_SPI_HZ 20000000
#elif defined(DISP_GC9A01)
#define LCD_NATIVE_W 240
#define LCD_NATIVE_H 240
#define GFX_ROTATION 0
#define TFT_W 240
#define TFT_H 240
#define PANEL_SPI 1
#define PANEL_NAME "GC9A01"
#define PANEL_MADCTL 0x08
#define PANEL_IPS 1
#define PANEL_SPI_MODE 0
#define PANEL_SPI_HZ 40000000
#endif

/* Flasher option "Инверсия цветов": flips the panel's usual inversion (like Arduino_GFX
 * invertDisplay(ips ^ i)). Two modules of the same type can differ. */
#ifndef KIT_INVERT
#define KIT_INVERT 0
#endif

/* Flasher option "Поворот 180°": the picture and the touch turn upside down
 * (SPI panels: MX/MY flipped in MADCTL; JC3248: done while packing the frame). */
#ifndef KIT_ROTATE180
#define KIT_ROTATE180 0
#endif

/* Flasher option "Поворот тачскрина 180°": only the touch coordinates turn
 * upside down. The picture stays as it is. */
#ifndef KIT_TOUCH180
#define KIT_TOUCH180 0
#endif

/* Last header of board_select.h: build values -> run-time g_kit / g_panel
 * (universal update image, see kit_cfg.h). */
#include "kit_runtime.h"
