idf_component_register(
    SRCS "logo.c" "art_search.c"
    INCLUDE_DIRS "include" "../app/include"
    REQUIRES board display stations player json esp_http_client esp-tls
)
