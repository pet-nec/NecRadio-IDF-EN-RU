#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdio.h>

#define SD_MAX_FILES 40
#define SD_MOUNT     "/sd"
#define USB_MOUNT    "/usb"
/* built-in hourly chimes, read-only FAT on the "storage" partition */
#define CHIME_MOUNT  "/chime"

esp_err_t sd_init(void);
const char *sd_boot_msg(void);
bool sd_available(void);
void sd_set_usb_ready(bool ready);
void sd_scan(void);
void sd_rebuild_stations(void);
int sd_file_count(void);
const char *sd_file_path(int idx);
const char *sd_file_title(int idx);
bool sd_file_is_usb(int idx);
bool sd_file_is_dir(int idx);
/* Next audio file in the open folder. dir is +1 or -1. -1 if there is none. */
int sd_next_file(int idx, int dir);

/* play order on SD/USB (settings "sdMode") */
enum {
    SD_MODE_LOOP = 0,     /* this folder, round and round */
    SD_MODE_REPEAT = 1,   /* the same track again */
    SD_MODE_SHUFFLE = 2,  /* random, each track once per round */
    SD_MODE_NEXT_DIR = 3, /* to the end, then the next folder with tracks (a playlist stops) */
};
void sd_set_play_mode(int mode);
int sd_play_mode(void);
/* end of a track: what plays next (-1 = stop). SD_MODE_NEXT_DIR may open another folder. */
int sd_auto_next(int idx);
/* the next/prev buttons: like sd_next_file, but shuffle and next-folder apply forward */
int sd_step_file(int idx, int dir);
/* Open a folder row. False when idx is a file. */
bool sd_open(int idx);
const char *sd_browse_title(void);
void sd_browse_label(char *out, size_t n);
int sd_kind_count(int usb);
int sd_kind_index(int usb, int local);
const char *sd_kind_title(int usb, int local);
bool sd_playing_is_usb(void);
int sd_playing_index(void);
void sd_set_playing(int idx);
bool sd_delete(int idx);
/* One FatFs volume is not safe for a reader and a writer at once. */
void sd_fs_lock(void);
void sd_fs_unlock(void);
void sd_upload_set_busy(bool on);
bool sd_upload_busy(void);
/* "/usb" when the stick is the only volume, otherwise "/sd" when a card is in. */
const char *sd_write_mount(void);
/* Build "<mount>/music/<name>" and create the folder. Name is a single file name. */
esp_err_t sd_music_vfs(const char *name, char *vfs, size_t n);
esp_err_t sd_create_music_file(const char *name, FILE **out);
void sd_vfs_from_card(const char *card_path, char *out, size_t n);
bool sd_find_mayak(int hour, char *card_path, size_t n);
