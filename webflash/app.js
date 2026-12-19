import { ESPLoader, ESPRESSIF_VID, Transport } from './vendor/esptool-bundle.js';
import { md5Hex } from './md5.js';
import { ACTIONS, JC_PIN_DEFS, PIN_DEFS, boardPins, validatePins } from './pins.js';
import { buildNvsPartition } from './nvs.js';
import { DISPLAYS, defaultChoices, kitBlobFromChoices } from './settings.js';

const STORE = 'necradio-webflash-v1';
const BT_TX = 43;
const BT_RX = 44;

const STR = {
    title: ['Прошивка из браузера', 'Flash from the browser'],
    lede: [
        'Chrome или Edge, кабель USB. ESP-IDF и исходники не нужны: страница записывает готовую прошивку и ваши настройки.',
        'Chrome or Edge, a USB cable. No ESP-IDF and no download of the project: the page writes a ready-made firmware and your settings.',
    ],
    noSerial: [
        'Этот браузер не умеет прошивать по USB. Откройте страницу в Chrome или Edge.',
        'This browser cannot flash over USB. Open the page in Chrome or Edge.',
    ],
    s1: [
        'Нужен Chrome или Edge и кабель с данными, не только зарядкой.',
        'Use Chrome or Edge and a data cable, not a charge-only cable.',
    ],
    s2: [
        'Если порт не появляется: зажмите BOOT, нажмите и отпустите RST (или переподключите USB), отпустите BOOT. Так нужно, когда прошивка держит USB как флешку.',
        'If no port appears: hold BOOT, press and release RST (or replug USB), release BOOT. That is required when the firmware is using USB as a flash drive.',
    ],
    s3: [
        'Выберите плату и настройки. Язык этой страницы — язык экрана и веб-страницы радио.',
        'Pick the board and the options. The language of this page is the language of the radio screen and its web page.',
    ],
    s4: [
        'Нажмите «Прошить» и в окне браузера выберите порт (USB JTAG, CP210, CH340).',
        'Press Flash and, in the browser window, pick the port (USB JTAG, CP210, CH340).',
    ],
    s5: [
        'Не отключайте кабель, пока полоска не дойдёт до конца. Это несколько минут.',
        'Leave the cable plugged in until the bar finishes. It takes a few minutes.',
    ],
    s6: [
        'Готово. Если настройки записаны заново, телефон подключается к Wi‑Fi NecRadio-Setup (без пароля) и открывает http://192.168.4.1',
        'Done. If settings were written, join the phone to Wi‑Fi NecRadio-Setup (no password) and open http://192.168.4.1',
    ],
    board: ['1. Плата', '1. Board'],
    boardHint: [
        'Образ рассчитан на ESP32-S3 с octal PSRAM и флешем 16 МБ, как прошивальщик на компьютере. JC3248 — экран на плате. DevKit — внешний SPI-экран.',
        'The image is built for an ESP32-S3 with octal PSRAM and 16 MB flash, same as the desktop flasher. JC3248 has the panel on the board. DevKit uses an external SPI panel.',
    ],
    btBoard: ['BT-компаньон (ESP32)', 'BT companion (ESP32)'],
    btHint: [
        'BT-компаньон — второй модуль: обычный ESP32 (не S3) с флешем 4 МБ. Подключите к компьютеру его, а не радио. Образ пишется целиком с адреса 0x0, настройки радио не нужны.',
        'The BT companion is the second module: a plain ESP32 (not S3) with 4 MB flash. Connect that module to the PC, not the radio. The image is written whole from 0x0; radio options do not apply.',
    ],
    sumBt: ['BT-компаньон, ESP32, флеш 4 МБ. Образ пишется целиком.', 'BT companion, ESP32, 4 MB flash. The whole image is written.'],
    notEsp32: [
        'Это не ESP32 ({chip}). BT-компаньон — обычный ESP32, не S3. Прошивка не записана.',
        'This is not an ESP32 ({chip}). The BT companion is a plain ESP32, not an S3. Nothing was written.',
    ],
    doneBt: [
        'Готово. BT-компаньон перезагрузился. Подключите его к радио: TX/RX по UART.',
        'Done. The BT companion has restarted. Connect it to the radio over UART (TX/RX).',
    ],
    display: ['2. Дисплей', '2. Display'],
    panel: ['Панель', 'Panel'],
    dispJc: [
        'У JC3248 экран уже на плате: AXS15231B. Список закрыт.',
        'JC3248 has its panel on the board (AXS15231B). The list is locked.',
    ],
    dispDv: [
        'Один образ на все эти панели: тип записывается в память радио.',
        'One image covers all of these panels: the type is stored in the radio’s memory.',
    ],
    invert: ['Инверсия цветов', 'Invert colours'],
    invertHint: [
        'Если цвета как на негативе. Модули одного типа бывают разные. У JC3248 галочка не действует.',
        'Tick this if the colours look like a negative. Modules of the same type differ. On JC3248 the box does nothing.',
    ],
    dac: ['3. Внешний ЦАП', '3. External DAC'],
    yes: ['Да', 'Yes'],
    no: ['Нет', 'No'],
    dacJc: [
        'JC3248: Нет — динамик на плате. Да — внешний ЦАП, пины ниже (по умолчанию BCK 9, LCK 46, DIN 14).',
        'JC3248: No = speaker on the board. Yes = external DAC, pins below (default BCK 9, LCK 46, DIN 14).',
    ],
    dacDv: [
        'DevKit: ЦАП один, BCK 41, LCK 42, DIN 40. «Да» и «Нет» звук не глушат.',
        'DevKit: one DAC, BCK 41, LCK 42, DIN 40. Both Yes and No keep the sound on.',
    ],
    enc: ['4. Энкодер', '4. Encoder'],
    mods: ['5. Модули', '5. Modules'],
    bt: ['BT-компаньон', 'BT companion'],
    usb: ['USB-флешка', 'USB drive'],
    modHint: [
        'FM — RDA5807 по I2C. BT — второй ESP32 по UART. USB выкл.: разъём остаётся портом компьютера. USB вкл.: флешка FAT32, порт пропадает, следующая прошивка только с BOOT + RST.',
        'FM is an RDA5807 on I2C. BT is a second ESP32 on UART. USB off: the connector stays a PC port. USB on: a FAT32 flash drive, the port disappears, the next flash needs BOOT + RST.',
    ],
    usbWarn: [
        'После перезагрузки этот USB-порт исчезнет, пока не зажмёте BOOT.',
        'After reboot this USB port disappears until you hold BOOT.',
    ],
    extra: ['6. Кнопки и ИК', '6. Buttons and IR'],
    btnCount: ['Кнопок', 'Buttons'],
    ir: ['ИК-пульт NEC (VS1838)', 'NEC IR remote (VS1838)'],
    btnHint: [
        'Кнопки между GPIO и GND, подтяжка внутренняя. Пины кнопок и ИК-приёмника — в блоке пинов ниже. На JC3248 кнопка 1 по умолчанию — BOOT на плате (GPIO0).',
        'Buttons go between a GPIO and GND, internal pull-up. Button and IR pins are in the pin block below. On JC3248 button 1 defaults to the BOOT key on the board (GPIO0).',
    ],
    fmI2s: ['FM-звук в ЦАП по I2S (RDA5807FP)', 'FM sound to the DAC via I2S (RDA5807FP)'],
    fmI2sHint: [
        'Только чип RDA5807FP (у M нет I2S) и только DevKit. Выкл. — аналоговый выход, как у RDA5807M.',
        'RDA5807FP only (the M has no I2S), DevKit only. Off = analog output, as on the RDA5807M.',
    ],
    pins: ['Пины DevKit (GPIO)', 'DevKit pins (GPIO)'],
    jcPins: ['Пины JC3248 (GPIO)', 'JC3248 pins (GPIO)'],
    jcNote: [
        'Экран, тач, SD, подсветка и динамик разведены на плате, их пины не меняются. Меняются только пины на разъёмах.',
        'Display, touch, SD, backlight and speaker are wired on the board and do not move. Only the header pins can change.',
    ],
    buildMerge: ['Собрать merge-bin (полная прошивка)', 'Build merge-bin (full image)'],
    buildOta: ['Собрать bin для обновления', 'Build update bin'],
    buildHint: [
        'merge-bin — один файл с адреса 0x0 с настройками выше (Wi‑Fi на радио сотрётся), для esptool или другого прошивальщика. bin для обновления — для веб-интерфейса радио: пины, экран и язык радио берёт из своей памяти.',
        'merge-bin is one file for address 0x0 with the options above (the radio Wi‑Fi is cleared), for esptool or another flasher. The update bin is for the radio web page: the radio keeps its own pins, display and language.',
    ],
    savedMerge: [
        'Сохранён {name} ({size} МБ). Записывать с адреса 0x0. В нём настройки из формы, Wi‑Fi задаётся заново.',
        'Saved {name} ({size} MB). Write it at address 0x0. It holds the options from the form; Wi‑Fi is set up again.',
    ],
    savedOta: [
        'Сохранён {name}. Загрузите его в веб-интерфейсе радио (обновление прошивки файлом).',
        'Saved {name}. Upload it on the radio web page (firmware update from a file).',
    ],
    touch: ['Тач XPT2046', 'XPT2046 touch'],
    sd: ['SD-карта', 'SD card'],
    sdBus: ['SD на своей шине SPI', 'SD on its own SPI bus'],
    sdHint: [
        'Без своей шины карта сидит на SPI экрана (общий SCK/MOSI/MISO, свой только CS). Своя шина — отдельные SCK/MOSI/MISO (SPI3).',
        'Without its own bus the card shares the display SPI (common SCK/MOSI/MISO, its own CS). Its own bus means separate SCK/MOSI/MISO (SPI3).',
    ],
    pinReset: ['По умолчанию', 'Defaults'],
    mem: ['Память', 'Memory'],
    writeSettings: [
        'Записать настройки выше. Сеть Wi‑Fi на радио сотрётся, её задают заново через NecRadio-Setup.',
        'Write the options above. The Wi‑Fi network on the radio is cleared and set up again via NecRadio-Setup.',
    ],
    keepSettings: [
        'Оставить то, что уже лежит в радио (Wi‑Fi, пины, язык). Форма выше на плату не попадёт.',
        'Keep what is already stored on the radio (Wi‑Fi, pins, language). The form above is not written to the board.',
    ],
    erase: ['Стереть всю флеш перед записью', 'Erase the whole flash first'],
    eraseHint: [
        'Стирание убирает и пользовательский раздел, который обычная прошивка не трогает. Станции из образа всё равно записываются заново.',
        'Erasing also removes the user area a normal flash leaves alone. Stations from the image are written again either way.',
    ],
    slow: ['Медленнее, но надёжнее (115200)', 'Slower, more reliable (115200)'],
    flash: ['Прошить', 'Flash'],
    foot: [
        'Прошивка с этой страницы: NecRadio-update.bin (у DevKit — NecRadio-devkit-update.bin). В образе оба голоса, русский и английский; язык речи, экрана и веб-страницы радио берёт из настроек.',
        'Firmware from this page: NecRadio-update.bin (DevKit: NecRadio-devkit-update.bin). The image holds both voices, Russian and English; the radio takes the language of voice, screen and web page from its settings.',
    ],
    pinRange: ['{name}: GPIO{gpio} вне 0…48', '{name}: GPIO{gpio} is outside 0…48'],
    pinTaken: ['{name}: GPIO{gpio} занят ({why})', '{name}: GPIO{gpio} is taken ({why})'],
    pinDup: ['GPIO{gpio} выбран дважды: {a} и {b}', 'GPIO{gpio} is used twice: {a} and {b}'],
    notReady: [
        'Образов прошивки на этой копии страницы нет. Их выкладывает сборка GitHub Actions на https://pet-nec.github.io/NecRadio-IDF-EN-RU/ после включения Pages.',
        'This copy of the page has no firmware images. GitHub Actions publishes them at https://pet-nec.github.io/NecRadio-IDF-EN-RU/ once Pages is enabled.',
    ],
    portCancel: ['Порт не выбран.', 'No port selected.'],
    notS3: ['Это не ESP32-S3 ({chip}). Прошивка не записана.', 'This is not an ESP32-S3 ({chip}). Nothing was written.'],
    flashSmall: [
        'На модуле флеш {detected}, образу нужно больше места. Запись остановлена.',
        'The module reports {detected} of flash and the image needs more. Flashing stopped.',
    ],
    flashWarn: [
        'Модуль сообщает флеш {detected}. Образ собран как 16 МБ, octal PSRAM. Запись продолжится: если плата другая, она может не загрузиться.',
        'The module reports {detected} of flash. The image is built as 16 MB, octal PSRAM. Flashing continues: a different board may not boot.',
    ],
    bootHold: [
        'Порт не ответил. Зажмите BOOT, нажмите RST, отпустите BOOT и повторите.',
        'The port did not answer. Hold BOOT, press RST, release BOOT, and try again.',
    ],
    doneKeep: [
        'Готово. Старые настройки оставлены. Радио перезагрузится в новую прошивку.',
        'Done. Previous settings were kept. The radio reboots into the new firmware.',
    ],
    doneWrite: [
        'Готово. Подключите телефон к Wi‑Fi NecRadio-Setup и откройте http://192.168.4.1',
        'Done. Join Wi‑Fi NecRadio-Setup and open http://192.168.4.1',
    ],
    doneUsb: [
        'USB-флешка включена: порт сейчас пропадёт. Следующая прошивка — с зажатым BOOT.',
        'USB drive is on: the port will now disappear. The next flash needs BOOT held.',
    ],
    sumJc: ['JC3248, экран AXS15231B, язык {lang}', 'JC3248, AXS15231B panel, language {lang}'],
    sumDv: ['DevKit, {panel}, язык {lang}', 'DevKit, {panel}, language {lang}'],
    sumWrite: ['Настройки будут записаны.', 'Settings will be written.'],
    sumKeep: ['Настройки на плате не изменятся.', 'Settings already on the board stay as they are.'],
    sumErase: ['Вся флеш будет стёрта.', 'The whole flash will be erased.'],
    dl: ['Скачивание {name}', 'Downloading {name}'],
    file: ['Запись {i} из {n}', 'Writing {i} of {n}'],
    badHash: ['Файл {name} скачался с другой контрольной суммой.', 'File {name} downloaded with a different checksum.'],
    badMagic: ['Файл {name} не похож на прошивку.', 'File {name} does not look like firmware.'],
};

