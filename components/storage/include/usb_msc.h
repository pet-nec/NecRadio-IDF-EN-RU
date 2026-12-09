#pragma once

#include "esp_err.h"
#include <stdbool.h>

/* USB flash on the JC3248 USB-C / P1 D+/D- after this firmware starts.
   Stick needs its own 5 V. Common GND. FAT32, folder music. */
esp_err_t usb_msc_start(void);
bool usb_msc_ready(void);
