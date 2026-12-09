#pragma once

#include "driver/spi_master.h"
#include "esp_err.h"

esp_err_t display_spi_start(spi_device_handle_t *out);
void display_spi_flush(spi_device_handle_t spi, const uint16_t *fb, int w, int h);
void display_spi_flush_rect(spi_device_handle_t spi, const uint16_t *fb, int fb_w, int x, int y, int w, int h);
/* spi NULL only stores the flag for the next panel init. */
void display_spi_set_rot180(spi_device_handle_t spi, int on);
