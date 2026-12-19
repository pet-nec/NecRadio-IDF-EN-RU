#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>

#define FM_FREQ_MIN 8750
#define FM_FREQ_MAX 10800
#define FM_FAV_MAX  12
#define FM_SCAN_MAX 20

esp_err_t fm_init(void);
void fm_set_redraw(void (*fn)(void));
void fm_start(void);
void fm_stop(void);
void fm_set_freq(int freq);
void fm_tune_by(int step);
void fm_seek(int dir);
void fm_scan_start(void);
void fm_scan_tune(int idx);
void fm_fav_add(void);
void fm_fav_del(int idx);
void fm_fav_tune(int idx);
void fm_fav_step(int dir);
void fm_set_volume(int percent);
void fm_exclusive_leaving(void);
bool fm_present(void);
bool fm_is_on(void);
bool fm_scanning(void);
bool fm_stereo(void);
int fm_freq(void);
int fm_rssi(void);
int fm_scan_count(void);
int fm_scan_freq(int idx);
int fm_fav_count(void);
int fm_fav_index(void);
int fm_fav_freq(int idx);
const char *fm_fav_name(int idx);
const char *fm_rds(void);
void fm_set_rds(bool on);   /* RDS reception (web FM tab, settings fm_rds) */
bool fm_rds_enabled(void);
/* Wi-Fi fully off while FM plays (else only modem power save); back on when FM stops */
void fm_set_wifi_off(bool off);
bool fm_wifi_off_enabled(void);
void fm_freq_label(int freq, char *buf, size_t n);
void fm_freq_text(char *buf, size_t n);
