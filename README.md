# NecRadio IDF

Новый проект на **ESP-IDF 5.x / ESP32-S3**. Arduino NecRadio Universal **не связан** с этим деревом и не меняется.


Цель: то же поведение, что у Universal (экран, веб-вкладки, источники STREAM/SD/DLNA/FM/BT, HLS, MQTT, погода), на IDF-пайплайне без Helix.

## Плата

Сейчас:
**JC3248W535EN**.  
**ESP32-S3-DevKit**. 

## Сборка

Нужен установленный [ESP-IDF](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/get-started/windows-setup.html) 5.3+.

Проще всего: `Z-Flash.bat` (сборка + прошивка). Только сборка, из любой папки и с любого диска:

```
powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1          # лог: build\build.log
powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 -Clean   # чистая сборка
```

Вручную из консоли ESP-IDF:

```
idf.py set-target esp32s3
idf.py build
idf.py -p COMx flash monitor
```

Tools Arduino: USB CDC / Hardware CDC and JTAG. Здесь то же: `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG`.

## Состояние

Пины JC3248 + загрузка экрана AXS15231B QSPI (480×320, rotation 3). Дальше I2S + HTTPS HLS (Relax FM), затем веб и модули из `components/app/include/app_features.h`.

## Язык / Language

Язык экрана и веб-интерфейса выбирается в прошивальщике (`Z-Flash.bat`, переключатель «Русский / English» справа вверху) и вшивается при сборке: `NR_LANG_EN` в `components/board/include/kit_config.h` (0 — русский, 1 — английский). Строки прошивки — макрос `TR("рус", "eng")` из `nr_lang.h`; веб-страница — `data/main.html.gz` (русская) и `data/main_en.html.gz` (английская). Универсальный образ (обновление и прошивка из браузера) язык из файла не берёт: радио читает его из своей памяти.

Английские голосовые клипы (`data/en/`, `components/player/clips/en/`: hello, net_lost, net_ok, doorbell) сгенерированы Coqui XTTS-v2 и распространяются по лицензии Coqui Public Model License (только некоммерческое использование). В прошивку вшивается набор языка сборки (`NR_LANG_EN`): оба набора не помещаются в раздел приложения 3 МБ.

The display and web interface language is chosen in the flasher (`Z-Flash.bat`, "Русский / English" switch at the top right) and built into the firmware: `NR_LANG_EN` in `components/board/include/kit_config.h`. Firmware strings use `TR("ru", "en")` from `nr_lang.h`; the web page is `data/main.html.gz` (Russian) / `data/main_en.html.gz` (English). A universal image (OTA, and the browser flasher) does not take the language from that file: the radio reads it from its own memory. The spoken clips are the exception: they are chosen when that image is built, so English is a separate file.

## Прошивка из браузера

Страница: **https://pet-nec.github.io/NecRadio-IDF-EN-RU/**

Нужен Chrome или Edge (в Firefox нет Web Serial) и кабель USB с данными. ESP-IDF и скачивание проекта не нужны.

1. Откройте страницу. Если порт не появляется, зажмите BOOT, нажмите и отпустите RST, отпустите BOOT. Так бывает, когда текущая прошивка заняла USB под флешку.
2. Выберите плату: **JC3248W535EN** или **ESP32-S3 DevKit** с внешним SPI-экраном. Дальше те же пункты, что в `Z-Flash.bat`: язык страницы (он же язык радио), ЦАП, энкодер, FM, BT, USB-флешка, ИК, а на DevKit ещё дисплей, инверсия, кнопки и их действия, FM по I2S и пины.
3. «Прошить» и в окне браузера выберите порт. Не отключайте кабель, пока запись не кончится.
4. Если настройки записаны заново, телефон подключается к Wi‑Fi **NecRadio-Setup** (без пароля) и открывает http://192.168.4.1 . «Оставить то, что уже лежит в радио» не трогает Wi‑Fi и старый набор пинов. «Стереть всю флеш» очищает и пользовательский раздел.

Образ один на плату. Пины, тип экрана DevKit, язык и галочки пишутся в память радио (раздел `nvs`, пространство `kit`, ключ `cfg`) вместе с универсальной прошивкой: та же, что радио само скачивает как `NecRadio-update.bin`. Отдельной сборки на каждую галочку нет. Плата BT-компаньон (не S3) в эту страницу не входит: для неё по-прежнему `Z-Flash.bat`.

Один раз в репозитории: **Settings → Pages → Build and deployment → Source: GitHub Actions**. После этого push в `main` (и тег `v1.2.3`) сам выкладывает страницу и образы. Пока источник не переключён, страница по ссылке пустая.

## Browser flashing

Page: **https://pet-nec.github.io/NecRadio-IDF-EN-RU/**

Chrome or Edge (Firefox has no Web Serial) and a USB data cable. ESP-IDF and a copy of the project are not required.

1. Open the page. If no port appears, hold BOOT, press and release RST, release BOOT. That is what happens when the current firmware is using USB as a flash drive.
2. Pick the board: **JC3248W535EN** or an **ESP32-S3 DevKit** with an external SPI panel. The rest matches `Z-Flash.bat`: the page language (also the radio language), DAC, encoder, FM, BT, USB drive, IR, and on a DevKit the display, colour invert, buttons and their actions, FM over I2S, and pins.
3. Press Flash and pick the port in the browser window. Leave the cable in until the write finishes.
4. If settings were written, join Wi‑Fi **NecRadio-Setup** (no password) and open http://192.168.4.1 . "Keep what is already stored" leaves Wi‑Fi and the previous pins alone. "Erase the whole flash" also clears the user area.

