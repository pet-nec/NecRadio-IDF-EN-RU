# NecRadio IDF

Новый проект на **ESP-IDF 5.x / ESP32-S3**. Arduino NecRadio Universal **не связан** с этим деревом и не меняется.


Цель: то же поведение, что у Universal (экран, веб-вкладки, источники STREAM/SD/DLNA/FM/BT, HLS, MQTT, погода), на IDF-пайплайне без Helix.

## Плата

Сейчас:
**JC3248W535EN**.  
**ESP32-S3-DevKit**.

##Ссылка на прошивальщик
https://pet-nec.github.io/NecRadio-IDF-EN-RU/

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

Образ один на плату и язык. Пины, тип экрана DevKit и галочки пишутся в память радио (раздел `nvs`, пространство `kit`, ключ `cfg`). Голос вшит при сборке, оба языка в раздел 3 МБ не входят, поэтому у английского отдельный файл: `NecRadio-update-en.bin` и `NecRadio-devkit-update-en.bin`. Русские имена прежние (`NecRadio-update.bin`, `NecRadio-devkit-update.bin`), уже прошитые радио продолжают обновляться. Если в адресе обновления указан файл релиза GitHub из этих четырёх, радио само подставляет файл своей платы и своего языка. Адрес папки на компьютере и любой другой файл не меняются. Плата BT-компаньон (не S3) в эту страницу не входит: для неё по-прежнему `Z-Flash.bat`.

Один раз в репозитории: **Settings → Pages → Build and deployment → Source: GitHub Actions**. После этого push в `main` (и тег `v2.2`) сам выкладывает страницу и образы. Пока источник не переключён, страница по ссылке пустая.

## Browser flashing

Page: **https://pet-nec.github.io/NecRadio-IDF-EN-RU/**

Chrome or Edge (Firefox has no Web Serial) and a USB data cable. ESP-IDF and a copy of the project are not required.

1. Open the page. If no port appears, hold BOOT, press and release RST, release BOOT. That is what happens when the current firmware is using USB as a flash drive.
2. Pick the board: **JC3248W535EN** or an **ESP32-S3 DevKit** with an external SPI panel. The rest matches `Z-Flash.bat`: the page language (also the radio language), DAC, encoder, FM, BT, USB drive, IR, and on a DevKit the display, colour invert, buttons and their actions, FM over I2S, and pins.
3. Press Flash and pick the port in the browser window. Leave the cable in until the write finishes.
4. If settings were written, join Wi‑Fi **NecRadio-Setup** (no password) and open http://192.168.4.1 . "Keep what is already stored" leaves Wi‑Fi and the previous pins alone. "Erase the whole flash" also clears the user area.

There is one image per board and language. Pins, the DevKit panel and the checkboxes are written into the radio (the `nvs` partition, namespace `kit`, key `cfg`). The voice is chosen at build time, and both languages do not fit the 3 MB app slot, so English is a separate file: `NecRadio-update-en.bin` and `NecRadio-devkit-update-en.bin`. The Russian names stay `NecRadio-update.bin` and `NecRadio-devkit-update.bin`, so radios already in use keep updating. If the saved update address is one of those four GitHub release files, the radio requests the file for its own board and language. A folder on a PC, and any other filename, is left as saved. The BT companion board (not an S3) is not on this page; `Z-Flash.bat` still flashes that.

Once, in the repository: **Settings → Pages → Build and deployment → Source: GitHub Actions**. After that, a push to `main` (and a `v2.2` tag) publishes the page and the images. Until the source is switched, the link above is empty.

The English voice clips (`data/en/`, `components/player/clips/en/`: hello, net_lost, net_ok, doorbell) were generated with Coqui XTTS-v2 and are under the Coqui Public Model License (non-commercial use). The firmware embeds the set for the build language (`NR_LANG_EN`): both sets do not fit the 3 MB app partition.

## Как опубликовать с компьютера

Два файла в корне. Один раз в папке проекта выполните `git pull`. Дальше хватает двойного щелчка.

`publish.bat` ничего не спрашивает. Если правок нет, пишет «Изменений нет» и останавливается. Если есть, сам составляет сообщение «Обновление дата время», показывает список добавленных, изменённых и удалённых файлов, подтягивает `main`, делает коммит и отправляет его на GitHub. Actions собирает прошивку и обновляет страницу https://pet-nec.github.io/NecRadio-IDF-EN-RU/ .

`release.bat` выпускает версию. Берёт последний тег вида `v2.1` (если тегов ещё нет — номер `2.1` из исходников) и предлагает следующий: `2.1` становится `2.2`, последнее число увеличивается на один. Enter принимает предложение, можно ввести другой номер. Несохранённые правки сначала публикуются через `publish.bat`. Затем номер записывается в `CMakeLists.txt` и `FW_VERSION` и уходит тег `v2.2`. По тегу `v2.2` или `v2.2.0` Actions создаёт релиз **latest**. Уже существующий тег не перезаписывается. Токен из `tools/github_release/publish_release.ps1` не читается: релиз собирает GitHub.

