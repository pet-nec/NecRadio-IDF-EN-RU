idf_component_register(
    SRCS "mqttlink.c"
    INCLUDE_DIRS "include" "../app/include"
    REQUIRES board mqtt settings player stations nvs_flash yamusic audius jamendo
)
