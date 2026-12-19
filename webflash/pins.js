/* DevKit pin list, button actions and the checks flash.ps1 runs before a build.
 * GPIO numbers and the reserved set are the ones in flash.ps1 ($PinDefs, $PinReserved).
 * Defaults are the flasher defaults (board_s3devkit.h), not a saved flash_settings.json.
 */

export const ACT = {
    UI_RC_NONE: 0,
    UI_RC_PLAYPAUSE: 1,
    UI_RC_PLAY: 2,
    UI_RC_STOP: 3,
    UI_RC_NEXT: 4,
    UI_RC_PREV: 5,
    UI_RC_VOLUP: 6,
    UI_RC_VOLDOWN: 7,
    UI_RC_MUTE: 8,
    UI_RC_HOME: 9,
    UI_RC_MENU: 10,
    UI_RC_ENC_LEFT: 11,
    UI_RC_ENC_RIGHT: 12,
    UI_RC_ENC_CLICK: 13,
    UI_RC_BRIGHTUP: 14,
    UI_RC_BRIGHTDOWN: 15,
};

export const ACTIONS = [
    { id: 'UI_RC_PREV', ru: 'пред. станция', en: 'prev. station' },
    { id: 'UI_RC_PLAYPAUSE', ru: 'play / pause', en: 'play / pause' },
    { id: 'UI_RC_NEXT', ru: 'след. станция', en: 'next station' },
    { id: 'UI_RC_VOLUP', ru: 'громкость +', en: 'volume +' },
    { id: 'UI_RC_VOLDOWN', ru: 'громкость −', en: 'volume −' },
    { id: 'UI_RC_MUTE', ru: 'без звука', en: 'mute' },
    { id: 'UI_RC_PLAY', ru: 'play', en: 'play' },
    { id: 'UI_RC_STOP', ru: 'stop', en: 'stop' },
    { id: 'UI_RC_ENC_LEFT', ru: 'энкодер влево', en: 'encoder left' },
    { id: 'UI_RC_ENC_RIGHT', ru: 'энкодер вправо', en: 'encoder right' },
    { id: 'UI_RC_ENC_CLICK', ru: 'энкодер клик (удерж. = меню)', en: 'encoder click (hold = menu)' },
    { id: 'UI_RC_MENU', ru: 'меню', en: 'menu' },
    { id: 'UI_RC_HOME', ru: 'главный экран', en: 'home screen' },
    { id: 'UI_RC_BRIGHTUP', ru: 'яркость +', en: 'brightness +' },
    { id: 'UI_RC_BRIGHTDOWN', ru: 'яркость −', en: 'brightness −' },
];

/* blob is the kit_cfg_t field. null means the value is stored outside `pins`
 * (buttons and the IR pin have their own fields). */
