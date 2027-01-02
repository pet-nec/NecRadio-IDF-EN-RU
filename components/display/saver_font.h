#pragma once

/* Smooth (anti-aliased) fonts of the screensaver clock, see tools/make_saver_font.py */

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint16_t code;
    uint32_t at;   /* first byte of the pixels: 4 bits each, low half first, no row padding */
    uint8_t adv;
    int8_t x;
    int8_t top;    /* rows above the baseline */
    uint8_t w;
    uint8_t h;
} saver_glyph_t;

typedef struct {
    uint8_t px;    /* size it was made for */
    uint8_t count;
    const saver_glyph_t *gl; /* sorted by code */
    const uint8_t *data;
} saver_font_t;

extern const saver_font_t saver_font_time; /* 0-9 : - */
extern const saver_font_t saver_font_text; /* date and weekdays */

/* width of the text at size px; -1 = the font has no such character */
int saver_font_width(const saver_font_t *f, const char *s, int px);
/* y = baseline; alpha 0..255 */
void saver_font_draw(const saver_font_t *f, uint16_t *fb, int fw, int fh, int x, int y, const char *s, int px,
                     uint16_t color, int alpha);
