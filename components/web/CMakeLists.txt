# Both web pages are embedded: data/main.html.gz = Russian, data/main_en.html.gz =
# English. web.c serves the one of the kit language (g_kit.lang_en, run time), so the
# universal update bin keeps each kit's language.

idf_component_register(
    SRCS "web.c" "netupd.c" "html_page.cpp" "crash_note.c" "mdns_lite.c"
    INCLUDE_DIRS "include" "../app/include"
    REQUIRES
        board
        display
        player
        stations
        storage
        settings
        radiobrowser
        ui
        touch
        encoder
        hwextra
        logo
        clock
        weather
        mqttlink
        btlink
        fm
        dlna
        yamusic
        audius
        jamendo
        app_update
        esp_app_format
        esp_timer
        nvs_flash
        esp_http_server
        esp_http_client
        esp-tls
        mbedtls
        esp_wifi
        esp_netif
        json
        spi_flash
    EMBED_TXTFILES
        "usb_notice.json"
    EMBED_FILES
        "${CMAKE_SOURCE_DIR}/data/webbg.jpg"
        "${CMAKE_SOURCE_DIR}/data/main.html.gz"
        "${CMAKE_SOURCE_DIR}/data/main_en.html.gz"
)

# crash_note.c keeps the panic reason and backtrace in RTC RAM (no serial console here).
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")