let lang = 'ru';
let manifest = { ready: false };
let busy = false;
let termBuf = '';

function L(key) {
    const row = STR[key];
    return row ? row[lang === 'en' ? 1 : 0] : key;
}

function fill(key, vars) {
    return L(key).replace(/\{(\w+)\}/g, (_, k) => vars[k] ?? '');
}

function $(id) {
    return document.getElementById(id);
}

function log(line) {
    const el = $('log');
    el.textContent += (el.textContent && !el.textContent.endsWith('\n') ? '\n' : '') + line + '\n';
    el.scrollTop = el.scrollHeight;
}

function termWrite(text) {
    termBuf += text;
    const lines = termBuf.split('\n');
    termBuf = lines.pop();
    for (const line of lines) {
        if (line.trim()) log(line);
    }
}

function rebuildSelects(displayId, acts) {
    const display = $('display');
    display.replaceChildren();
    for (const d of DISPLAYS) {
        const opt = document.createElement('option');
        opt.value = d.id;
        opt.textContent = d[lang];
        display.append(opt);
    }
    if (displayId) display.value = displayId;
    for (let i = 0; i < 3; i++) {
        const sel = $(`act${i}`);
        sel.replaceChildren();
        for (const a of ACTIONS) {
            const opt = document.createElement('option');
            opt.value = a.id;
            opt.textContent = a[lang];
            sel.append(opt);
        }
        if (acts && acts[i]) sel.value = acts[i];
    }
}

