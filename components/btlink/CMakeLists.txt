idf_component_register(
    SRCS "btlink.c"
    INCLUDE_DIRS "include"
    REQUIRES board player driver esp_timer
)
