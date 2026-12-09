idf_component_register(
    SRCS "radiobrowser.c"
    INCLUDE_DIRS "include" "../app/include"
    REQUIRES board player stations nvs_flash esp_http_client esp-tls
)