export const PIN_DEFS = [
    { key: 'TFT_DC', blob: 'tft_dc', grp: '', def: 9, ru: 'Экран DC', en: 'Display DC' },
    { key: 'TFT_CS', blob: 'tft_cs', grp: '', def: 10, ru: 'Экран CS', en: 'Display CS' },
    /* none: RST of the panel wired to the board EN pin, no GPIO (-1); the firmware
     * then resets the panel with the software reset command */
    { key: 'TFT_RST', blob: 'tft_rst', grp: '', def: 8, ru: 'Экран RST', en: 'Display RST', none: 'RST-EN' },
    { key: 'TFT_MOSI', blob: 'tft_mosi', grp: '', def: 11, ru: 'Экран MOSI', en: 'Display MOSI' },
    { key: 'TFT_SCK', blob: 'tft_sck', grp: '', def: 12, ru: 'Экран SCK', en: 'Display SCK' },
    { key: 'TFT_MISO', blob: 'tft_miso', grp: '', def: 13, ru: 'Экран MISO', en: 'Display MISO' },
    { key: 'BL_PIN', blob: 'bl', grp: '', def: 1, ru: 'Подсветка', en: 'Backlight' },
    { key: 'ENC_A', blob: 'enc_a', grp: 'enc', def: 4, ru: 'Энкодер A', en: 'Encoder A' },
    { key: 'ENC_B', blob: 'enc_b', grp: 'enc', def: 5, ru: 'Энкодер B', en: 'Encoder B' },
    { key: 'ENC_BTN', blob: 'enc_btn', grp: 'enc', def: 6, ru: 'Энкодер SW', en: 'Encoder SW' },
    { key: 'I2S_BCLK_INT', blob: 'i2s_bclk', grp: '', def: 41, ru: 'ЦАП BCK', en: 'DAC BCK' },
    { key: 'I2S_LRC_INT', blob: 'i2s_lrc', grp: '', def: 42, ru: 'ЦАП LCK', en: 'DAC LCK' },
    { key: 'I2S_DOUT_INT', blob: 'i2s_dout', grp: '', def: 40, ru: 'ЦАП DIN', en: 'DAC DIN' },
    { key: 'FM_SDA', blob: 'fm_sda', grp: 'fm', def: 2, ru: 'FM SDA', en: 'FM SDA' },
    { key: 'FM_SCL', blob: 'fm_scl', grp: 'fm', def: 21, ru: 'FM SCL', en: 'FM SCL' },
    { key: 'FM_I2S_DIN', blob: 'fm_i2s_din', grp: 'fmi2s', def: 39, ru: 'FM I2S SD (FP)', en: 'FM I2S SD (FP)' },
    { key: 'BT_UART_TX', blob: 'bt_tx', grp: 'bt', def: 43, ru: 'BT TX (пин TX)', en: 'BT TX (TX pin)' },
    { key: 'BT_UART_RX', blob: 'bt_rx', grp: 'bt', def: 44, ru: 'BT RX (пин RX)', en: 'BT RX (RX pin)' },
    { key: 'HW_BTN1', blob: null, grp: 'b1', def: 16, ru: 'Кнопка 1', en: 'Button 1' },
    { key: 'HW_BTN2', blob: null, grp: 'b2', def: 17, ru: 'Кнопка 2', en: 'Button 2' },
    { key: 'HW_BTN3', blob: null, grp: 'b3', def: 48, ru: 'Кнопка 3', en: 'Button 3' },
    { key: 'IR_PIN', blob: null, grp: 'ir', def: 14, ru: 'ИК-приёмник', en: 'IR receiver' },
    { key: 'T_CS', blob: 't_cs', grp: 'touch', def: 7, ru: 'Тач CS', en: 'Touch CS' },
    { key: 'T_IRQ', blob: 't_irq', grp: 'touch', def: 3, ru: 'Тач IRQ', en: 'Touch IRQ' },
    { key: 'SD_CS', blob: 'sd_cs', grp: 'sd', def: 15, ru: 'SD CS', en: 'SD CS' },
    { key: 'SD_SCK', blob: 'sd_sck', grp: 'sdbus', def: 38, ru: 'SD SCK', en: 'SD SCK' },
    { key: 'SD_MOSI', blob: 'sd_mosi', grp: 'sdbus', def: 47, ru: 'SD MOSI', en: 'SD MOSI' },
    { key: 'SD_MISO', blob: 'sd_miso', grp: 'sdbus', def: 18, ru: 'SD MISO', en: 'SD MISO' },
];

export const RESERVED = {
    19: { ru: 'USB D-', en: 'USB D-' },
    20: { ru: 'USB D+', en: 'USB D+' },
    22: { ru: 'нет на S3', en: 'not on S3' },
    23: { ru: 'нет на S3', en: 'not on S3' },
    24: { ru: 'нет на S3', en: 'not on S3' },
    25: { ru: 'нет на S3', en: 'not on S3' },
    26: { ru: 'флеш/PSRAM', en: 'flash/PSRAM' },
    27: { ru: 'флеш/PSRAM', en: 'flash/PSRAM' },
    28: { ru: 'флеш/PSRAM', en: 'flash/PSRAM' },
    29: { ru: 'флеш/PSRAM', en: 'flash/PSRAM' },
    30: { ru: 'флеш/PSRAM', en: 'flash/PSRAM' },
    31: { ru: 'флеш/PSRAM', en: 'flash/PSRAM' },
    32: { ru: 'флеш/PSRAM', en: 'flash/PSRAM' },
    33: { ru: 'PSRAM', en: 'PSRAM' },
    34: { ru: 'PSRAM', en: 'PSRAM' },
    35: { ru: 'PSRAM', en: 'PSRAM' },
    36: { ru: 'PSRAM', en: 'PSRAM' },
    37: { ru: 'PSRAM', en: 'PSRAM' },
    46: { ru: 'S3 только вход / strapping', en: 'S3 input only / strapping' },
    /* GPIO48 is the DevKit RGB LED. It is a legal choice: button 3 defaults
     * there, and the firmware leaves the LED line free when that button is fitted. */
};

/* JC3248: only the header pins move (defaults = board_jc3248.h). The panel, touch,
 * SD slot, backlight and the onboard speaker are wired on the board. In the kit blob
 * i2s_* hold the EXTERNAL DAC pins on this board. GPIO0 is the BOOT key on the board. */