function applyLang() {
    document.documentElement.lang = lang;
    document.title = `NecRadio — ${L('title')}`;
    for (const el of document.querySelectorAll('[data-i18n]')) {
        el.textContent = L(el.dataset.i18n);
    }
    $('lang-ru').classList.toggle('on', lang !== 'en');
    $('lang-en').classList.toggle('on', lang === 'en');
    const acts = [0, 1, 2].map((i) => $(`act${i}`).value);
    rebuildSelects($('display').value, acts);
    for (const d of PIN_DEFS) {
        const lab = document.querySelector(`label[data-pin="${d.key}"] span`);
        if (lab) lab.textContent = d[lang];
    }
    for (const title of document.querySelectorAll('h3[data-block]')) {
        const block = PIN_BLOCKS.find((b) => b.id === title.dataset.block);
        if (block) title.textContent = block[lang];
    }
    relabelJcPins();
    sync();
}

/* Module blocks in flash.ps1 $PinDefs order. grp '' is split: the panel
 * pins come first, then the DAC. */
const PIN_BLOCKS = [
    { id: 'display', ru: 'Экран', en: 'Display', keys: ['TFT_DC', 'TFT_CS', 'TFT_RST', 'TFT_MOSI', 'TFT_SCK', 'TFT_MISO', 'BL_PIN'] },
    { id: 'encoder', ru: 'Энкодер', en: 'Encoder', keys: ['ENC_A', 'ENC_B', 'ENC_BTN'] },
    { id: 'i2s', ru: 'ЦАП I2S', en: 'DAC I2S', keys: ['I2S_BCLK_INT', 'I2S_LRC_INT', 'I2S_DOUT_INT'] },
    { id: 'fm', ru: 'FM', en: 'FM', keys: ['FM_SDA', 'FM_SCL'] },
    { id: 'fmi2s', ru: 'FM I2S', en: 'FM I2S', keys: ['FM_I2S_DIN'] },
    { id: 'bt', ru: 'BT', en: 'BT', keys: ['BT_UART_TX', 'BT_UART_RX'] },
    { id: 'buttons', ru: 'Кнопки', en: 'Buttons', keys: ['HW_BTN1', 'HW_BTN2', 'HW_BTN3'] },
    { id: 'ir', ru: 'ИК', en: 'IR', keys: ['IR_PIN'] },
    { id: 'touch', ru: 'Тач', en: 'Touch', keys: ['T_CS', 'T_IRQ'] },
    { id: 'sd', ru: 'SD', en: 'SD', keys: ['SD_CS'] },
    { id: 'sdbus', ru: 'SD своя шина SPI', en: 'SD own SPI bus', keys: ['SD_SCK', 'SD_MOSI', 'SD_MISO'] },
];

