idf_component_register(
    SRCS "yamusic.c"
    INCLUDE_DIRS "include"
    REQUIRES board player logo json esp_http_client esp-tls esp_timer nvs_flash esp_rom mbedtls
)
