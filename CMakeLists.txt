cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# Version stored in esp_app_desc (the update page shows it as cur_ver / ver).
# A PC build keeps the number below. release.bat updates it for a release.
# tools/ci/build_firmware.sh sets NECRADIO_VERSION from the Git tag (v2.2 or
# v2.2.0) so a GitHub release matches the tag. The radio offers an update when
# the ELF SHA-256 differs AND this version is newer than the running one.
if(DEFINED ENV{NECRADIO_VERSION} AND NOT "$ENV{NECRADIO_VERSION}" STREQUAL "")
    set(PROJECT_VER "$ENV{NECRADIO_VERSION}")
    string(REGEX REPLACE "^v" "" PROJECT_VER "${PROJECT_VER}")
else()
    set(PROJECT_VER "2.8.16")
endif()
project(NecRadio)
# The project is built for debugging (-Og). These parts run on the core that also receives
# the stream: decryption (AES is done in software), JPEG covers and the screen. A 1.8 Mbit/s
# FLAC over HTTPS left too little time for the screen, so only they get -O2.
target_compile_options(mbedcrypto PRIVATE -O2)
foreach(_nr_fast display logo)
    idf_component_get_property(_nr_lib ${_nr_fast} COMPONENT_LIB)
    target_compile_options(${_nr_lib} PRIVATE -O2)
endforeach()
spiffs_create_partition_image(spiffs fs FLASH_IN_PROJECT)
# Hourly chimes (chime/<lang>/mayak-HH-00.mp3, made by tools/make_chime.ps1) as a read-only
# FAT image for the "storage" partition. A file on the SD card or USB stick still wins.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/chime")
    fatfs_create_rawflash_image(storage chime FLASH_IN_PROJECT)
endif()
