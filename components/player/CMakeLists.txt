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
        "${CMAKE_SOURCE_DIR}/data/hello.wav"
        "${CMAKE_SOURCE_DIR}/data/hello.mp3"
        "${CMAKE_SOURCE_DIR}/data/net_lost.wav"
        "${CMAKE_SOURCE_DIR}/data/net_ok.wav"
        "${CMAKE_CURRENT_LIST_DIR}/clips/doorbell.wav"
)
