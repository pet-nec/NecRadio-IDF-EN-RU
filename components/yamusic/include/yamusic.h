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
void ya_restart(void);   /* current track from the start (a wave has no previous) */
void ya_like(void);      /* toggle like of the current track */
void ya_power(bool on);  /* player_source_power(SRC_YANDEX, on) */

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