There is one image per board. Pins, the DevKit panel, language and the checkboxes are written into the radio (the `nvs` partition, namespace `kit`, key `cfg`) together with the universal firmware: the same file a radio downloads as `NecRadio-update.bin`. There is no separate build for every checkbox. The BT companion board (not an S3) is not on this page; `Z-Flash.bat` still flashes that.

Once, in the repository: **Settings → Pages → Build and deployment → Source: GitHub Actions**. After that, a push to `main` (and a `v1.2.3` tag) publishes the page and the images. Until the source is switched, the link above is empty.

The English voice clips (`data/en/`, `components/player/clips/en/`: hello, net_lost, net_ok, doorbell) were generated with Coqui XTTS-v2 and are under the Coqui Public Model License (non-commercial use). The firmware embeds the set for the build language (`NR_LANG_EN`): both sets do not fit the 3 MB app partition.

## Публикация новой версии

Номер версии — это git-тег. Тег `v1.2.3` собирается в GitHub Actions на ESP-IDF 5.5.6 и становится релизом **latest** с версией `1.2.3` внутри прошивки (её показывает страница обновления и экран загрузки). Сборка на компьютере через `Прошить.bat` по-прежнему ставит версию `2.1`, пока тег не задан.

Радио само сравнивает не номер, а контрольную сумму ELF: новый `NecRadio-update.bin` в latest оно предложит установить.

```
git tag v1.2.3
git push origin v1.2.3
```

Каждый push и pull request проверяет сборку. Push в `main` ещё выкладывает страницу прошивки. Релиз появляется сам, только из тега вида `v1.2.3`. Репозиторий должен быть публичным, иначе радио не скачает файл.

В релизе:

- `NecRadio-update.bin` — тот же адрес, что уже в радио: `https://github.com/<пользователь>/<репозиторий>/releases/latest/download/NecRadio-update.bin`. Это универсальный образ, как кнопка «Собрать bin для обновления»: пины, экран, опции и язык берутся из памяти радио (их записала полная прошивка). Отдельные файлы RU и EN этот адрес бы сломали, поэтому их нет.
- `NecRadio-full.bin` — полная прошивка для новой платы JC3248 (загрузчик, таблица разделов, приложение, SPIFFS). Писать с адреса `0x0`. Настройки — текущие для JC3248 в репозитории: язык из `flash_settings.json` (русский), FM, BT, USB-флешка, ИК на GPIO44; внешний ЦАП и энкодер — как в `kit_config.h`.
- `NecRadio-devkit-update.bin` — универсальный образ ESP32-S3 DevKit. Панель и пины этот файл не зашивает: их пишет страница из браузера.
- `bootloader.bin`, `partition-table.bin`, `spiffs.bin` — части полной записи. Страница берёт их не из релиза (у файла релиза нет заголовка CORS), а с GitHub Pages, из той же сборки.

Звуки `hello`, `net_lost`, `net_ok` и `doorbell` лежат в репозитории (русский и английский наборы). В сборку попадает набор из `NR_LANG_EN`, см. раздел «Язык / Language».

Ручной `tools/github_release/publish_release.ps1` тоже метит свой релиз как latest. Для обычной публикации хватает тега.

## Publishing a new version

The version number is the git tag. Tag `v1.2.3` is built on GitHub Actions with ESP-IDF 5.5.6 and published as the **latest** release, with version `1.2.3` inside the firmware (shown on the update page and the boot screen). A build on the PC via `Прошить.bat` still uses version `2.1` until a tag is set.

The radio does not compare that number. It compares the ELF checksum, so a new `NecRadio-update.bin` on latest is offered as an update.

```
git tag v1.2.3
git push origin v1.2.3
```

Every push and pull request checks that the firmware builds. A push to `main` also publishes the flash page. A release is created only from a tag shaped like `v1.2.3`. The repository has to be public, or the radio cannot download the file.

A release contains:

- `NecRadio-update.bin` — the address already set on the radio: `https://github.com/<user>/<repo>/releases/latest/download/NecRadio-update.bin`. This is the universal image, same as "Build update bin": pins, panel, options and language come from the radio's memory (written there by a full flash). Separate RU and EN files would break that address, so there is one file.
- `NecRadio-full.bin` — full image for a new JC3248 (bootloader, partition table, app, SPIFFS). Flash at `0x0`. Settings are the JC3248 ones committed in the repo: language from `flash_settings.json` (Russian), FM, BT, USB drive, IR on GPIO44; external DAC and encoder as in `kit_config.h`.
- `NecRadio-devkit-update.bin` — universal image for an ESP32-S3 DevKit. That file does not bake in the panel or the pins; the browser page writes them.
- `bootloader.bin`, `partition-table.bin`, `spiffs.bin` — pieces of a full write. The page does not download these from the release (a release file has no CORS header). It loads the copies GitHub Pages got from the same build.

The `hello`, `net_lost`, `net_ok` and `doorbell` clips are in the repository (Russian and English). The build embeds the `NR_LANG_EN` set; see Language above.

The manual `tools/github_release/publish_release.ps1` also marks its release as latest. A tag is enough for a normal publish.