const JC_PIN_BLOCKS = [
    { id: 'encoder', ru: 'Энкодер', en: 'Encoder', keys: ['ENC_A', 'ENC_B', 'ENC_BTN'] },
    { id: 'dac', ru: 'Внешний ЦАП', en: 'External DAC', keys: ['I2S_BCLK_EXT', 'I2S_LRC_EXT', 'I2S_DOUT_EXT'] },
    { id: 'fm', ru: 'FM', en: 'FM', keys: ['FM_SDA', 'FM_SCL'] },
    { id: 'bt', ru: 'BT', en: 'BT', keys: ['BT_UART_TX', 'BT_UART_RX'] },
    { id: 'buttons', ru: 'Кнопки', en: 'Buttons', keys: ['HW_BTN1', 'HW_BTN2', 'HW_BTN3'] },
    { id: 'ir', ru: 'ИК', en: 'IR', keys: ['IR_PIN'] },
];

function buildJcPins() {
    const grid = $('jc-pin-grid');
    const byKey = new Map(JC_PIN_DEFS.map((d) => [d.key, d]));
    for (const block of JC_PIN_BLOCKS) {
        const box = document.createElement('div');
        box.className = 'pin-block';
        box.dataset.block = block.id === 'dac' ? 'i2s' : block.id; /* colours as on DevKit */
        const title = document.createElement('h3');
        title.dataset.jcblock = block.id;
        title.textContent = block[lang];
        box.append(title);
        for (const key of block.keys) {
            const d = byKey.get(key);
            const lab = document.createElement('label');
            lab.className = 'pin';
            lab.dataset.jcpin = d.key;
            const span = document.createElement('span');
            span.textContent = d[lang];
            const input = document.createElement('input');
            input.type = 'number';
            input.min = '0';
            input.max = '48';
            input.step = '1';
            input.id = `jcpin-${d.key}`;
            input.value = String(d.def);
            lab.append(span, input);
            box.append(lab);
        }
        grid.append(box);
    }
}

function relabelJcPins() {
    for (const d of JC_PIN_DEFS) {
        const lab = document.querySelector(`label[data-jcpin="${d.key}"] span`);
        if (lab) lab.textContent = d[lang];
    }
    for (const title of document.querySelectorAll('h3[data-jcblock]')) {
        const block = JC_PIN_BLOCKS.find((b) => b.id === title.dataset.jcblock);
        if (block) title.textContent = block[lang];
    }
}

