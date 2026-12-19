# hello / net / doorbell are gitignored (*.wav, *.mp3) except the paths in .gitignore.
# A file that is present is embedded. A missing file becomes a stub shorter than 200
# bytes, which player.c treats as "no clip" (load_hello / load_embed).
#
# Both voice sets are embedded (the 5 MB app slots of the 16 MB layout hold them):
# Russian from data/ and clips/, English from data/en/ and clips/en/. player.c picks
# one at run time by g_kit.lang_en (NVS), the same switch as the screen and web page.
#
# EMBED_FILES names the symbols after the file basename (_binary_hello_wav_start), so
# the English files are copied into the build directory as hello_en.wav and so on.
# configure_file(COPYONLY) re-runs the copy when the source clip changes.
#
# Paths are based on this file, not CMAKE_SOURCE_DIR. ESP-IDF includes the component
# once to read REQUIRES, before the project exists, and CMAKE_SOURCE_DIR is then the
# build directory.
get_filename_component(_nr_proj "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

set(_nr_stub_dir "${CMAKE_BINARY_DIR}/nr_missing_clips")
set(_nr_en_dir "${CMAKE_BINARY_DIR}/nr_clips_en")
file(MAKE_DIRECTORY "${_nr_stub_dir}")
file(MAKE_DIRECTORY "${_nr_en_dir}")

set(_nr_data_ru "${_nr_proj}/data")
set(_nr_bell_ru "${CMAKE_CURRENT_LIST_DIR}/clips")
set(_nr_data_en "${_nr_proj}/data/en")
set(_nr_bell_en "${CMAKE_CURRENT_LIST_DIR}/clips/en")

# out_var = path to embed. filename is the embedded basename (it names the symbol).
macro(nr_embed_clip out_var real_path filename)
    if(EXISTS "${real_path}")
        get_filename_component(_nr_real_name "${real_path}" NAME)
        if(_nr_real_name STREQUAL "${filename}")
            set(${out_var} "${real_path}")
        else()
            set(${out_var} "${_nr_en_dir}/${filename}")
            configure_file("${real_path}" "${${out_var}}" COPYONLY)
        endif()
    else()
        set(${out_var} "${_nr_stub_dir}/${filename}")
        if(NOT EXISTS "${${out_var}}")
            file(WRITE "${${out_var}}" "NR_NO_CLIP")
        endif()
        message(STATUS "NecRadio: ${filename} is not in the tree; the firmware will not play it")
    endif()
endmacro()

nr_embed_clip(NR_HELLO_WAV "${_nr_data_ru}/hello.wav" "hello.wav")
nr_embed_clip(NR_HELLO_MP3 "${_nr_data_ru}/hello.mp3" "hello.mp3")
nr_embed_clip(NR_NET_LOST "${_nr_data_ru}/net_lost.wav" "net_lost.wav")
nr_embed_clip(NR_NET_OK "${_nr_data_ru}/net_ok.wav" "net_ok.wav")
nr_embed_clip(NR_DOORBELL "${_nr_bell_ru}/doorbell.wav" "doorbell.wav")

nr_embed_clip(NR_HELLO_WAV_EN "${_nr_data_en}/hello.wav" "hello_en.wav")
nr_embed_clip(NR_HELLO_MP3_EN "${_nr_data_en}/hello.mp3" "hello_en.mp3")
nr_embed_clip(NR_NET_LOST_EN "${_nr_data_en}/net_lost.wav" "net_lost_en.wav")
nr_embed_clip(NR_NET_OK_EN "${_nr_data_en}/net_ok.wav" "net_ok_en.wav")
nr_embed_clip(NR_DOORBELL_EN "${_nr_bell_en}/doorbell.wav" "doorbell_en.wav")
message(STATUS "NecRadio: voice clips Russian + English (chosen at run time)")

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
        "${NR_HELLO_WAV_EN}"
        "${NR_HELLO_MP3_EN}"
        "${NR_NET_LOST_EN}"
        "${NR_NET_OK_EN}"
        "${NR_DOORBELL_EN}"
)
