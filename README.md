# NecRadio IDF

A new project on **ESP-IDF 5.x / ESP32-S3**. The Arduino NecRadio Universal tree is a separate project and is left unchanged.

The goal is the same behaviour as Universal — the display, the web tabs, and the sources STREAM, SD, DLNA, FM and BT, plus HLS, MQTT and weather — on the IDF pipeline, without Helix.

## Flasher

https://pet-nec.github.io/NecRadio-IDF-EN-RU/

## Boards

- **JC3248W535EN**
- **ESP32-S3 DevKit** with an external SPI panel

## Build

[ESP-IDF](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/get-started/windows-setup.html) 5.3 or newer is required. GitHub Actions builds with ESP-IDF 5.5.6.

The simplest path is `Z-Flash.bat` (build and flash). To build only, from any folder and any drive:

```
powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1          # log: build\build.log
powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 -Clean   # clean build
```

From an ESP-IDF console:

```
idf.py set-target esp32s3
idf.py build
idf.py -p COMx flash monitor
```

The console is USB CDC / Hardware CDC and JTAG, the same choice as in the Arduino IDE Tools menu: `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG`.

## Status

JC3248 pins and the AXS15231B QSPI panel bring-up are in place (480×320, rotation 3). Next is I2S and HTTPS HLS (Relax FM), then the web UI and the modules listed in `components/app/include/app_features.h`.

## Language

The display and web language is chosen in the flasher (`Z-Flash.bat`, the «Русский / English» switch at the top right) and compiled in: `NR_LANG_EN` in `components/board/include/kit_config.h` (`0` Russian, `1` English). Firmware strings use the `TR(ru, en)` macro from `nr_lang.h`. The web page is `data/main.html.gz` (Russian) and `data/main_en.html.gz` (English).

A universal image (OTA, and the browser flasher) does not take the on-screen language from that file. The radio reads it from its own memory. Spoken clips are the exception: they are chosen when the image is built, so English is a separate file.

The English voice clips (`data/en/` and `components/player/clips/en/`: hello, net_lost, net_ok, doorbell) were generated with Coqui XTTS-v2 and are distributed under the Coqui Public Model License (non-commercial use only). The firmware embeds both sets (5 MB application slots on the 16 MB flash) and plays the one of the radio's language, kept in NVS like the screen language. The same four clips also exist in Russian (`data/` and `components/player/clips/`).

## Browser flashing

Page: **https://pet-nec.github.io/NecRadio-IDF-EN-RU/**

Chrome or Edge is required (Firefox has no Web Serial), plus a USB cable that carries data. ESP-IDF and a copy of the project are not required.

