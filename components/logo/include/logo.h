#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

esp_err_t logo_start(void);
void logo_request(void);
void logo_request_url(const char *url);  /* ICY StreamUrl / transmitted art */
const char *logo_url(void);              /* what is showing or being fetched */
bool logo_ready(void);
const uint16_t *logo_pixels(void);
void logo_set_redraw(void (*fn)(void));
/* Album cover for the Yandex tab: square logo_cover_side() px, RGB565; NULL = none yet.
 * Music Assistant image-proxy / Yandex avatar links are fetched at 200x200. */
void logo_cover_request(const char *url);
void logo_cover_clear(void);
const uint16_t *logo_cover_pixels(void);
int logo_cover_side(void);
/* Screensaver background: the whole cover of the song that plays, stretched over the screen (TFT_W x TFT_H, RGB565,
 * already darkened for the text). Call logo_art_track() every half second or so while the
 * screensaver is on: a new song starts the search (the service's own cover, else iTunes,
 * Deezer, the artist's photo). Empty strings = no song. NULL pixels = use the wallpaper. */
void logo_art_track(const char *artist, const char *title);
const uint16_t *logo_art_pixels(void);
/* Cover link of the radio song that player_air_title() sets next; "" = search as usual */
void logo_art_song_cover(uint32_t gen, const char *url);
