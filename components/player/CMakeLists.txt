# hello / net / doorbell clips are gitignored (*.wav, *.mp3). A PC that has the
# files embeds them. A clean checkout embeds a stub shorter than 200 bytes, which
# player.c already treats as "no clip" (load_hello / load_embed), so nothing new plays.
set(_nr_stub_dir "${CMAKE_BINARY_DIR}/nr_missing_clips")
file(MAKE_DIRECTORY "${_nr_stub_dir}")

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

nr_embed_clip(NR_HELLO_WAV "${CMAKE_SOURCE_DIR}/data/hello.wav" "hello.wav")
nr_embed_clip(NR_HELLO_MP3 "${CMAKE_SOURCE_DIR}/data/hello.mp3" "hello.mp3")
nr_embed_clip(NR_NET_LOST "${CMAKE_SOURCE_DIR}/data/net_lost.wav" "net_lost.wav")
nr_embed_clip(NR_NET_OK "${CMAKE_SOURCE_DIR}/data/net_ok.wav" "net_ok.wav")
nr_embed_clip(NR_DOORBELL "${CMAKE_CURRENT_LIST_DIR}/clips/doorbell.wav" "doorbell.wav")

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
    EMBED_FILES
        "${NR_HELLO_WAV}"
        "${NR_HELLO_MP3}"
        "${NR_NET_LOST}"
        "${NR_NET_OK}"
        "${NR_DOORBELL}"
)
