idf_component_register(
    SRCS "clock.c"
    INCLUDE_DIRS "include"
    REQUIRES board weather esp_http_client esp_netif lwip nvs_flash
)
