idf_component_register(
    SRCS "touch.c"
    INCLUDE_DIRS "include"
    REQUIRES board driver ui display esp_timer nvs_flash settings
)
