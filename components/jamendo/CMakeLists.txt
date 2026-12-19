idf_component_register(
    SRCS "jamendo.c"
    INCLUDE_DIRS "include"
    REQUIRES board player logo json esp_http_client esp-tls esp_timer nvs_flash
)
