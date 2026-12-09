#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

esp_err_t wallpaper_load(void);
void wallpaper_clear(void);
bool wallpaper_ready(void);
const uint16_t *wallpaper_fb(void);
