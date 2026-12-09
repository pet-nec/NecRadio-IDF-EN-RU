idf_component_register(
    SRCS "stations.c"
    INCLUDE_DIRS "include"
    REQUIRES board spiffs nvs_flash
    EMBED_TXTFILES "${CMAKE_SOURCE_DIR}/data/preset_stations.txt"
)