1. Open the page. If no port appears, hold BOOT, press and release RST, then release BOOT. That is what happens when the current firmware is using USB as a flash drive.
2. Pick the board: **JC3248W535EN**, or an **ESP32-S3 DevKit** with an external SPI panel. The rest matches `Z-Flash.bat`: the page language (also the radio's language), DAC, encoder, FM, BT, USB drive, IR, and on a DevKit also the display, colour invert, buttons and their actions, FM over I2S, and the pins.
3. Press Flash and pick the port in the browser window. Leave the cable connected until the write finishes.
4. If the settings were written again, join the open Wi‑Fi **NecRadio-Setup** and open http://192.168.4.1 . "Keep what is already stored" leaves Wi‑Fi and the previous pins alone. "Erase the whole flash" also clears the user area.

There is one image per board: `NecRadio-update.bin` and `NecRadio-devkit-update.bin`. Both voices (Russian and English) are in it. Pins, the DevKit panel type, the checkboxes and the language are written into the radio (partition `nvs`, namespace `kit`, key `cfg`), and the radio speaks and shows that language. `NecRadio-update-en.bin` and `NecRadio-devkit-update-en.bin` are still published as byte copies, because English radios on 2.8.7 and older request them. If the saved update address is one of those four GitHub release files, the radio requests the file for its own board. A folder on a PC, and any other filename, is left as saved. The BT companion board (not an S3) is not on this page; `Z-Flash.bat` still flashes it.

Once, in the repository: **Settings → Pages → Build and deployment → Source: GitHub Actions**. After that, a push to `main` and a version tag such as `v2.2` publish the page and the images. Until that source is selected, the link above is empty.

## Releases and updates

A push to `main`, and every pull request, builds the firmware on GitHub Actions. A push to `main` also publishes the flash page on GitHub Pages.

A version tag such as `v2.2` or `v2.2.0` is built with ESP-IDF 5.5.6 and published as the **latest** GitHub release. That release is what over-the-air update uses. The address already set on the radio is:

https://github.com/pet-nec/NecRadio-IDF-EN-RU/releases/latest/download/NecRadio-update.bin

The version string inside the firmware (shown on the update page and the boot screen) is the tag without the leading `v`. The radio does not compare that number. It compares the ELF checksum, so a new `NecRadio-update.bin` on latest is offered as an update. A build on the PC (`Z-Flash.bat` / `Прошить.bat`) uses the number in `CMakeLists.txt` and `FW_VERSION` (currently `2.1`) when no release tag is set. The repository has to be public, or the radio cannot download the file.

```
git tag v2.2
git push origin v2.2
```

A release contains:

- `NecRadio-update.bin` — JC3248 web/OTA update with both voices. Pins, panel, options and the language (voice, screen, web page) come from the radio's memory. The radio keeps using `releases/latest/download/NecRadio-update.bin`.
- `NecRadio-update-en.bin` — a byte copy of `NecRadio-update.bin` for English radios on 2.8.7 and older.
- `NecRadio-full.bin` / `NecRadio-full-en.bin` — full 16 MB JC3248 image (Russian / English by default): bootloader, partition table, app, SPIFFS. Flash at address `0x0`.
- `NecRadio-devkit-update.bin` — the same universal image for an ESP32-S3 DevKit (`NecRadio-devkit-update-en.bin` is its copy for old English radios). The browser page writes the panel and the pins.

Network updates never change the partition table. A radio whose last USB flash was before 2.8.4 still has 3 MB app slots, and the image with both voices (about 3.8 MB) does not fit them: the update page reports that the firmware is larger than the slot. Flash such a radio over USB once (page, `Z-Flash.bat` or `NecRadio-full.bin`); after that it updates over the network again.
- `bootloader.bin`, `partition-table.bin`, `spiffs.bin`, `storage.bin` — pieces of a full write. `storage.bin` holds the built-in hourly chimes (`chime/ru/`, MP3 96 kbit/s mono, made by `tools/make_chime.ps1`) for the `storage` partition; a `mayak-HH-00.mp3` on the SD card or USB stick still takes priority. The page does not download these from the release (a release file has no CORS header). It loads the copies GitHub Pages got from the same build.

### Releases that need a USB flash

A web update writes only the program, not the bootloader. For a release that changes the bootloader or the partition table, tick "Нужна перепрошивка по USB" in the `release.bat` window (it is ticked by itself when `bootloader_components/` or `partitions.csv` changed since the last tag) and edit the message in both languages. `release.bat` then raises `level` in `components/web/usb_notice.json`.

- The file is published in every release as `NecRadio-notice.json`. A radio on 2.8.14 or newer whose bootloader has a lower level shows the message instead of the Install button, also for later releases, until it is flashed over USB.
- 2.8.10 to 2.8.13 do not know that file. For them the `*-update*.bin` files of such a release are padded past the 5 MB slot, so they show their own "reflash over USB" notice. The flash page keeps the normal files.

`tools/github_release/publish_release.ps1` can also upload one local `NecRadio-update.bin` and mark that release latest. A version tag is enough for a normal publish.

## Third-party code

- **TJpgDec R0.03** (`components/display/tjpgd/`), Copyright (C) 2021, ChaN: the JPEG decoder for station logos and weather clips. The source is unmodified, from [elm-chan.org](http://elm-chan.org/fsw/tjpgd/00index.html); the terms are in `components/display/tjpgd/LICENSE.txt`. Only `tjpgdcnf.h` is set for this project.
