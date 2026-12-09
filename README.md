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

Язык экрана и веб-интерфейса выбирается в прошивальщике (`Z-Flash.bat`, переключатель «Русский / English» справа вверху) и вшивается при сборке: `NR_LANG_EN` в `components/board/include/kit_config.h` (0 — русский, 1 — английский). Строки прошивки — макрос `TR("рус", "eng")` из `nr_lang.h`; веб-страница — `data/main.html.gz` (русская) и `data/main_en.html.gz` (английская).

Английские голосовые клипы (`data/en/`, `components/player/clips/en/`: hello, net_lost, net_ok, doorbell) сгенерированы Coqui XTTS-v2 и распространяются по лицензии Coqui Public Model License (только некоммерческое использование). В прошивку вшивается набор языка сборки (`NR_LANG_EN`): оба набора не помещаются в раздел приложения 3 МБ.

The display and web interface language is chosen in the flasher (`Прошить.bat`, "Русский / English" switch at the top right) and built into the firmware: `NR_LANG_EN` in `components/board/include/kit_config.h`. Firmware strings use `TR("ru", "en")` from `nr_lang.h`; the web page is `data/main.html.gz` (Russian) / `data/main_en.html.gz` (English).

The English voice clips (`data/en/`, `components/player/clips/en/`: hello, net_lost, net_ok, doorbell) were generated with Coqui XTTS-v2 and are under the Coqui Public Model License (non-commercial use). The firmware embeds the set for the build language (`NR_LANG_EN`): both sets do not fit the 3 MB app partition.

## Публикация новой версии

Номер версии — это git-тег. Тег `v1.2.3` собирается в GitHub Actions на ESP-IDF 5.5.6 и становится релизом **latest** с версией `1.2.3` внутри прошивки (её показывает страница обновления и экран загрузки). Сборка на компьютере через `Прошить.bat` по-прежнему ставит версию `2.1`, пока тег не задан.

Радио само сравнивает не номер, а контрольную сумму ELF: новый `NecRadio-update.bin` в latest оно предложит установить.

```
git tag v1.2.3
git push origin v1.2.3
```

Каждый push и pull request только проверяет сборку. Релиз появляется сам, только из тега вида `v1.2.3`. Репозиторий должен быть публичным, иначе радио не скачает файл.

В релизе два файла:

- `NecRadio-update.bin` — тот же адрес, что уже в радио: `https://github.com/<пользователь>/<репозиторий>/releases/latest/download/NecRadio-update.bin`. Это универсальный образ, как кнопка «Собрать bin для обновления»: пины, экран, опции и язык берутся из памяти радио (их записала полная прошивка). Отдельные файлы RU и EN этот адрес бы сломали, поэтому их нет.
- `NecRadio-full.bin` — полная прошивка для новой платы (загрузчик, таблица разделов, приложение, SPIFFS). Писать с адреса `0x0`. Настройки — текущие для JC3248 в репозитории: язык из `flash_settings.json` (русский), FM, BT, USB-флешка, ИК на GPIO44; внешний ЦАП и энкодер — как в `kit_config.h`.

Звуки `hello`, `net_lost`, `net_ok` и `doorbell` лежат в репозитории (русский и английский наборы). В сборку попадает набор из `NR_LANG_EN`, см. раздел «Язык / Language».

Ручной `tools/github_release/publish_release.ps1` тоже метит свой релиз как latest. Для обычной публикации хватает тега.

## Publishing a new version

The version number is the git tag. Tag `v1.2.3` is built on GitHub Actions with ESP-IDF 5.5.6 and published as the **latest** release, with version `1.2.3` inside the firmware (shown on the update page and the boot screen). A build on the PC via `Прошить.bat` still uses version `2.1` until a tag is set.

The radio does not compare that number. It compares the ELF checksum, so a new `NecRadio-update.bin` on latest is offered as an update.

```
git tag v1.2.3
git push origin v1.2.3
```

Every push and pull request only checks that the firmware builds. A release is created only from a tag shaped like `v1.2.3`. The repository has to be public, or the radio cannot download the file.

A release has two files:

- `NecRadio-update.bin` — the address already set on the radio: `https://github.com/<user>/<repo>/releases/latest/download/NecRadio-update.bin`. This is the universal image, same as "Build update bin": pins, panel, options and language come from the radio's memory (written there by a full flash). Separate RU and EN files would break that address, so there is one file.
- `NecRadio-full.bin` — full image for a new board (bootloader, partition table, app, SPIFFS). Flash at `0x0`. Settings are the JC3248 ones committed in the repo: language from `flash_settings.json` (Russian), FM, BT, USB drive, IR on GPIO44; external DAC and encoder as in `kit_config.h`.

The `hello`, `net_lost`, `net_ok` and `doorbell` clips are in the repository (Russian and English). The build embeds the `NR_LANG_EN` set; see Language above.

The manual `tools/github_release/publish_release.ps1` also marks its release as latest. A tag is enough for a normal publish.
