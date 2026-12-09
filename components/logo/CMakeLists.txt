idf_component_register(
    SRCS "logo.c"
    INCLUDE_DIRS "include" "../app/include"
    REQUIRES board display stations player esp_http_client esp-tls
)
