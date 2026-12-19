idf_component_register(
    SRCS "sdcard.c" "usb_msc.c"
    INCLUDE_DIRS "include"
    REQUIRES board stations fatfs sdmmc driver vfs usb usb_host_msc hal esp_partition
)
