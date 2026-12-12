idf_component_register(SRCS "board.c" "kit_cfg.c" "nr_flash.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "../ui/include"
    REQUIRES driver freertos nvs_flash
    PRIV_REQUIRES esp_driver_usb_serial_jtag log)
