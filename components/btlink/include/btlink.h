#pragma once

#include "esp_err.h"
#include <stdbool.h>

esp_err_t bt_link_start_uart(void);
void bt_set_redraw(void (*fn)(void));
void bt_link_start(void);
void bt_link_stop(void);
void bt_avrcp(const char *cmd);
void bt_set_volume(int percent);
bool bt_present(void);
bool bt_is_on(void);
bool bt_connected(void);
bool bt_playing(void);
/* elapsed ms of the phone track (counted here), length ms or 0 when the companion did not send it */
void bt_track_pos(int *pos_ms, int *dur_ms);
const char *bt_phone(void);
const char *bt_title(void);
const char *bt_artist(void);
const char *bt_status_text(void);
/* "SBC 44.1kHz" when compact, otherwise "SBC 44.1 kHz". Empty until the companion reports it. */
void bt_media_text(char *buf, size_t n, int compact);
void bt_link_exclusive_leaving(void);