Сейчас на GitHub нет тегов и релизов. Номер `2.1` в исходниках — запасной, для сборки на компьютере без тега.

## Публикация новой версии

Номер версии — это git-тег. Тег `v2.2` или `v2.2.0` собирается в GitHub Actions на ESP-IDF 5.5.6 и становится релизом **latest** с той же версией внутри прошивки (её показывает страница обновления и экран загрузки). Сборка на компьютере через `Прошить.bat` ставит номер из `CMakeLists.txt` и `FW_VERSION` (сейчас `2.1`). `release.bat` меняет этот номер, когда выпускает версию.

Радио само сравнивает не номер, а контрольную сумму ELF: новый `NecRadio-update.bin` в latest оно предложит установить.

```
git tag v2.2
git push origin v2.2
```

Каждый push и pull request проверяет сборку. Push в `main` ещё выкладывает страницу прошивки. Релиз появляется сам, только из тега вида `v2.2` или `v2.2.0`. Репозиторий должен быть публичным, иначе радио не скачает файл.

В релизе:

- `NecRadio-update.bin` — тот же адрес, что уже в радио: `https://github.com/<пользователь>/<репозиторий>/releases/latest/download/NecRadio-update.bin`. Универсальный образ JC3248 с русской речью. Пины, экран, опции и язык текста берутся из памяти радио. Голос — русский, он вшит при сборке.
- `NecRadio-update-en.bin` — тот же образ с английской речью. Английское радио, у которого в адресе один из четырёх файлов релиза, скачивает его само.
- `NecRadio-full.bin` / `NecRadio-full-en.bin` — полная прошивка JC3248 (русский / английский): загрузчик, таблица разделов, приложение, SPIFFS. Писать с адреса `0x0`.
- `NecRadio-devkit-update.bin` / `NecRadio-devkit-update-en.bin` — универсальные образы ESP32-S3 DevKit, русская и английская речь. Панель и пины пишет страница из браузера.
- `bootloader.bin`, `partition-table.bin`, `spiffs.bin` — части полной записи. Страница берёт их не из релиза (у файла релиза нет заголовка CORS), а с GitHub Pages, из той же сборки.

Звуки `hello`, `net_lost`, `net_ok` и `doorbell` лежат в репозитории (русский и английский наборы). В сборку попадает набор из `NR_LANG_EN`, см. раздел «Язык / Language».

Ручной `tools/github_release/publish_release.ps1` тоже метит свой релиз как latest. Для обычной публикации хватает тега.

## Publishing a new version

Double-click `publish.bat` in the project folder (after one `git pull` the first time). It asks nothing: if there are no local changes it says so and stops; otherwise it commits them with an automatic message, pushes `main`, and the firmware and the site rebuild. `release.bat` offers the next version (Enter accepts it, for example `2.1` then `2.2`), publishes any uncommitted changes first, and pushes tag `v2.2`, which is what makes GitHub Actions publish a **latest** release. The old `publish_release.ps1` uploads one local file with a token; these two files do not read that token.

The version number is the git tag. Tag `v2.2` or `v2.2.0` is built on GitHub Actions with ESP-IDF 5.5.6 and published as the **latest** release, with that version inside the firmware (shown on the update page and the boot screen). A build on the PC via `Прошить.bat` uses the number in `CMakeLists.txt` and `FW_VERSION` (currently `2.1`). `release.bat` updates that number when it publishes a version.

The radio does not compare that number. It compares the ELF checksum, so a new `NecRadio-update.bin` on latest is offered as an update.

```
git tag v2.2
git push origin v2.2
```

Every push and pull request checks that the firmware builds. A push to `main` also publishes the flash page. A release is created only from a tag shaped like `v2.2` or `v2.2.0`. The repository has to be public, or the radio cannot download the file.

A release contains:

- `NecRadio-update.bin` — the address already set on the radio: `https://github.com/<user>/<repo>/releases/latest/download/NecRadio-update.bin`. Universal JC3248 image with Russian voice. Pins, panel, options and the on-screen language come from the radio's memory. The voice is Russian, chosen when the image was built.
- `NecRadio-update-en.bin` — the same image with English voice. An English radio whose address is one of the four release files downloads this by itself.
- `NecRadio-full.bin` / `NecRadio-full-en.bin` — full JC3248 image (Russian / English): bootloader, partition table, app, SPIFFS. Flash at `0x0`.
- `NecRadio-devkit-update.bin` / `NecRadio-devkit-update-en.bin` — universal ESP32-S3 DevKit images, Russian and English voice. The browser page writes the panel and the pins.
- `bootloader.bin`, `partition-table.bin`, `spiffs.bin` — pieces of a full write. The page does not download these from the release (a release file has no CORS header). It loads the copies GitHub Pages got from the same build.

The `hello`, `net_lost`, `net_ok` and `doorbell` clips are in the repository (Russian and English). The build embeds the `NR_LANG_EN` set; see Language above.

The manual `tools/github_release/publish_release.ps1` also marks its release as latest. A tag is enough for a normal publish.
