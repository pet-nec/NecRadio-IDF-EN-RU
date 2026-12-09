idf_component_register(
    SRCS "weather.c"
    INCLUDE_DIRS "include"
    REQUIRES board player esp_http_client esp-tls json
)
