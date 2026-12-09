idf_component_register(
    SRCS "hwextra.c"
    INCLUDE_DIRS "include"
    REQUIRES board ui nvs_flash esp_driver_gpio esp_driver_rmt esp_timer
)
