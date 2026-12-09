/* Kit blob + NVS partition for the browser flasher.
 *
 * The firmware (components/board/kit_cfg.c) stores one blob:
 *   namespace "kit", key "cfg", type blob
 *   magic 0x434B524E ("NRKC"), ver 1, board id, sizeof(kit_cfg_t), then kit_cfg_t.
 * A universal image (KIT_UNIVERSAL 1) copies that blob over the build-time kit
 * when the board id matches. See kit_cfg_load().
 *
 * The partition bytes match esp_idf_nvs_partition_gen 0.4.0 (the generator
 * ESP-IDF 5.5 runs): page header, entry bitmap, a namespace entry, then the
 * v2 multipage-blob pair (BLOB_DATA + BLOB_IDX). CRC is zlib.crc32(data, 0xFFFFFFFF),
 * which is what that generator writes — not CRC-32 started from 0.
 *
 * LAYOUT is checked in CI against gcc offsetof of the real kit_cfg_t.
 */

export const KIT_NS = 'kit';
export const KIT_KEY = 'cfg';
export const KIT_MAGIC = 0x434b524e;
export const KIT_VER = 1;

export const BOARD = {
    JC3248: 1,
    DEVKIT: 2,
    CUSTOM: 3,
};

export const KDISP = {
    NONE: 0,
    ILI9341: 1,
    ILI9342: 2,
    ST7789_240x320: 3,
    ST7789_240x240: 4,
    ST7735: 5,
    ST7796: 6,
    ILI9488: 7,
    ILI9486: 8,
    GC9A01: 9,
    AXS15231B: 10,
    COUNT: 11,
};

/* Byte offsets inside kit_cfg_t. The blob stores the struct at cfgOff. */
export const LAYOUT = {
    cfgSize: 51,
    blobSize: 60,
    cfgOff: 8,
    fields: {
        disp: 0,
        tft_dc: 1,
        tft_cs: 2,
        tft_rst: 3,
        tft_mosi: 4,
        tft_sck: 5,
        tft_miso: 6,
        bl: 7,
        enc_a: 8,
        enc_b: 9,
        enc_btn: 10,
        i2s_bclk: 11,
        i2s_lrc: 12,
        i2s_dout: 13,
        fm_sda: 14,
        fm_scl: 15,
        fm_i2s_din: 16,
        bt_tx: 17,
        bt_rx: 18,
        hw_btn: 19,
        hw_btn_act: 22,
        hw_btn_count: 25,
        ir_pin: 26,
        t_cs: 27,
        t_irq: 28,
        sd_cs: 29,
        sd_sck: 30,
        sd_mosi: 31,
        sd_miso: 32,
        ext_dac: 33,
        encoder: 34,
        touch: 35,
        lang_en: 36,
        fm_i2s: 37,
        invert: 38,
        usb_host: 39,
        ir: 40,
        bt: 41,
        fm: 42,
        reserved: 43,
    },
};

const PIN_FIELDS = [
    'tft_dc', 'tft_cs', 'tft_rst', 'tft_mosi', 'tft_sck', 'tft_miso', 'bl',
    'enc_a', 'enc_b', 'enc_btn',
    'i2s_bclk', 'i2s_lrc', 'i2s_dout',
    'fm_sda', 'fm_scl', 'fm_i2s_din',
    'bt_tx', 'bt_rx',
    't_cs', 't_irq',
    'sd_cs', 'sd_sck', 'sd_mosi', 'sd_miso',
];

const FLAG_FIELDS = [
    'ext_dac', 'encoder', 'touch', 'lang_en', 'fm_i2s', 'invert', 'usb_host', 'ir', 'bt', 'fm',
];

const CRC_TABLE = (() => {
    const table = new Uint32Array(256);
    for (let i = 0; i < 256; i++) {
        let c = i;
        for (let k = 0; k < 8; k++) {
            c = (c & 1) ? (0xedb88320 ^ (c >>> 1)) : (c >>> 1);
        }
        table[i] = c >>> 0;
    }
    return table;
})();

/* Python zlib.crc32(data, seed): the seed is inverted on the way in and out,
 * so zlib.crc32(data, 0xFFFFFFFF) is not the CRC that starts at 0xFFFFFFFF.
 * The NVS generator calls it that way. */
export function zlibCrc32(data, seed = 0) {
    let crc = (seed ^ 0xffffffff) >>> 0;
    for (let i = 0; i < data.length; i++) {
        crc = (CRC_TABLE[(crc ^ data[i]) & 0xff] ^ (crc >>> 8)) >>> 0;
    }
    return (crc ^ 0xffffffff) >>> 0;
}

function u8(v) {
    return v & 0xff;
}

export function buildKitBlob(spec) {
    const blob = new Uint8Array(LAYOUT.blobSize);
    const view = new DataView(blob.buffer);
    view.setUint32(0, KIT_MAGIC, true);
    blob[4] = KIT_VER;
    blob[5] = spec.board & 0xff;
    view.setUint16(6, LAYOUT.cfgSize, true);
    const base = LAYOUT.cfgOff;
    const f = LAYOUT.fields;
    blob[base + f.disp] = u8(spec.disp);
    for (const name of PIN_FIELDS) {
        blob[base + f[name]] = u8(spec.pins[name]);
    }
    for (let i = 0; i < 3; i++) {
        blob[base + f.hw_btn + i] = u8(spec.hw_btn[i]);
        blob[base + f.hw_btn_act + i] = u8(spec.hw_btn_act[i]);
    }
    blob[base + f.hw_btn_count] = u8(spec.hw_btn_count);
    blob[base + f.ir_pin] = u8(spec.ir_pin);
    for (const name of FLAG_FIELDS) {
        blob[base + f[name]] = spec.flags[name] ? 1 : 0;
    }
    return blob;
}

