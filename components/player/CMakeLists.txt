# hello / net / doorbell are gitignored (*.wav, *.mp3) except the paths in .gitignore.
# A file that is present is embedded. A missing file becomes a stub shorter than 200
# bytes, which player.c treats as "no clip" (load_hello / load_embed).
#
# g_kit.lang_en is the language at run time (NVS on a universal image). Both clip sets
# do not fit the 3 MB app slot, so this build embeds only the set for NR_LANG_EN in
# kit_config.h: 0 = data/ and clips/, 1 = data/en/ and clips/en/. Basenames stay
# hello.wav and so on, so the linker symbols player.c uses do not change. A universal
# image therefore speaks the language of the kit_config.h it was built with.
#
# Paths are based on this file, not CMAKE_SOURCE_DIR. ESP-IDF includes the component
# once to read REQUIRES, before the project exists, and CMAKE_SOURCE_DIR is then the
# build directory. file(READ) of a path under it aborts that scan.
get_filename_component(_nr_proj "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(_nr_kit_config "${_nr_proj}/components/board/include/kit_config.h")

set(_nr_stub_dir "${CMAKE_BINARY_DIR}/nr_missing_clips")
file(MAKE_DIRECTORY "${_nr_stub_dir}")

# The requirements scan is not a real configure, so it must not register the dependency.
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_nr_kit_config}")
endif()

set(_nr_data_dir "${_nr_proj}/data")
set(_nr_bell_dir "${CMAKE_CURRENT_LIST_DIR}/clips")
set(_nr_clip_lang "Russian")
file(READ "${_nr_kit_config}" _nr_kit_text)
# A #define at the start of a line only. A mention inside a comment must not count.
if(_nr_kit_text MATCHES "(^|\n|\r)[ \t]*#[ \t]*define[ \t]+NR_LANG_EN[ \t]+([0-9]+)")
    set(_nr_lang_en "${CMAKE_MATCH_2}")
else()
    set(_nr_lang_en "0")
endif()
if(_nr_lang_en STREQUAL "1")
    set(_nr_data_dir "${_nr_proj}/data/en")
    set(_nr_bell_dir "${CMAKE_CURRENT_LIST_DIR}/clips/en")
    set(_nr_clip_lang "English")
endif()
message(STATUS "NecRadio: voice clips ${_nr_clip_lang} (NR_LANG_EN ${_nr_lang_en})")

macro(nr_embed_clip out_var real_path filename)
    if(EXISTS "${real_path}")
        set(${out_var} "${real_path}")
    else()
        set(${out_var} "${_nr_stub_dir}/${filename}")
        if(NOT EXISTS "${${out_var}}")
            file(WRITE "${${out_var}}" "NR_NO_CLIP")
        endif()
        message(STATUS "NecRadio: ${filename} is not in the tree; the firmware will not play it")
    endif()
endmacro()

nr_embed_clip(NR_HELLO_WAV "${_nr_data_dir}/hello.wav" "hello.wav")
nr_embed_clip(NR_HELLO_MP3 "${_nr_data_dir}/hello.mp3" "hello.mp3")
nr_embed_clip(NR_NET_LOST "${_nr_data_dir}/net_lost.wav" "net_lost.wav")
nr_embed_clip(NR_NET_OK "${_nr_data_dir}/net_ok.wav" "net_ok.wav")
nr_embed_clip(NR_DOORBELL "${_nr_bell_dir}/doorbell.wav" "doorbell.wav")

idf_component_register(
    SRCS "player.c" "wifi_sta.c" "usb_play.c"
    INCLUDE_DIRS "include" "../app/include"
    REQUIRES
        board
        display
        stations
        storage
        nvs_flash
        esp_wifi
        esp_event
        esp_netif
        lwip
        esp_http_client
        esp-tls
        mbedtls
        driver
        esp_audio_codec
        loudness
    EMBED_FILES
        "${NR_HELLO_WAV}"
        "${NR_HELLO_MP3}"
        "${NR_NET_LOST}"
        "${NR_NET_OK}"
        "${NR_DOORBELL}"
)
