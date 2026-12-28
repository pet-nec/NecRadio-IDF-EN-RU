#pragma once

/* Yandex Music on the radio itself (no Home Assistant): account link by device code,
 * "My Wave" (rotor station user:onyourwave), direct MP3 links, likes, wave feedback.
 * Playback is the SRC_YANDEX source of the player. */

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>

esp_err_t ya_start(void);

/* source keys (any task; the work runs on the yamusic task) */
void ya_wave(void);      /* start / restart My Wave */
void ya_pp(void);        /* pause / resume, or start when stopped */
void ya_stop(void);
void ya_next(void);      /* skip */
void ya_prev(void);      /* previous track of the list; the first one from its start */
void ya_play_at(int idx); /* track of the list */
void ya_restart(void);   /* current track from the start */
void ya_like(void);      /* toggle like of the current track */
void ya_power(bool on);  /* player_source_power(SRC_YANDEX, on) */

/* track list: the played tracks of the wave (the last ~50) and the next ones known so far */
int ya_list_count(void);
int ya_list_index(void);  /* current track, -1 = Yandex is not the source */
void ya_list_row(int idx, char *out, size_t n); /* "Artist - Title" */

/* account */
void ya_login_start(void);  /* device code: user opens the URL and types the code */
void ya_login_cancel(void);
void ya_logout(void);
bool ya_set_token(const char *token);  /* a token pasted in the web page */
bool ya_linked(void);

/* player.c: the track was played to its end */
void ya_track_eof(void);
void ya_stream_failed(int code);

/* screen / web */
bool ya_playing(void);
bool ya_liked(void);
const char *ya_status_text(void);
void ya_status_json(char *buf, size_t n);
