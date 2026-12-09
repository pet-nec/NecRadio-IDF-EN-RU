#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

esp_err_t logo_start(void);
void logo_request(void);
void logo_request_url(const char *url);  /* ICY StreamUrl / transmitted art */
const char *logo_url(void);              /* what is showing or being fetched */
bool logo_ready(void);
const uint16_t *logo_pixels(void);
void logo_set_redraw(void (*fn)(void));
