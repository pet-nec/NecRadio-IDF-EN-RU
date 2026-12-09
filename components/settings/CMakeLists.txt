idf_component_register(
    SRCS "settings.c"
    INCLUDE_DIRS "include" "../app/include"
    REQUIRES nvs_flash freertos board
)
