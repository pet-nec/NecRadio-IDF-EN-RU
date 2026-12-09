#pragma once

#include "esp_err.h"
#include <stdbool.h>

esp_err_t usb_play_init(void);
void usb_play_start(int idx);
void usb_play_stop(void);
void usb_play_pause(bool on);
bool usb_play_active(void);
bool usb_play_paused(void);
