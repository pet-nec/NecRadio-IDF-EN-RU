/* One entry point for the NVS check:
 *   node webflash/test/nvs.test.mjs
 *
 * 1. gcc dumps offsetof(kit_cfg_t) and two blobs from the real headers.
 * 2. nvs.js must produce the same bytes.
 * 3. The NVS partition around that blob must match esp_idf_nvs_partition_gen
 *    (the tool ESP-IDF 5.5 uses), which is what nvs_get_blob reads back.
 */
import { spawnSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

import { md5Hex } from '../md5.js';
import { ACT, ACTIONS, validatePins } from '../pins.js';
import {
    BOARD,
    KDISP,
    KIT_KEY,
    KIT_MAGIC,
    KIT_NS,
    KIT_VER,
    LAYOUT,
    buildKitBlob,
    buildNvsPartition,
    zlibCrc32,
} from '../nvs.js';
import { defaultChoices, kitSpecFromChoices } from '../settings.js';

const root = join(dirname(fileURLToPath(import.meta.url)), '..', '..');

function fail(msg) {
    console.error(msg);
    process.exit(1);
}

function run(cmd, args, opts = {}) {
    const r = spawnSync(cmd, args, { encoding: 'utf8', ...opts });
    if (r.status !== 0) {
        fail(`${cmd} ${args.join(' ')} failed\n${r.stdout || ''}${r.stderr || ''}`);
    }
    return r.stdout;
}

function hexOf(bytes) {
    return Buffer.from(bytes).toString('hex');
}

function firstDiff(a, b) {
    const n = Math.max(a.length, b.length);
    for (let i = 0; i < n; i++) {
        const av = i < a.length ? a[i] : undefined;
        const bv = i < b.length ? b[i] : undefined;
        if (av !== bv) {
            return `offset ${i}: js ${av} c ${bv} (len js ${a.length} other ${b.length})`;
        }
    }
    return 'equal';
}

function parseDump(text) {
    const fields = {};
    const enums = {};
    const consts = {};
    const blobs = {};
    let cfg = 0;
    let blob = 0;
    let cfgOff = 0;
    for (const line of text.split('\n')) {
        const parts = line.trim().split(' ');
        if (parts[0] === 'SIZE' && parts[1] === 'cfg') cfg = Number(parts[2]);
        else if (parts[0] === 'SIZE' && parts[1] === 'blob') blob = Number(parts[2]);
        else if (parts[0] === 'SIZE' && parts[1] === 'cfgOff') cfgOff = Number(parts[2]);
        else if (parts[0] === 'FIELD') fields[parts[1]] = Number(parts[2]);
        else if (parts[0] === 'ENUM') enums[parts[1]] = Number(parts[2]);
        else if (parts[0] === 'CONST') consts[parts[1]] = Number(parts[2]);
        else if (parts[0] === 'BLOB') blobs[parts[1]] = Buffer.from(parts[2], 'hex');
    }
    return { cfg, blob, cfgOff, fields, enums, consts, blobs };
}

function assertLayout(dump) {
    if (dump.cfg !== LAYOUT.cfgSize || dump.blob !== LAYOUT.blobSize || dump.cfgOff !== LAYOUT.cfgOff) {
        fail(`layout size mismatch dump=${JSON.stringify({ cfg: dump.cfg, blob: dump.blob, cfgOff: dump.cfgOff })} js=${JSON.stringify(LAYOUT)}`);
    }
    const jsFields = Object.keys(LAYOUT.fields).sort();
    const cFields = Object.keys(dump.fields).sort();
    if (jsFields.join() !== cFields.join()) {
        fail(`field names differ\njs ${jsFields}\nc  ${cFields}`);
    }
    for (const name of jsFields) {
        if (LAYOUT.fields[name] !== dump.fields[name]) {
            fail(`offset ${name}: js ${LAYOUT.fields[name]} c ${dump.fields[name]}`);
        }
    }
    for (const [name, value] of Object.entries(ACT)) {
        if (dump.enums[name] !== value) {
            fail(`enum ${name}: js ${value} c ${dump.enums[name]}`);
        }
    }
    for (const action of ACTIONS) {
        if (dump.enums[action.id] === undefined) {
            fail(`action ${action.id} is not a UI_RC_ value`);
        }
    }
    const map = {
        KDISP_NONE: KDISP.NONE,
        KDISP_ILI9341: KDISP.ILI9341,
        KDISP_ILI9342: KDISP.ILI9342,
        KDISP_ST7789_240x320: KDISP.ST7789_240x320,
        KDISP_ST7789_240x240: KDISP.ST7789_240x240,
        KDISP_ST7735: KDISP.ST7735,
        KDISP_ST7796: KDISP.ST7796,
        KDISP_ILI9488: KDISP.ILI9488,
        KDISP_ILI9486: KDISP.ILI9486,
        KDISP_GC9A01: KDISP.GC9A01,
        KDISP_AXS15231B: KDISP.AXS15231B,
        KDISP_COUNT: KDISP.COUNT,
        KIT_BOARD_JC3248: BOARD.JC3248,
        KIT_BOARD_DEVKIT: BOARD.DEVKIT,
        KIT_BOARD_CUSTOM: BOARD.CUSTOM,
    };
    for (const [name, value] of Object.entries(map)) {
        if (dump.consts[name] !== value) {
            fail(`const ${name}: js ${value} c ${dump.consts[name]}`);
        }
    }
}

function firmwareSourceLocks() {
    const src = readFileSync(join(root, 'components/board/kit_cfg.c'), 'utf8');
    const need = [
        '#define KIT_MAGIC 0x434B524EUL',
        '#define KIT_NS "kit"',
        '#define KIT_KEY "cfg"',
        'b.ver = 1',
        'b.board = KIT_BOARD_ID',
        'b.size = sizeof(kit_cfg_t)',
        'nvs_set_blob(h, KIT_KEY, &b, sizeof(b))',
    ];
    for (const line of need) {
        if (!src.includes(line)) {
            fail(`kit_cfg.c no longer contains ${line}`);
        }
    }
    if (KIT_NS !== 'kit' || KIT_KEY !== 'cfg' || KIT_MAGIC !== 0x434b524e || KIT_VER !== 1) {
        fail('nvs.js kit identity does not match kit_cfg.c');
    }
}

function specJc() {
    const pins = {};
    for (const name of Object.keys(LAYOUT.fields)) {
        pins[name] = -1;
    }
    return {
        board: BOARD.JC3248,
        disp: KDISP.AXS15231B,
        pins,
        hw_btn: [-1, -1, -1],
        hw_btn_act: [ACT.UI_RC_PREV, ACT.UI_RC_PLAYPAUSE, ACT.UI_RC_NEXT],
        hw_btn_count: 0,
        ir_pin: 44,
        flags: {
            ext_dac: 0, encoder: 1, touch: 1, lang_en: 0, fm_i2s: 0,
            invert: 0, usb_host: 1, ir: 1, bt: 1, fm: 1,
        },
    };
}

function specDv() {
    return {
        board: BOARD.DEVKIT,
        disp: KDISP.ILI9488,
        pins: {
            tft_dc: 9, tft_cs: 10, tft_rst: 8, tft_mosi: 11, tft_sck: 12, tft_miso: 13, bl: 1,
            enc_a: 4, enc_b: 5, enc_btn: 48,
            i2s_bclk: 41, i2s_lrc: 42, i2s_dout: 40,
            fm_sda: 2, fm_scl: 21, fm_i2s_din: 39,
            bt_tx: 43, bt_rx: 44,
            t_cs: 7, t_irq: 3,
            sd_cs: 15, sd_sck: 38, sd_mosi: 47, sd_miso: 18,
        },
        hw_btn: [16, 18, 17],
        hw_btn_act: [ACT.UI_RC_VOLUP, ACT.UI_RC_MUTE, ACT.UI_RC_HOME],
        hw_btn_count: 3,
        ir_pin: 14,
        flags: {
            ext_dac: 1, encoder: 0, touch: 1, lang_en: 1, fm_i2s: 1,
            invert: 1, usb_host: 0, ir: 1, bt: 0, fm: 1,
        },
    };
}

function assertBlob(name, spec, expected) {
    const got = Buffer.from(buildKitBlob(spec));
    if (!got.equals(expected)) {
        fail(`blob ${name} differs from the C struct: ${firstDiff(got, expected)}`);
    }
}

function nvsFromPython(blob, size) {
    const dir = mkdtempSync(join(tmpdir(), 'necradio-nvs-'));
    try {
        const csv = join(dir, 'kit.csv');
        const bin = 'out.bin';
        const body = `key,type,encoding,value\nkit,namespace,,\ncfg,data,hex2bin,${hexOf(blob)}\n`;
        writeFileSync(csv, body);
        run('python3', [
            '-m', 'esp_idf_nvs_partition_gen', 'generate',
            '--outdir', dir,
            csv, bin, `0x${size.toString(16)}`,
        ]);
        return readFileSync(join(dir, bin));
    } finally {
        rmSync(dir, { recursive: true, force: true });
    }
}

function assertNvs(blob) {
    for (const size of [0x5000, 0x6000]) {
        const js = Buffer.from(buildNvsPartition(blob, size));
        const py = nvsFromPython(blob, size);
        if (!js.equals(py)) {
            fail(`NVS ${size} differs from nvs_partition_gen.py: ${firstDiff(js, py)}`);
        }
    }
}

function assertChoices() {
    const jc = defaultChoices();
    jc.usb = true;
    jc.ir = true;
    jc.invert = true;
    jc.fmI2s = true;
    jc.buttons = 3;
    jc.touch = false;
    jc.lang = 'en';
    const spec = kitSpecFromChoices(jc);
    if (spec.board !== BOARD.JC3248 || spec.disp !== KDISP.AXS15231B) {
        fail('JC3248 spec lost the board or the AXS15231B panel');
    }
    /* header pins at the board_jc3248.h defaults, panel/touch/SD pins stay -1 */
    const jcWant = {
        enc_a: 5, enc_b: 6, enc_btn: 7, i2s_bclk: 9, i2s_lrc: 46, i2s_dout: 14,
        fm_sda: 15, fm_scl: 16, bt_tx: 17, bt_rx: 18,
    };
    for (const [name, value] of Object.entries(spec.pins)) {
        const want = jcWant[name] ?? -1;
        if (value !== want) fail(`JC3248 pin ${name} = ${value}, expected ${want}`);
    }
    if (JSON.stringify(spec.hw_btn) !== JSON.stringify([0, 43, 38]) || spec.hw_btn_count !== 3) {
        fail(`JC3248 buttons mismatch: ${JSON.stringify(spec.hw_btn)} count ${spec.hw_btn_count}`);
    }
    if (spec.flags.invert !== 0 || spec.flags.fm_i2s !== 0 || spec.flags.touch !== 1) {
        fail(`JC3248 flags should ignore DevKit-only options: ${JSON.stringify(spec.flags)}`);
    }
    jc.jcPins = { ...jc.jcPins, ENC_A: 38, IR_PIN: 43 };
    const moved = kitSpecFromChoices(jc);
    if (moved.pins.enc_a !== 38 || moved.ir_pin !== 43) fail(`JC3248 moved pins lost: ${JSON.stringify(moved)}`);
    jc.jcPins = defaultChoices().jcPins;
    if (spec.ir_pin !== 44 || spec.flags.ir !== 1 || spec.flags.lang_en !== 1 || spec.flags.usb_host !== 1) {
        fail(`JC3248 IR/lang/usb mismatch ${JSON.stringify(spec)}`);
    }
    jc.ir = false;
    if (kitSpecFromChoices(jc).ir_pin !== -1) fail('JC3248 IR off should store pin -1');

    const dv = defaultChoices();
    dv.board = 'devkit';
    dv.sd = true;
    dv.sdBus = false;
    let s = kitSpecFromChoices(dv);
    if (s.pins.sd_cs !== 15 || s.pins.sd_sck !== s.pins.tft_sck || s.pins.sd_mosi !== s.pins.tft_mosi) {
        fail(`shared SD bus did not copy the panel pins: ${JSON.stringify(s.pins)}`);
    }
    dv.sdBus = true;
    s = kitSpecFromChoices(dv);
    if (s.pins.sd_sck !== 38 || s.pins.sd_mosi !== 47 || s.pins.sd_miso !== 18) {
        fail(`own SD bus pins missing: ${JSON.stringify(s.pins)}`);
    }
    dv.sd = false;
    s = kitSpecFromChoices(dv);
    if (s.pins.sd_cs !== -1) fail('SD off should set sd_cs -1');
    dv.touch = false;
    s = kitSpecFromChoices(dv);
    if (s.pins.t_cs !== -1 || s.pins.t_irq !== -1 || s.flags.touch !== 0) {
        fail('touch off should clear T_CS and the flag');
    }
    dv.fm = true;
    dv.fmI2s = true;
    dv.display = 'ST7735';
    dv.ir = false;
    s = kitSpecFromChoices(dv);
    if (s.disp !== KDISP.ST7735 || s.flags.fm_i2s !== 1 || s.flags.ir !== 0 || s.ir_pin !== 14) {
        fail(`DevKit panel/FM I2S/IR mismatch ${JSON.stringify(s)}`);
    }

    if (validatePins(defaultChoices()) !== null) {
        fail(`default JC3248 pins rejected: ${JSON.stringify(validatePins(defaultChoices()))}`);
    }
    const jcBad = defaultChoices();
    jcBad.jcPins = { ...jcBad.jcPins, FM_SDA: 12 };
    if (!validatePins(jcBad) || validatePins(jcBad).code !== 'taken') fail('JC3248 SD GPIO was accepted');
    jcBad.jcPins = { ...defaultChoices().jcPins, FM_SDA: 5 };
    if (!validatePins(jcBad) || validatePins(jcBad).code !== 'dup') fail('JC3248 duplicate GPIO was accepted');
    jcBad.encoder = false;
    if (validatePins(jcBad) !== null) fail('JC3248 check looked at the pins of a part that is not fitted');
    const ok = defaultChoices();
    ok.board = 'devkit';
    ok.buttons = 0;
    ok.ir = false;
    ok.fmI2s = false;
    ok.sdBus = false;
    if (validatePins(ok) !== null) fail(`default DevKit pins rejected: ${JSON.stringify(validatePins(ok))}`);
    ok.pins = { ...ok.pins, TFT_DC: 10 };
    if (!validatePins(ok) || validatePins(ok).code !== 'dup') fail('duplicate GPIO was accepted');
    ok.pins = { ...defaultChoices().pins, TFT_DC: 26 };
    ok.board = 'devkit';
    if (!validatePins(ok) || validatePins(ok).code !== 'taken') fail('flash/PSRAM GPIO was accepted');
    ok.pins = { ...defaultChoices().pins, TFT_DC: 49 };
    if (!validatePins(ok) || validatePins(ok).code !== 'range') fail('GPIO 49 was accepted');
    const overlap = defaultChoices();
    overlap.board = 'devkit';
    overlap.buttons = 0;
    overlap.pins = { ...overlap.pins, HW_BTN1: overlap.pins.TFT_CS };
    if (validatePins(overlap) !== null) fail('a disabled button pin was checked');

    const all = defaultChoices();
    all.board = 'devkit';
    all.buttons = 3;
    all.fm = true;
    all.fmI2s = true;
    all.sd = true;
    all.sdBus = true;
    all.ir = true;
    all.bt = true;
    all.touch = true;
    all.encoder = true;
    if (all.pins.HW_BTN2 !== 17 || all.pins.HW_BTN3 !== 48) {
        fail(`DevKit button defaults are ${all.pins.HW_BTN2} and ${all.pins.HW_BTN3}`);
    }
    if (validatePins(all) !== null) {
        fail(`default DevKit pins still clash: ${JSON.stringify(validatePins(all))}`);
    }
    const fmClash = { ...all, pins: { ...all.pins, HW_BTN2: all.pins.FM_I2S_DIN } };
    if (!validatePins(fmClash) || validatePins(fmClash).code !== 'dup') {
        fail('button 2 on the FM I2S pin was accepted');
    }
    const sdClash = { ...all, pins: { ...all.pins, HW_BTN3: all.pins.SD_MOSI } };
    if (!validatePins(sdClash) || validatePins(sdClash).code !== 'dup') {
        fail('button 3 on the SD MOSI pin was accepted');
    }
}

function assertMd5() {
    const vectors = [
        ['', 'd41d8cd98f00b204e9800998ecf8427e'],
        ['abc', '900150983cd24fb0d6963f7d28e17f72'],
        ['message digest', 'f96b697d7cb7938d525a2f31aaf161d0'],
    ];
    for (const [text, hex] of vectors) {
        const got = md5Hex(new TextEncoder().encode(text));
        if (got !== hex) fail(`md5(${JSON.stringify(text)}) ${got} != ${hex}`);
    }
}

function assertCrc() {
    const sample = Buffer.from([1, 2, 3, 4, 255, 254]);
    const py = run('python3', ['-c', 'import zlib,sys; d=bytes([1,2,3,4,255,254]); print(zlib.crc32(d, 0xFFFFFFFF) & 0xFFFFFFFF)']);
    const want = Number(py.trim());
    const got = zlibCrc32(sample, 0xffffffff);
    if (got !== want) fail(`zlib crc js ${got} python ${want}`);
}

function assertPartitions() {
    run('python3', [join(root, 'tools/ci/firmware_manifest.py'), '--check-partitions', join(root, 'partitions.csv')], { cwd: root });
}

const bin = join(tmpdir(), 'necradio-blob-dump');
run('gcc', [
    '-std=c11', '-Wall', '-Werror',
    `-I${join(root, 'components/board/include')}`,
    `-I${join(root, 'components/ui/include')}`,
    '-o', bin,
    join(root, 'webflash/test/blob_dump.c'),
]);
const dump = parseDump(run(bin, []));
assertLayout(dump);
firmwareSourceLocks();
assertBlob('jc', specJc(), dump.blobs.jc);
assertBlob('dv', specDv(), dump.blobs.dv);
assertNvs(buildKitBlob(specJc()));
assertNvs(buildKitBlob(specDv()));
assertChoices();
assertMd5();
assertCrc();
assertPartitions();
console.log('nvs ok: struct, blob, partition and pin checks match the firmware');
