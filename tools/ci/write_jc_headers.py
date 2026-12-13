#!/usr/bin/env python3
"""Point the headers at the JC3248 kit the release images are built from.

flash.ps1 rewrites board_select.h, kit_config.h and the console lines of
sdkconfig.defaults for whatever board was flashed last, and publish.bat commits
them as they are. A DevKit left in those files made the v2.8 CI build produce
DevKit images under the JC3248 names (and fail the board-name check). CI now
writes the JC3248 kit itself, so the committed copies no longer matter.
build_firmware.sh copies the originals aside and restores them at the end.

JC3248 kit: Russian, FM, BT, touch, USB host (flash drive), IR on GPIO44,
external DAC and encoder fitted, KIT_UNIVERSAL 0. No console: the USB port is
the flash-drive host; kit_cfg.c sends the log to USB at run time when a kit has
no USB host.
"""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SELECT = ROOT / "components" / "board" / "include" / "board_select.h"
KIT = ROOT / "components" / "board" / "include" / "kit_config.h"
SDK_DEFAULTS = ROOT / "sdkconfig.defaults"
MARK = "#if defined(NEC_BOARD_JC3248)"

HEAD = """#pragma once

/* Written by tools/ci/write_jc_headers.py for the JC3248 release images.
 * The committed board_select.h may be any kit; the build script restores it.
 */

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
"""

KIT_TEXT = """#pragma once
/* JC3248 kit of the release images (tools/ci/write_jc_headers.py).
 * 1 = fitted, 0 = not in this kit. */
#define KIT_EXT_DAC 1
#define KIT_ENCODER 1
#define KIT_TOUCH 1
/* interface language (display + web): 0 = Russian, 1 = English */
#define NR_LANG_EN 0
/* 1 = universal web-update image: pins, display, parts and language come from the NVS
 * copy saved by the last full flash, the values here are only a fallback (kit_cfg.h) */
#define KIT_UNIVERSAL 0
/* 1 = invert colours of the SPI panel (flasher checkbox) */
#define KIT_INVERT 0
/* picture and touch rotation are set from the web, not the flasher */
#define KIT_ROTATE180 0
#define KIT_TOUCH180 0

/* extra buttons to GND (0..3) and NEC IR remote, see components/hwextra */
#define HW_BTN_COUNT 0
#define HW_BTN1_ACT UI_RC_PREV
#define HW_BTN2_ACT UI_RC_PLAYPAUSE
#define HW_BTN3_ACT UI_RC_NEXT

/* 1 = USB connector is a host for a flash drive (PC port gone: flash with BOOT+RST) */
#define USB_HOST_ENABLED 1
#define IR_ENABLED
#define IR_PIN 44
"""

# same keys flash.ps1 Set-SdkConsole switches; USB host on = no console
CONSOLE = {
    "CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG": False,
    "CONFIG_ESP_CONSOLE_NONE": True,
    "CONFIG_CONSOLE_UART_NONE": True,
    "CONFIG_ESP_CONSOLE_UART_NONE": True,
}


def newline_of(text):
    return "\r\n" if "\r\n" in text else "\n"


def write_console(text):
    for key, on in CONSOLE.items():
        line = f"{key}=y" if on else f"# {key} is not set"
        text = re.sub(rf"(?m)^(# )?{key}( is not set|=[yn])(?=\r?$)", line, text)
    if not re.search(r"(?m)^CONFIG_ESP_CONSOLE_NONE=y\r?$", text) or \
            re.search(r"(?m)^CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y\r?$", text):
        raise SystemExit("sdkconfig.defaults: could not switch the console to NONE")
    return text


def main():
    text = SELECT.read_text(encoding="utf-8")
    at = text.find(MARK)
    if at < 0:
        raise SystemExit("board_select.h: board block missing")
    nl = newline_of(text)
    SELECT.write_text(HEAD.replace("\n", nl) + text[at:], encoding="utf-8", newline="")
    KIT.write_text(KIT_TEXT.replace("\n", nl), encoding="utf-8", newline="")
    sdk = SDK_DEFAULTS.read_text(encoding="utf-8")
    SDK_DEFAULTS.write_text(write_console(sdk), encoding="utf-8", newline="")
    print("JC3248 headers written (KIT_UNIVERSAL 0, USB host, no console)")


if __name__ == "__main__":
    main()