function setHeaderCrc(entry) {
    const crcData = new Uint8Array(28);
    crcData.set(entry.subarray(0, 4), 0);
    crcData.set(entry.subarray(8, 32), 4);
    const crc = zlibCrc32(crcData, 0xffffffff);
    entry[4] = crc & 0xff;
    entry[5] = (crc >>> 8) & 0xff;
    entry[6] = (crc >>> 16) & 0xff;
    entry[7] = (crc >>> 24) & 0xff;
}

function putKey(entry, key) {
    for (let i = 0; i < 16; i++) {
        entry[8 + i] = 0;
    }
    for (let i = 0; i < key.length; i++) {
        entry[8 + i] = key.charCodeAt(i);
    }
}

function writeEntries(page, data, entryCount) {
    const offset = 64 + 32 * page.entryNum;
    page.buf.set(data, offset);
    for (let i = 0; i < entryCount; i++) {
        const bitnum = page.entryNum * 2;
        const byteIdx = bitnum >> 3;
        const bitOffset = bitnum & 7;
        page.bitmap[byteIdx] = (page.bitmap[byteIdx] & ~(1 << bitOffset)) & 0xff;
        page.entryNum += 1;
    }
    page.buf.set(page.bitmap, 32);
}

function initPage(buf) {
    buf.fill(0xff);
    /* PageState ACTIVE = 0xFFFFFFFE, sequence 0, version 2 = 0xFE. */
    buf[0] = 0xfe;
    buf[1] = 0xff;
    buf[2] = 0xff;
    buf[3] = 0xff;
    buf[4] = 0;
    buf[5] = 0;
    buf[6] = 0;
    buf[7] = 0;
    buf[8] = 0xfe;
    const crc = zlibCrc32(buf.subarray(4, 28), 0xffffffff);
    buf[28] = crc & 0xff;
    buf[29] = (crc >>> 8) & 0xff;
    buf[30] = (crc >>> 16) & 0xff;
    buf[31] = (crc >>> 24) & 0xff;
}

function writeNamespace(page, name) {
    const entry = new Uint8Array(32);
    entry.fill(0xff);
    entry[0] = 0;
    entry[1] = 0x01; /* U8 */
    entry[2] = 1;
    entry[3] = 0xff;
    putKey(entry, name);
    entry[24] = 1; /* namespace index used by the following entries */
    setHeaderCrc(entry);
    writeEntries(page, entry, 1);
    return 1;
}

function writeBlob(page, nsIndex, key, data) {
    const tailroom = (126 - page.entryNum - 1) * 32;
    if (data.length > tailroom) {
        throw new Error('kit blob does not fit in the first NVS page');
    }
    const entry = new Uint8Array(32);
    entry.fill(0xff);
    entry[0] = nsIndex;
    putKey(entry, key);
    const rounded = (data.length + 31) & ~31;
    const dataEntries = rounded / 32;
    entry[1] = 0x42; /* BLOB_DATA */
    entry[2] = dataEntries + 1;
    entry[3] = 0;
    entry[24] = data.length & 0xff;
    entry[25] = (data.length >> 8) & 0xff;
    const dataCrc = zlibCrc32(data, 0xffffffff);
    entry[28] = dataCrc & 0xff;
    entry[29] = (dataCrc >>> 8) & 0xff;
    entry[30] = (dataCrc >>> 16) & 0xff;
    entry[31] = (dataCrc >>> 24) & 0xff;
    setHeaderCrc(entry);
    writeEntries(page, entry, 1);
    writeEntries(page, data, dataEntries);

    const idx = new Uint8Array(32);
    idx.fill(0xff);
    idx[0] = nsIndex;
    putKey(idx, key);
    idx[1] = 0x48; /* BLOB_IDX */
    idx[2] = 1;
    idx[3] = 0xff;
    idx[24] = data.length & 0xff;
    idx[25] = (data.length >>> 8) & 0xff;
    idx[26] = (data.length >>> 16) & 0xff;
    idx[27] = (data.length >>> 24) & 0xff;
    idx[28] = 1; /* chunk count */
    idx[29] = 0; /* chunk start */
    setHeaderCrc(idx);
    writeEntries(page, idx, 1);
}

/* size is the nvs partition size from partitions.csv (0x5000). One formatted
 * page and the rest 0xFF matches the generator when the blob fits in page 0. */
export function buildNvsPartition(blob, size = 0x5000) {
    if (size < 0x3000 || size % 4096 !== 0) {
        throw new Error('NVS partition size must be a multiple of 4096 and at least 0x3000');
    }
    const page = {
        buf: new Uint8Array(4096),
        bitmap: new Uint8Array(32),
        entryNum: 0,
    };
    page.bitmap.fill(0xff);
    initPage(page.buf);
    const ns = writeNamespace(page, KIT_NS);
    writeBlob(page, ns, KIT_KEY, blob);
    const out = new Uint8Array(size);
    out.fill(0xff);
    out.set(page.buf, 0);
    return out;
}
