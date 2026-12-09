idf_component_register(
    SRCS "fm.c"
    INCLUDE_DIRS "include"
    REQUIRES board player btlink driver nvs_flash esp_timer
)
