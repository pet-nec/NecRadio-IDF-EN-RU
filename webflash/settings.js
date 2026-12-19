/* Choices from the page, in the same shape flash.ps1 writes into kit_config.h,
 * turned into the kit blob the universal firmware reads back from NVS.
 *
 * JC3248: the panel, touch, SD and speaker are compiled in. The header pins (encoder,
 * external DAC, FM, BT UART, buttons, IR), the fitted-parts flags, language and USB
 * host are stored. The DevKit image reads all pins, the SPI panel and the flags.
 */

import { ACT, JC_PIN_DEFS, PIN_DEFS } from './pins.js';
import { BOARD, KDISP, buildKitBlob } from './nvs.js';

export const DISPLAYS = [
    { id: 'ILI9341', kdisp: KDISP.ILI9341, ru: 'ILI9341  2.4" 240×320', en: 'ILI9341  2.4" 240×320' },
    { id: 'ILI9342', kdisp: KDISP.ILI9342, ru: 'ILI9342', en: 'ILI9342' },
    { id: 'ST7789_240x320', kdisp: KDISP.ST7789_240x320, ru: 'ST7789  240×320', en: 'ST7789  240×320' },
    { id: 'ST7789_240x240', kdisp: KDISP.ST7789_240x240, ru: 'ST7789  240×240', en: 'ST7789  240×240' },
    { id: 'ST7735', kdisp: KDISP.ST7735, ru: 'ST7735', en: 'ST7735' },
    { id: 'ST7796', kdisp: KDISP.ST7796, ru: 'ST7796  480×320', en: 'ST7796  480×320' },
    { id: 'ILI9488', kdisp: KDISP.ILI9488, ru: 'ILI9488  480×320', en: 'ILI9488  480×320' },
    { id: 'ILI9486', kdisp: KDISP.ILI9486, ru: 'ILI9486  480×320', en: 'ILI9486  480×320' },
    { id: 'GC9A01', kdisp: KDISP.GC9A01, ru: 'GC9A01  240×240 круглый', en: 'GC9A01  240×240 round' },
];

export const JC_IR_PIN = 44;

const BLOB_PINS = [
    'tft_dc', 'tft_cs', 'tft_rst', 'tft_mosi', 'tft_sck', 'tft_miso', 'bl',
    'enc_a', 'enc_b', 'enc_btn',
    'i2s_bclk', 'i2s_lrc', 'i2s_dout',
    'fm_sda', 'fm_scl', 'fm_i2s_din',
    'bt_tx', 'bt_rx',
    't_cs', 't_irq',
    'sd_cs', 'sd_sck', 'sd_mosi', 'sd_miso',
];

export function defaultChoices() {
    const pins = {};
    for (const d of PIN_DEFS) {
        pins[d.key] = d.def;
    }
    const jcPins = {};
    for (const d of JC_PIN_DEFS) {
        jcPins[d.key] = d.def;
    }
    return {
        lang: 'ru',
        board: 'jc3248',
        display: 'ILI9341',
        dac: false,
        encoder: true,
        fm: true,
        bt: true,
        usb: false,
        sd: true,
        sdBus: false,
        touch: true,
        invert: false,
        buttons: 0,
        acts: ['UI_RC_PREV', 'UI_RC_PLAYPAUSE', 'UI_RC_NEXT'],
        ir: false,
        fmI2s: false,
        keep: false,
        erase: false,
        slow: false,
        pins,
        jcPins,
    };
}

function blankPins() {
    const pins = {};
    for (const name of BLOB_PINS) {
        pins[name] = -1;
    }
    return pins;
}

function copyDevkitPins(ch) {
    const pins = blankPins();
    for (const d of PIN_DEFS) {
        if (!d.blob) {
            continue;
        }
        pins[d.blob] = ch.pins[d.key] | 0;
    }
    if (!ch.touch) {
        pins.t_cs = -1;
        pins.t_irq = -1;
    }
    if (!ch.sd || !ch.sdBus) {
        /* Shared with the panel, or no card: sdcard.c uses these only when SD_CS >= 0
         * and picks SPI2 when SD_SCK == TFT_SCK. Same fallback as board_s3devkit.h. */
        pins.sd_sck = pins.tft_sck;
        pins.sd_mosi = pins.tft_mosi;
        pins.sd_miso = pins.tft_miso;
    }
    if (!ch.sd) {
        pins.sd_cs = -1;
    }
    return pins;
}

function jcPinValue(ch, key) {
    const v = ch.jcPins ? ch.jcPins[key] : undefined;
    if (v === undefined || v === null || v === '') {
        return JC_PIN_DEFS.find((d) => d.key === key).def;
    }
    return v | 0;
}

function copyJcPins(ch) {
    const pins = blankPins();
    for (const d of JC_PIN_DEFS) {
        if (d.blob) {
            pins[d.blob] = jcPinValue(ch, d.key);
        }
    }
    return pins;
}

export function kitSpecFromChoices(ch) {
    const jc = ch.board !== 'devkit';
    const display = DISPLAYS.find((d) => d.id === ch.display) || DISPLAYS[0];
    const acts = [0, 1, 2].map((i) => ACT[ch.acts[i]] ?? ACT.UI_RC_PREV);
    let irPin = -1;
    if (jc) {
        irPin = ch.ir ? jcPinValue(ch, 'IR_PIN') : -1;
    } else {
        /* flash.ps1 always writes IR_PIN on DevKit; IR_ENABLED is the flag. */
        irPin = ch.pins.IR_PIN | 0;
    }
    return {
        board: jc ? BOARD.JC3248 : BOARD.DEVKIT,
        disp: jc ? KDISP.AXS15231B : display.kdisp,
        pins: jc ? copyJcPins(ch) : copyDevkitPins(ch),
        hw_btn: jc
            ? [jcPinValue(ch, 'HW_BTN1'), jcPinValue(ch, 'HW_BTN2'), jcPinValue(ch, 'HW_BTN3')]
            : [ch.pins.HW_BTN1 | 0, ch.pins.HW_BTN2 | 0, ch.pins.HW_BTN3 | 0],
        hw_btn_act: acts,
        hw_btn_count: Math.max(0, Math.min(3, ch.buttons | 0)),
        ir_pin: irPin,
        flags: {
            ext_dac: ch.dac ? 1 : 0,
            encoder: ch.encoder ? 1 : 0,
            touch: jc ? 1 : (ch.touch ? 1 : 0),
            lang_en: ch.lang === 'en' ? 1 : 0,
            fm_i2s: !jc && ch.fm && ch.fmI2s ? 1 : 0,
            invert: !jc && ch.invert ? 1 : 0,
            usb_host: ch.usb ? 1 : 0,
            ir: ch.ir ? 1 : 0,
            bt: ch.bt ? 1 : 0,
            fm: ch.fm ? 1 : 0,
        },
    };
}

export function kitBlobFromChoices(ch) {
    return buildKitBlob(kitSpecFromChoices(ch));
}
