# NecRadio IDF

Новый проект на **ESP-IDF 5.x / ESP32-S3**. Arduino NecRadio Universal **не связан** с этим деревом и не меняется.

Цель: то же поведение, что у Universal (экран, веб-вкладки, источники STREAM/SD/DLNA/FM/BT, HLS, MQTT, погода), на IDF-пайплайне без Helix.

## Плата

Сейчас: **JC3248W535EN** (`NEC_BOARD_JC3248` в `components/board/include/board_select.h`). Пины как в Arduino `board_jc3248.h`.

## Сборка

Нужен установленный [ESP-IDF](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/get-started/windows-setup.html) 5.3+.

Проще всего: `Прошить.bat` (сборка + прошивка). Только сборка, из любой папки и с любого диска:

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

Язык экрана и веб-интерфейса выбирается в прошивальщике (`Прошить.bat`, переключатель «Русский / English» справа вверху) и вшивается при сборке: `NR_LANG_EN` в `components/board/include/kit_config.h` (0 — русский, 1 — английский). Строки прошивки — макрос `TR("рус", "eng")` из `nr_lang.h`; веб-страница — `data/main.html.gz` (русская) и `data/main_en.html.gz` (английская).

The display and web interface language is chosen in the flasher (`Прошить.bat`, "Русский / English" switch at the top right) and built into the firmware: `NR_LANG_EN` in `components/board/include/kit_config.h`. Firmware strings use `TR("ru", "en")` from `nr_lang.h`; the web page is `data/main.html.gz` (Russian) / `data/main_en.html.gz` (English).