function buildPins() {
    const grid = $('pin-grid');
    const byKey = new Map(PIN_DEFS.map((d) => [d.key, d]));
    const seen = new Set();
    for (const block of PIN_BLOCKS) {
        const box = document.createElement('div');
        box.className = 'pin-block';
        box.dataset.block = block.id;
        const title = document.createElement('h3');
        title.dataset.block = block.id;
        title.textContent = block[lang];
        box.append(title);
        for (const key of block.keys) {
            const d = byKey.get(key);
            seen.add(key);
            const lab = document.createElement('label');
            lab.className = 'pin';
            lab.dataset.pin = d.key;
            const span = document.createElement('span');
            span.textContent = d[lang];
            let input;
            if (d.none) {
                /* a list: first the "no GPIO" choice (-1), then GPIO 0..48 */
                input = document.createElement('select');
                const none = document.createElement('option');
                none.value = '-1';
                none.textContent = d.none;
                input.append(none);
                for (let g = 0; g <= 48; g++) {
                    const o = document.createElement('option');
                    o.value = String(g);
                    o.textContent = String(g);
                    input.append(o);
                }
            } else {
                input = document.createElement('input');
                input.type = 'number';
                input.min = '0';
                input.max = '48';
                input.step = '1';
            }
            input.id = `pin-${d.key}`;
            input.value = String(d.def);
            lab.append(span, input);
            box.append(lab);
        }
        grid.append(box);
    }
    if (seen.size !== PIN_DEFS.length) {
        throw new Error('pin blocks do not list every pin');
    }
    const acts = $('acts');
    for (let i = 0; i < 3; i++) {
        const sel = document.createElement('select');
        sel.id = `act${i}`;
        acts.append(sel);
    }
}

function readForm() {
    const ch = defaultChoices();
    ch.lang = lang;
    ch.board = document.querySelector('input[name="board"]:checked').value;
    ch.display = $('display').value || 'ILI9341';
    ch.dac = document.querySelector('input[name="dac"]:checked').value === '1';
    ch.encoder = document.querySelector('input[name="encoder"]:checked').value === '1';
    ch.fm = $('fm').checked;
    ch.bt = $('bt').checked;
    ch.usb = $('usb').checked;
    ch.sd = $('sd').checked;
    ch.sdBus = $('sdBus').checked;
    ch.touch = $('touch').checked;
    ch.invert = $('invert').checked;
    ch.buttons = Number($('buttons').value);
    ch.acts = [0, 1, 2].map((i) => $(`act${i}`).value);
    ch.ir = $('ir').checked;
    ch.fmI2s = $('fmI2s').checked;
    ch.keep = $('keep').checked;
    ch.erase = $('erase').checked;
    ch.slow = $('slow').checked;
    for (const d of PIN_DEFS) {
        ch.pins[d.key] = Number($(`pin-${d.key}`).value);
    }
    for (const d of JC_PIN_DEFS) {
        ch.jcPins[d.key] = Number($(`jcpin-${d.key}`).value);
    }
    return ch;
}

function writePins(pins) {
    for (const d of PIN_DEFS) {
        $(`pin-${d.key}`).value = String(pins[d.key]);
    }
}

function writeJcPins(pins) {
    for (const d of JC_PIN_DEFS) {
        $(`jcpin-${d.key}`).value = String(pins[d.key] ?? d.def);
    }
}

function writeForm(ch) {
    lang = ch.lang === 'en' ? 'en' : 'ru';
    document.documentElement.lang = lang;
    document.title = `NecRadio — ${L('title')}`;
    for (const el of document.querySelectorAll('[data-i18n]')) {
        el.textContent = L(el.dataset.i18n);
    }
    $('lang-ru').classList.toggle('on', lang !== 'en');
    $('lang-en').classList.toggle('on', lang === 'en');
    document.querySelector(`input[name="board"][value="${ch.board}"]`).checked = true;
    document.querySelector(`input[name="dac"][value="${ch.dac ? '1' : '0'}"]`).checked = true;
    document.querySelector(`input[name="encoder"][value="${ch.encoder ? '1' : '0'}"]`).checked = true;
    for (const id of ['fm', 'bt', 'usb', 'sd', 'sdBus', 'touch', 'invert', 'fmI2s', 'ir', 'erase', 'slow']) {
        $(id).checked = !!ch[id];
    }
    $('keep').checked = !!ch.keep;
    $('write-settings').checked = !ch.keep;
    $('buttons').value = String(ch.buttons);
    rebuildSelects(ch.display, ch.acts);
    writePins(ch.pins);
    writeJcPins(ch.jcPins || {});
    relabelJcPins();
    for (const d of PIN_DEFS) {
        const lab = document.querySelector(`label[data-pin="${d.key}"] span`);
        if (lab) lab.textContent = d[lang];
    }
    for (const title of document.querySelectorAll('h3[data-block]')) {
        const block = PIN_BLOCKS.find((b) => b.id === title.dataset.block);
        if (block) title.textContent = block[lang];
    }
    sync();
}

function formatPinError(err, ch) {
    const bp = boardPins(ch);
    const pinTitle = (key) => {
        const d = bp.defs.find((p) => p.key === key);
        return d ? d[lang] : key;
    };
    if (err.code === 'range') return fill('pinRange', { name: pinTitle(err.key), gpio: err.gpio });
    if (err.code === 'taken') {
        const why = bp.reserved[err.gpio] ? bp.reserved[err.gpio][lang] : '';
        return fill('pinTaken', { name: pinTitle(err.key), gpio: err.gpio, why });
    }
    return fill('pinDup', { gpio: err.gpio, a: pinTitle(err.other), b: pinTitle(err.key) });
}

/* false (and the reason in the log) when the active pins clash */
function checkPins(ch) {
    const err = validatePins(ch);
    if (!err) return true;
    log(formatPinError(err, ch));
    const input = $(`${boardPins(ch).prefix}${err.key}`);
    if (input) input.focus();
    return false;
}

