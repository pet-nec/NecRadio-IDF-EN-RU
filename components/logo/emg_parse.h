#pragma once

/* Song server of the European Media Group stations (Retro FM, Dorozhnoe, Europa Plus ...):
 * station link -> name on the server, and its JSON answer. No network here. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    int64_t at_ms; /* when it starts on air, ms since 1970; 0 = unknown */
    char artist[96];
    char title[96]; /* "" = no song now (news, adverts) */
    char cover[256];
} emg_song_t;

/* false = not a station of this group */
bool emg_code(const char *url, char *code, size_t n);
bool emg_parse(const char *json, const char *code, emg_song_t *out);
