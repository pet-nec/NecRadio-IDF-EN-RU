#pragma once
/*
 * 1:1 map of Arduino NecRadio (Universal) → this IDF tree.
 * Current Arduino firmware is not modified. Port modules here until each
 * line is DONE. Order in app_boot() follows Arduino setup()/tasks.
 *
 * Arduino file              IDF component / status
 * -----------------         ----------------------
 * board_select.h            board/board_select.h          DONE pins
 * board_jc3248.h            board/board_jc3248.h          DONE pins
 * NecRadio.ino setup        app/app.c                     WIP boot
 * display.cpp / touch       display+touch+ui              WIP Universal main + LIST
 * encoder.cpp               encoder                       WIP turn=stations
 * audioctrl.cpp             player                        WIP I2S + HLS/AAC/MP3
 * Helix + HLS               player                        WIP cookie + AAC + ID3 skip
 * web.cpp html.h            web                           DONE same HTML/API (FM/BT/SD/DLNA/RB stub)
 * stations.cpp              stations                      WIP SPIFFS stations.txt + Universal preset
 * settings.cpp              settings                      WIP NVS wifi/mqtt + DONE weather
 * sdcard.cpp                storage                       WIP SDSPI /music + web play
 * dlna.cpp                  dlna                          WIP SSDP+SOAP MiniDLNA + UI/web
 * fm.cpp                    fm                            WIP RDA5807M I2C1 15/16 + UI/web
 * btlink.cpp                btlink                        WIP UART 17/18 companion + web/UI
 * mqtt.cpp                  mqtt                          TODO HA discovery
 * weather.cpp               weather                       DONE 6 providers + forecast/UI/web
 * logo.cpp wallpaper.cpp    media                         TODO
 * timefunc clocktools       clock                         WIP NTP + main HH:MM:SS + date footer
 * hourly /mayak hello.mp3   chime                         TODO
 * vu_meter                  ui                            TODO
 * OTA web                   web/ota                       TODO
 */

/* fw_version.h is written by tools/ci/build_firmware.sh for a tagged release.
 * A PC build has no such file and uses FW_VERSION below. release.bat updates it. */
#if defined(__has_include)
#  if __has_include("fw_version.h")
#    include "fw_version.h"
#  endif
#endif
#ifndef FW_VERSION
#define FW_VERSION "2.8.12"
#endif

typedef enum {
    SRC_STREAM = 0,
    SRC_SD = 1,
    SRC_FM = 2,
    SRC_BT = 3,
    SRC_DLNA = 4,
    SRC_YANDEX = 5,  /* Yandex Music via Home Assistant / Music Assistant (DLNA renderer) */
    SRC_AUDIUS = 6,  /* Audius (free streaming, no account) */
    SRC_JAMENDO = 7, /* Jamendo (free CC music, API client_id) */
} play_source_t;
