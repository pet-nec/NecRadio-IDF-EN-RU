#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>

#define STATIONS_MAX 60

esp_err_t stations_init(void);
int stations_count(void);
int stations_current(void);
const char *stations_name(int idx);
const char *stations_url(int idx);
const char *stations_logo(int idx);
bool stations_is_stream(int idx);
int stations_boot_index(void);
int stations_step(int dir);
void stations_remember(int idx);
bool stations_add(const char *name, const char *url, const char *logo);
void stations_drop_sd(void);
bool stations_add_nosave(const char *name, const char *url, const char *logo);
bool stations_del(int idx);
/* hold while doing several list changes in a row (e.g. SD rebuild) */
void stations_lock(void);
void stations_unlock(void);
bool stations_set_logo(int idx, const char *logo);
void stations_save(void);
bool stations_save_as_preset(void);  /* current list becomes Reset-to-preset default */
int stations_export_text(char *buf, int cap);
int stations_import_text(const char *text, size_t len);  /* replace list; returns count or -1 */
void stations_reset_preset(void);
bool stations_edit(int idx, const char *name, const char *url);  /* name + stream URL */
bool stations_move(int from, int to);                            /* reorder, saves */
int stations_moved_index(int i, int from, int to);               /* index i after a move */