function sync() {
    const ch = readForm();
    const bt = ch.board === 'bt';
    for (const el of document.querySelectorAll('.radio-only')) el.hidden = bt;
    $('board-hint').hidden = bt;
    $('bt-hint').hidden = !bt;
    if (bt) {
        $('summary').textContent = L('sumBt');
        try {
            localStorage.setItem(STORE, JSON.stringify(ch));
        } catch {
            /* private mode */
        }
        return;
    }
    const dv = ch.board === 'devkit';
    $('sec-pins').hidden = !dv;
    $('sec-jcpins').hidden = dv;
    $('display').disabled = !dv;
    $('invert').disabled = !dv;
    $('buttons').disabled = false;
    $('fmI2s').disabled = !dv || !ch.fm;
    $('sdBus').disabled = !ch.sd;
    $('erase').disabled = ch.keep;
    if (ch.keep) $('erase').checked = false;
    $('usb-warn').hidden = !ch.usb;
    $('disp-note').textContent = dv ? L('dispDv') : L('dispJc');
    $('dac-note').textContent = dv ? L('dacDv') : L('dacJc');
    $('ir-text').textContent = L('ir');
    for (let i = 0; i < 3; i++) {
        $(`act${i}`).disabled = ch.buttons <= i;
    }
    const groups = {
        enc: ch.encoder, fm: ch.fm, bt: ch.bt,
        b1: ch.buttons >= 1, b2: ch.buttons >= 2, b3: ch.buttons >= 3,
        ir: ch.ir, fmi2s: ch.fm && ch.fmI2s, touch: ch.touch,
        sd: ch.sd, sdbus: ch.sd && ch.sdBus, dac: ch.dac,
    };
    for (const d of PIN_DEFS) {
        const on = !d.grp || !!groups[d.grp];
        const lab = document.querySelector(`label[data-pin="${d.key}"]`);
        lab.classList.toggle('off', !on);
        $(`pin-${d.key}`).disabled = !on;
    }
    for (const d of JC_PIN_DEFS) {
        const on = !d.grp || !!groups[d.grp];
        const lab = document.querySelector(`label[data-jcpin="${d.key}"]`);
        lab.classList.toggle('off', !on);
        $(`jcpin-${d.key}`).disabled = !on;
    }
    const panel = DISPLAYS.find((d) => d.id === ch.display);
    const head = dv
        ? fill('sumDv', { panel: panel ? panel[lang] : ch.display, lang: ch.lang === 'en' ? 'EN' : 'RU' })
        : fill('sumJc', { lang: ch.lang === 'en' ? 'EN' : 'RU' });
    const mem = ch.keep ? L('sumKeep') : L('sumWrite');
    const wipe = ch.erase && !ch.keep ? ` ${L('sumErase')}` : '';
    $('summary').textContent = `${head}. ${mem}${wipe}`;
    try {
        localStorage.setItem(STORE, JSON.stringify(ch));
    } catch {
        /* private mode */
    }
}

function loadChoices() {
    const base = defaultChoices();
    let saved = null;
    try {
        saved = JSON.parse(localStorage.getItem(STORE) || 'null');
    } catch {
        saved = null;
    }
    if (!saved) {
        base.lang = (navigator.language || '').toLowerCase().startsWith('ru') ? 'ru' : 'en';
        return base;
    }
    const pins = { ...base.pins, ...(saved.pins || {}) };
    const jcPins = { ...base.jcPins, ...(saved.jcPins || {}) };
    const acts = Array.isArray(saved.acts) && saved.acts.length === 3 ? saved.acts : base.acts;
    return { ...base, ...saved, pins, jcPins, acts };
}

async function sha256Hex(buf) {
    const dig = await crypto.subtle.digest('SHA-256', buf);
    return [...new Uint8Array(dig)].map((b) => b.toString(16).padStart(2, '0')).join('');
}

function parseSize(label) {
    const m = /^(\d+)MB$/i.exec(label || '');
    return m ? Number(m[1]) * 1024 * 1024 : 0;
}

async function fetchBin(url, name) {
    log(fill('dl', { name }));
    const res = await fetch(new URL(url, import.meta.url), { cache: 'no-cache' });
    if (!res.ok) {
        throw new Error(`${name} HTTP ${res.status}`);
    }
    const data = new Uint8Array(await res.arrayBuffer());
    const want = manifest.sha256 && manifest.sha256[name];
    if (want && (await sha256Hex(data)) !== want.toLowerCase()) {
        throw new Error(fill('badHash', { name }));
    }
    return data;
}

function setBusy(on) {
    busy = on;
    $('flash').disabled = on;
    $('build-merge').disabled = on;
    $('build-ota').disabled = on;
}

/* BT companion: a plain ESP32 with 4 MB flash. The merged Arduino image
 * (bootloader at 0x1000, partitions, app, empty NVS) goes whole to 0x0 with
 * its own flash header, as Прошить.bat -> "BT-компаньон" does. */
