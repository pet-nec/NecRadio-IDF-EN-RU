#pragma once

/* Jamendo (jamendo.com): free Creative Commons music, no account. Popular tracks of the
 * week by genre, search, local favourites (NVS). MP3 through the official API v3.0
 * (api.jamendo.com/v3.0/tracks, a free client_id from devportal.jamendo.com).
 * Playback is the SRC_JAMENDO source of the player; the screen and the web tab copy
 * the Yandex Music player, like Audius. */

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>

esp_err_t ja_start(void);

/* source keys (any task; the work runs on the jamendo task) */
void ja_wave(void);        /* popular tracks of the current genre from the top */
void ja_genre_next(void);  /* next genre and play its popular tracks */
void ja_set_genre(int idx);
void ja_favs(void);        /* play the favourites */
void ja_search(const char *query);
void ja_play_at(int idx);  /* track of the current queue */
void ja_pp(void);          /* pause / resume, or start when stopped */
void ja_stop(void);
void ja_next(void);
void ja_prev(void);        /* previous track of the queue, or the current from the start */
void ja_restart(void);
void ja_like(void);        /* toggle the current track in the favourites */
void ja_power(bool on);    /* player_source_power(SRC_JAMENDO, on) */

/* client_id of the Jamendo API (NVS; "" = not set yet) */
bool ja_set_client_id(const char *id);
bool ja_has_client_id(void);

int ja_genre_count(void);
int ja_genre(void);
const char *ja_genre_name(int idx);
const char *ja_mode_label(void); /* "Lounge", "Lounge, Россия", "Избранное", "Поиск" for the screen button */

/* artist country for the popular list (0 = any); the genre still applies */
void ja_set_country(int idx);
int ja_country_count(void);
int ja_country(void);
const char *ja_country_name(int idx);

/* player.c: the track was played to its end / the link was refused */
void ja_track_eof(void);
void ja_stream_failed(int code);

/* screen / web */
bool ja_playing(void);
bool ja_liked(void);
const char *ja_status_text(void);
void ja_status_json(char *buf, size_t n);
