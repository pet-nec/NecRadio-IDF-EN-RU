#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>

#define DLNA_MAX_SERVERS 6
#define DLNA_MAX_ITEMS   80
#define DLNA_MAX_DEPTH   8

esp_err_t dlna_init(void);
void dlna_set_redraw(void (*fn)(void));
void dlna_start_search(void);
void dlna_add_manual(const char *host);
void dlna_delete_saved(int idx);
void dlna_enter(int idx);
void dlna_go_up(void);
void dlna_play(int idx);
void dlna_cursor(int step);
void dlna_play_adjacent(int dir);
void dlna_page(int dir);
void dlna_power(bool on);
void dlna_handle_eof(void);
bool dlna_searching(void);
bool dlna_busy(void);
bool dlna_on_servers(void);
int dlna_server_count(void);
int dlna_server_index(void);
int dlna_item_count(void);
int dlna_item_index(void);
int dlna_scroll(void);
int dlna_list_count(void);
int dlna_saved_count(void);
const char *dlna_status(void);
const char *dlna_saved_url(int idx);
const char *dlna_row_name(int idx);
bool dlna_row_folder(int idx);
bool dlna_row_playing(int idx);

/* DLNA MediaRenderer (dlna_renderer.c): Music Assistant / Home Assistant play streams on
 * the radio. server = the main httpd_handle_t (port 80); also starts SSDP. */
esp_err_t dlna_renderer_start(void *server);
/* true while the current SRC_DLNA stream was started by a renderer client */
bool dlna_renderer_owns(void);