async function flashBt(ch) {
    if (!navigator.serial) {
        log(L('noSerial'));
        return;
    }
    const spec = manifest.files || {};
    if (!manifest.ready || !spec.bt) {
        log(L('notReady'));
        return;
    }
    let port;
    try {
        port = await navigator.serial.requestPort();
    } catch {
        log(L('portCancel'));
        return;
    }
    setBusy(true);
    $('bar').value = 0;
    const transport = new Transport(port);
    try {
        const image = await fetchBin(spec.bt, 'bt');
        if (image.length < 0x1001 || image[0x1000] !== 0xe9) {
            throw new Error(fill('badMagic', { name: 'bt' }));
        }
        const loader = new ESPLoader({
            transport,
            baudrate: ch.slow ? 115200 : 460800,
            romBaudrate: 115200,
            terminal: { clean() {}, write: termWrite, writeLine: (s) => termWrite(`${s}\n`) },
        });
        const chip = await loader.main('default_reset');
        log(chip);
        if (!loader.chip || loader.chip.CHIP_NAME !== 'ESP32') {
            throw new Error(fill('notEsp32', { chip }));
        }
        let detected;
        try {
            detected = await loader.detectFlashSize();
        } catch {
            detected = undefined;
        }
        const have = parseSize(detected);
        if (detected && have && have < image.length) {
            throw new Error(fill('flashSmall', { detected }));
        }
        await loader.writeFlash({
            fileArray: [{ data: image, address: 0 }],
            flashMode: 'keep',
            flashFreq: 'keep',
            flashSize: 'keep',
            eraseAll: false,
            compress: true,
            calculateMD5Hash: md5Hex,
            reportProgress: (index, written, total) => {
                const pct = total ? Math.round((written / total) * 100) : 0;
                $('bar').value = pct;
                $('summary').textContent = `${fill('file', { i: 1, n: 1 })} ${pct}%`;
            },
        });
        try {
            await loader.after('hard_reset');
        } catch {
            log('RST');
        }
        $('bar').value = 100;
        log(L('doneBt'));
        $('summary').textContent = L('doneBt');
    } catch (e) {
        const msg = e && e.message ? e.message : String(e);
        log(msg);
        if (/sync|timeout|packet|port/i.test(msg)) log(L('bootHold'));
    } finally {
        try { await transport.disconnect(); } catch { /* already closed */ }
        setBusy(false);
    }
}

async function flash() {
    if (busy) return;
    sync();
    const ch = readForm();
    if (ch.board === 'bt') {
        await flashBt(ch);
        return;
    }
    if (!checkPins(ch)) {
        return;
    }
    if (!navigator.serial) {
        log(L('noSerial'));
        return;
    }
    if (!manifest.ready) {
        log(L('notReady'));
        return;
    }
    let port;
    try {
        port = await navigator.serial.requestPort();
    } catch {
        log(L('portCancel'));
        return;
    }
    setBusy(true);
    $('bar').value = 0;
    const transport = new Transport(port);
    try {
        const files = await collectFiles(ch);
        const info = port.getInfo ? port.getInfo() : {};
        const nativeUsb = info.usbVendorId === ESPRESSIF_VID;
        const baud = ch.slow || nativeUsb ? 115200 : 460800;
        const loader = new ESPLoader({
            transport,
            baudrate: baud,
            romBaudrate: 115200,
            terminal: { clean() {}, write: termWrite, writeLine: (s) => termWrite(`${s}\n`) },
        });
        const chip = await loader.main('default_reset');
        log(chip);
        if (!String(chip).toLowerCase().includes('esp32-s3')) {
            throw new Error(fill('notS3', { chip }));
        }
        let detected;
        try {
            detected = await loader.detectFlashSize();
        } catch {
            detected = undefined;
        }
        const need = files.list.reduce((end, f) => Math.max(end, f.address + f.data.length), 0);
        const have = parseSize(detected);
        if (detected && have && have < need) {
            throw new Error(fill('flashSmall', { detected }));
        }
        if (detected && detected !== '16MB') {
            log(fill('flashWarn', { detected }));
        }
        const images = files.list;
        await loader.writeFlash({
            fileArray: images,
            flashMode: manifest.flashMode || 'qio',
            flashFreq: manifest.flashFreq || '80m',
            flashSize: manifest.flashSize || '16MB',
            eraseAll: ch.erase && !ch.keep,
            compress: true,
            calculateMD5Hash: md5Hex,
            reportProgress: (index, written, total) => {
                const pct = total ? Math.round((written / total) * 100) : 0;
                $('bar').value = pct;
                $('summary').textContent = `${fill('file', { i: index + 1, n: images.length })} ${pct}%`;
            },
        });
        try {
            await loader.after('hard_reset');
        } catch {
            log('RST');
        }
        $('bar').value = 100;
        const lines = [ch.keep ? L('doneKeep') : L('doneWrite')];
        if (ch.usb && !ch.keep) lines.push(L('doneUsb'));
        for (const line of lines) log(line);
        $('summary').textContent = lines.join(' ');
    } catch (e) {
        const msg = e && e.message ? e.message : String(e);
        log(msg);
        if (/sync|timeout|packet|port/i.test(msg)) log(L('bootHold'));
    } finally {
        try { await transport.disconnect(); } catch { /* already closed */ }
        setBusy(false);
    }
}

