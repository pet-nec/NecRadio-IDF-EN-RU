#pragma once

/* Audius (audius.co): free music streaming without an account. Trending tracks by
 * genre, search, local favourites (NVS). MP3 320 kbps through the public API
 * (<API host>/v1/tracks/<id>/stream, redirects to the content node). The API host is
 * found by itself or set by the user (a mirror / proxy where Audius is blocked).
 * Playback is the SRC_AUDIUS source of the player; the screen and the web tab copy
 * the Yandex Music player. */

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>

esp_err_t au_start(void);

/* source keys (any task; the work runs on the audius task) */
void au_wave(void);        /* trending of the current genre from the top */
void au_genre_next(void);  /* next genre and play its trending */
void au_set_genre(int idx);
void au_favs(void);        /* play the favourites */
void au_search(const char *query);
void au_play_at(int idx);  /* track of the current queue */
void au_pp(void);          /* pause / resume, or start when stopped */
void au_stop(void);
void au_next(void);
void au_prev(void);        /* previous track of the queue, or the current from the start */
void au_restart(void);
void au_like(void);        /* toggle the current track in the favourites */
void au_power(bool on);    /* player_source_power(SRC_AUDIUS, on) */

int au_genre_count(void);
int au_genre(void);
const char *au_genre_name(int idx);
const char *au_mode_label(void); /* "Lo-Fi", "Избранное", "Поиск" for the screen button */

/* player.c: the track was played to its end / the link was refused */
void au_track_eof(void);
void au_stream_failed(int code);
/* player.c: address to open for the track player_play_audius() got as track_url.
 * failed = false: the first one; true: the last one did not work, give the next.
 * 1 = out is filled, 0 = all were tried, -1 = not the current track */
int au_stream_pick(const char *track_url, bool failed, char *out, size_t n);
void au_stream_ok(const char *track_url); /* the address works: all others may be tried again */

/* own API address (mirror / reverse proxy), "" = automatic; false = not an address */
bool au_set_host(const char *url);

/* screen / web */
bool au_playing(void);
bool au_liked(void);
const char *au_status_text(void);
void au_status_json(char *buf, size_t n);
