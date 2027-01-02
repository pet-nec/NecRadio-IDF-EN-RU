#pragma once

/* Cover search for the screensaver: building the queries and choosing the right answer.
 * No network and no ESP-IDF here (only cJSON), so it also compiles on a PC for tests. */

#include <stdbool.h>
#include <stddef.h>

bool art_has_cyrillic(const char *s);
/* "Song (Live) [feat. X] |2|" -> "Song" */
void art_clean_title(const char *in, char *out, size_t n);
/* "ANTONOV, YURI" -> "YURI ANTONOV" (some stations put the surname first), "X feat Y" -> "X" */
void art_fix_artist(const char *raw, char *out, size_t n);
/* append text percent-encoded; a character that does not fit is left out whole */
void art_url_add(char *url, size_t n, const char *text);
/* 0 = another song, 2 = same song in another version, 3 = exact title */
int art_match(const char *want_artist, const char *want_title, const char *artist, const char *title);

/* Each takes the JSON answer and writes the picture link (side x side px); false = no match */
bool art_pick_itunes(const char *json, const char *artist, const char *title, int side, char *url, size_t n);
bool art_pick_deezer(const char *json, const char *artist, const char *title, int side, char *url, size_t n);
bool art_pick_deezer_artist(const char *json, const char *artist, int side, char *url, size_t n);