async function collectFiles(ch, withNvs = !ch.keep) {
    const off = manifest.offsets || {};
    if (!off.nvsSize || !off.otadataSize || !manifest.files) {
        throw new Error(L('notReady'));
    }
    const spec = manifest.files;
    const key = appKey(ch);
    const [boot, part, app, spiffs] = await Promise.all([
        fetchBin(spec.bootloader, 'bootloader'),
        fetchBin(spec.partition, 'partition'),
        fetchBin(spec[key], key),
        fetchBin(spec.spiffs, 'spiffs'),
    ]);
    if (boot[0] !== 0xe9 || app[0] !== 0xe9) {
        throw new Error(fill('badMagic', { name: 'app' }));
    }
    if (part[0] !== 0xaa || part[1] !== 0x50) {
        throw new Error(fill('badMagic', { name: 'partition' }));
    }
    if (app.length > off.appSize || spiffs.length > off.spiffsSize) {
        throw new Error(fill('badMagic', { name: 'size' }));
    }
    /* Built-in hourly chimes (read-only FAT, partition "storage"), when the build has them. */
    const storage = spec.storage && off.storageSize ? await fetchBin(spec.storage, 'storage') : null;
    if (storage && storage.length > off.storageSize) {
        throw new Error(fill('badMagic', { name: 'storage' }));
    }
    /* Erased otadata boots the first OTA slot. The new app is written there,
     * so a radio that was running from the second slot still starts this image.
     * NVS is a separate region: skipping it keeps Wi-Fi and the old kit. */
    const otadata = new Uint8Array(off.otadataSize);
    otadata.fill(0xff);
    const list = [
        { data: boot, address: off.bootloader },
        { data: part, address: off.partition },
        { data: otadata, address: off.otadata },
        { data: app, address: off.app },
        { data: spiffs, address: off.spiffs },
    ];
    if (storage) {
        list.push({ data: storage, address: off.storage });
    }
    if (withNvs) {
        const nvs = buildNvsPartition(kitBlobFromChoices(ch), off.nvsSize);
        list.push({ data: nvs, address: off.nvs });
    }
    list.sort((a, b) => a.address - b.address);
    return { list, spiffs };
}

/* One universal app per board: both voices are in it, the language goes into NVS. */
function appKey(ch) {
    return ch.board === 'devkit' ? 'devkit' : 'jc3248';
}

function saveFile(data, name) {
    const url = URL.createObjectURL(new Blob([data], { type: 'application/octet-stream' }));
    const a = document.createElement('a');
    a.href = url;
    a.download = name;
    document.body.append(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 10000);
}

/* What flash.ps1 "Собрать merge-bin" gives: one image for 0x0. Gaps are 0xFF, as in
 * esptool merge_bin. The page images are universal, so the kit always goes into NVS
 * (without it the radio would start on build defaults). */
async function buildMerge() {
    if (busy) return;
    sync();
    const ch = readForm();
    if (ch.board === 'bt' || !checkPins(ch)) return;
    if (!manifest.ready) {
        log(L('notReady'));
        return;
    }
    setBusy(true);
    try {
        const { list } = await collectFiles(ch, true);
        let end = 0;
        for (const f of list) end = Math.max(end, f.address + f.data.length);
        const image = new Uint8Array(end);
        image.fill(0xff);
        for (const f of list) image.set(f.data, f.address);
        const name = `NecRadio-${ch.board === 'devkit' ? 'devkit' : 'jc3248'}${ch.lang === 'en' ? '-en' : ''}-merged.bin`;
        saveFile(image, name);
        const msg = fill('savedMerge', { name, size: (end / 1048576).toFixed(1) });
        log(msg);
        $('summary').textContent = msg;
    } catch (e) {
        log(e && e.message ? e.message : String(e));
    } finally {
        setBusy(false);
    }
}

/* What flash.ps1 "Собрать bin для обновления" gives: the universal update image for
 * this board and language, under the release name the radio expects. */
async function buildOta() {
    if (busy) return;
    sync();
    const ch = readForm();
    if (ch.board === 'bt') return;
    if (!manifest.ready || !manifest.files) {
        log(L('notReady'));
        return;
    }
    setBusy(true);
    try {
        const key = appKey(ch);
        const rel = manifest.files[key];
        const app = await fetchBin(rel, key);
        if (app[0] !== 0xe9) {
            throw new Error(fill('badMagic', { name: key }));
        }
        const name = String(rel).split('/').pop() || `${key}.bin`;
        saveFile(app, name);
        const msg = fill('savedOta', { name });
        log(msg);
        $('summary').textContent = msg;
    } catch (e) {
        log(e && e.message ? e.message : String(e));
    } finally {
        setBusy(false);
    }
}

async function loadManifest() {
    try {
        const res = await fetch(new URL('firmware.json', import.meta.url), { cache: 'no-cache' });
        if (res.ok) manifest = await res.json();
    } catch {
        manifest = { ready: false };
    }
    const ver = $('foot-ver');
    if (manifest.ready) {
        ver.textContent = manifest.version ? `· ${manifest.version}` : '';
    }
}

function main() {
    buildPins();
    buildJcPins();
    if (!navigator.serial) $('no-serial').hidden = false;
    writeForm(loadChoices());
    $('cfg').addEventListener('change', (ev) => {
        if (ev.target.id === 'bt' && ev.target.checked) {
            $('pin-BT_UART_TX').value = String(BT_TX);
            $('pin-BT_UART_RX').value = String(BT_RX);
        }
        if (ev.target.id === 'keep' && ev.target.checked) $('erase').checked = false;
        sync();
    });
    $('cfg').addEventListener('input', () => sync());
    $('lang-ru').addEventListener('click', () => { lang = 'ru'; applyLang(); });
    $('lang-en').addEventListener('click', () => { lang = 'en'; applyLang(); });
    $('pin-reset').addEventListener('click', () => {
        const fresh = defaultChoices();
        writePins(fresh.pins);
        sync();
    });
    $('jc-pin-reset').addEventListener('click', () => {
        writeJcPins(defaultChoices().jcPins);
        sync();
    });
    $('flash').addEventListener('click', () => { flash(); });
    $('build-merge').addEventListener('click', () => { buildMerge(); });
    $('build-ota').addEventListener('click', () => { buildOta(); });
    loadManifest();
}

main();
