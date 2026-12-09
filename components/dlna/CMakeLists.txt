idf_component_register(
    SRCS "dlna.c"
    INCLUDE_DIRS "include"
    REQUIRES board player nvs_flash esp_http_client esp_wifi esp_netif lwip esp_timer
)