export const JC_PIN_DEFS = [
    { key: 'ENC_A', blob: 'enc_a', grp: 'enc', def: 5, ru: 'Энкодер A', en: 'Encoder A' },
    { key: 'ENC_B', blob: 'enc_b', grp: 'enc', def: 6, ru: 'Энкодер B', en: 'Encoder B' },
    { key: 'ENC_BTN', blob: 'enc_btn', grp: 'enc', def: 7, ru: 'Энкодер SW', en: 'Encoder SW' },
    { key: 'I2S_BCLK_EXT', blob: 'i2s_bclk', grp: 'dac', def: 9, ru: 'Внешн. ЦАП BCK', en: 'Ext. DAC BCK' },
    { key: 'I2S_LRC_EXT', blob: 'i2s_lrc', grp: 'dac', def: 46, ru: 'Внешн. ЦАП LCK', en: 'Ext. DAC LCK' },
    { key: 'I2S_DOUT_EXT', blob: 'i2s_dout', grp: 'dac', def: 14, ru: 'Внешн. ЦАП DIN', en: 'Ext. DAC DIN' },
    { key: 'FM_SDA', blob: 'fm_sda', grp: 'fm', def: 15, ru: 'FM SDA', en: 'FM SDA' },
    { key: 'FM_SCL', blob: 'fm_scl', grp: 'fm', def: 16, ru: 'FM SCL', en: 'FM SCL' },
    { key: 'BT_UART_TX', blob: 'bt_tx', grp: 'bt', def: 17, ru: 'BT TX', en: 'BT TX' },
    { key: 'BT_UART_RX', blob: 'bt_rx', grp: 'bt', def: 18, ru: 'BT RX', en: 'BT RX' },
    { key: 'HW_BTN1', blob: null, grp: 'b1', def: 0, ru: 'Кнопка 1', en: 'Button 1' },
    { key: 'HW_BTN2', blob: null, grp: 'b2', def: 43, ru: 'Кнопка 2', en: 'Button 2' },
    { key: 'HW_BTN3', blob: null, grp: 'b3', def: 38, ru: 'Кнопка 3', en: 'Button 3' },
    { key: 'IR_PIN', blob: null, grp: 'ir', def: 44, ru: 'ИК-приёмник', en: 'IR receiver' },
];

function jcUse(ru, en) {
    return { ru, en };
}

/* GPIOs the JC3248 uses on the board (flash.ps1 $JcPinReserved) */
export const JC_RESERVED = {
    1: jcUse('подсветка', 'backlight'),
    2: jcUse('динамик', 'speaker'),
    41: jcUse('динамик', 'speaker'),
    42: jcUse('динамик', 'speaker'),
    3: jcUse('тач', 'touch'),
    4: jcUse('тач', 'touch'),
    8: jcUse('тач', 'touch'),
    10: jcUse('SD', 'SD'),
    11: jcUse('SD', 'SD'),
    12: jcUse('SD', 'SD'),
    13: jcUse('SD', 'SD'),
    21: jcUse('экран', 'display'),
    39: jcUse('экран', 'display'),
    40: jcUse('экран', 'display'),
    45: jcUse('экран', 'display'),
    47: jcUse('экран', 'display'),
    48: jcUse('экран', 'display'),
    19: RESERVED[19],
    20: RESERVED[20],
};
for (let g = 22; g <= 37; g++) {
    JC_RESERVED[g] = RESERVED[g];
}

export function pinGroups(ch) {
    const n = ch.buttons | 0;
    return {
        enc: !!ch.encoder,
        fm: !!ch.fm,
        bt: !!ch.bt,
        b1: n >= 1,
        b2: n >= 2,
        b3: n >= 3,
        ir: !!ch.ir,
        fmi2s: !!ch.fm && !!ch.fmI2s,
        touch: !!ch.touch,
        sd: !!ch.sd,
        sdbus: !!ch.sd && !!ch.sdBus,
        dac: !!ch.dac,
    };
}

/* pin list, reserved set and current values of the chosen board (null: no pin form) */
export function boardPins(ch) {
    if (ch.board === 'devkit') {
        return { defs: PIN_DEFS, reserved: RESERVED, values: ch.pins || {}, prefix: 'pin-' };
    }
    if (ch.board === 'jc3248') {
        return { defs: JC_PIN_DEFS, reserved: JC_RESERVED, values: ch.jcPins || {}, prefix: 'jcpin-' };
    }
    return null;
}

/* null when the active pins are usable, otherwise { code, key, gpio, other }. */
export function validatePins(ch) {
    const bp = boardPins(ch);
    if (!bp) {
        return null;
    }
    const groups = pinGroups(ch);
    const used = new Map();
    for (const d of bp.defs) {
        if (d.grp && !groups[d.grp]) {
            continue;
        }
        const g = Number(bp.values[d.key]);
        if (d.none && g === -1) {
            continue;
        }
        if (!Number.isInteger(g) || g < 0 || g > 48) {
            return { code: 'range', key: d.key, gpio: g };
        }
        if (Object.prototype.hasOwnProperty.call(bp.reserved, g)) {
            return { code: 'taken', key: d.key, gpio: g };
        }
        if (used.has(g)) {
            return { code: 'dup', key: d.key, gpio: g, other: used.get(g) };
        }
        used.set(g, d.key);
    }
    return null;
}
