#!/usr/bin/env python3
"""Point the headers at the ESP32-S3 DevKit for one universal CI build.

build_firmware.sh copies the committed board_select.h / kit_config.h aside, writes
the JC3248 kit (write_jc_headers.py), later runs this, builds, then copies the
originals back.
The DevKit image uses ILI9341 only as the fallback panel when NVS has no kit.
Pins and the real panel are written by the browser into NVS.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SELECT = ROOT / "components" / "board" / "include" / "board_select.h"
KIT = ROOT / "components" / "board" / "include" / "kit_config.h"
MARK = "#if defined(NEC_BOARD_JC3248)"

HEAD = """#pragma once

/* Written by tools/ci/write_devkit_headers.py for the DevKit universal image.
 * The committed board_select.h is the JC3248 board; the build script restores it.
 */

/* #define NEC_BOARD_JC3248 */
#define NEC_BOARD_S3DEVKIT
/* #define NEC_BOARD_CUSTOM */

#define BT_ENABLED
#define FM_ENABLED
#define TOUCH_ENABLED
#define SHOW_BUTTONS

/* DevKit: exactly one display. ILI9341 is only the fallback if NVS has no kit.
 * The browser stores the real panel in NVS; display_spi.c switches on it.
 */
#define DISP_ILI9341
/*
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

"""

KIT_TEXT = """#pragma once
/* Fallback kit for the DevKit universal image (tools/ci/write_devkit_headers.py).
 * A browser flash writes the real kit into NVS. These values apply only when
 * that record is missing. USB host stays off so the serial port is still there.
 * Pins are the defaults in board_s3devkit.h. The panel fallback is ILI9341.
 */
#define KIT_EXT_DAC 1
#define KIT_ENCODER 1
#define KIT_TOUCH 1
/* interface language (display + web): 0 = Russian, 1 = English */
#define NR_LANG_EN 0
/* 1 = universal web-update image: pins, display, parts and language come from NVS */
#define KIT_UNIVERSAL 1
/* 1 = RDA5807FP sound as I2S into the DAC; 0 = analog RDA5807M */
#define KIT_FM_I2S 0

/* 1 = invert colours of the SPI panel */
#define KIT_INVERT 0
/* picture and touch rotation are set from the web, not the flasher */
#define KIT_ROTATE180 0
#define KIT_TOUCH180 0

/* extra buttons to GND (0..3) and NEC IR remote, see components/hwextra.
 * Pins match board_s3devkit.h. They apply only when NVS has no kit. */
#define HW_BTN1 16
#define HW_BTN2 17
#define HW_BTN3 48
#define HW_BTN_COUNT 0
#define HW_BTN1_ACT UI_RC_PREV
#define HW_BTN2_ACT UI_RC_PLAYPAUSE
#define HW_BTN3_ACT UI_RC_NEXT

/* 1 = USB connector is a host for a flash drive (PC port gone: flash with BOOT+RST) */
#define USB_HOST_ENABLED 0
/* #define IR_ENABLED */
"""


def newline_of(text):
    return "\r\n" if "\r\n" in text else "\n"


def main():
    text = SELECT.read_text(encoding="utf-8")
    at = text.find(MARK)
    if at < 0:
        raise SystemExit("board_select.h: board block missing")
    nl = newline_of(text)
    head = HEAD.replace("\n", nl)
    SELECT.write_text(head + text[at:], encoding="utf-8")
    KIT.write_text(KIT_TEXT.replace("\n", nl), encoding="utf-8")
    print("DevKit headers written (ILI9341 fallback, KIT_UNIVERSAL 1)")


if __name__ == "__main__":
    main()
