#pragma once

#include "esp_err.h"
#include <stdbool.h>

esp_err_t touch_init(void);
void touch_start(void);

/* resistive XPT2046 (DevKit): 4-point calibration, kept in NVS */
bool touch_calibration_supported(void);
bool touch_is_calibrated(void);
void touch_calibrate_request(void); /* runs on the touch task, shows 4 crosses */
void touch_calibrate_reset(void);   /* back to the default mapping */
/* Touch turned clockwise by quarters*90 degrees. Picture is not moved. */
void touch_set_rot_q(int quarters);
int touch_get_rot_q(void);
/* 1 = mirror touch left-right. Picture is not moved. */
void touch_set_mirror_x(int on);
int touch_get_mirror_x(void);
