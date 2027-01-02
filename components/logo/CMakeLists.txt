idf_component_register(
    SRCS "logo.c" "art_search.c" "emg_parse.c" "emg_meta.c"
    INCLUDE_DIRS "include" "../app/include"
    REQUIRES board display stations player json esp_http_client esp-tls tcp_transport
)
