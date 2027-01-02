#include "saver_font.h"

static unsigned next_code(const char **s)
{
    const uint8_t *p = (const uint8_t *)*s;
    if (p[0] >= 0xC2 && p[0] < 0xE0 && (p[1] & 0xC0) == 0x80) {
        *s += 2;
        return ((p[0] & 0x1Fu) << 6) | (p[1] & 0x3Fu);
    }
    *s += 1;
    return p[0];
}

static const saver_glyph_t *find(const saver_font_t *f, unsigned code)
{
    int lo = 0;
    int hi = f->count - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (f->gl[m].code == code) {
            return &f->gl[m];
        }
        if (f->gl[m].code < code) {
            lo = m + 1;
        } else {
            hi = m - 1;
        }
    }
    return 0;
}

int saver_font_width(const saver_font_t *f, const char *s, int px)
{
    int w = 0;
    while (*s) {
        const saver_glyph_t *g = find(f, next_code(&s));
        if (!g) {
            return -1;
        }
        w += g->adv;
    }
    return (w * px + f->px / 2) / f->px;
}

/* Darkness of the glyph in the box x0..x1, y0..y1 (1/256 of a source pixel), 0..255:
 * the average, so a font drawn smaller than it was made stays smooth. */
static int coverage(const uint8_t *d, const saver_glyph_t *g, int x0, int x1, int y0, int y1)
{
    const int area = (x1 - x0) * (y1 - y0) / 256;
    x0 = x0 < 0 ? 0 : x0;
    y0 = y0 < 0 ? 0 : y0;
    x1 = x1 > g->w * 256 ? g->w * 256 : x1;
    y1 = y1 > g->h * 256 ? g->h * 256 : y1;
    int sum = 0;
    for (int y = y0 >> 8; y * 256 < y1; y++) {
        int t = y * 256 < y0 ? y0 : y * 256;
        int b = (y + 1) * 256 > y1 ? y1 : (y + 1) * 256;
        int row = 0;
        for (int x = x0 >> 8; x * 256 < x1; x++) {
            int l = x * 256 < x0 ? x0 : x * 256;
            int r = (x + 1) * 256 > x1 ? x1 : (x + 1) * 256;
            int i = y * g->w + x;
            int v = i & 1 ? d[i >> 1] >> 4 : d[i >> 1] & 15;
            row += v * (r - l);
        }
        sum += row * (b - t) / 256;
    }
    sum = area > 0 ? sum * 17 / area : 0;
    return sum > 255 ? 255 : sum;
}

void saver_font_draw(const saver_font_t *f, uint16_t *fb, int fw, int fh, int x, int y, const char *s, int px,
                     uint16_t color, int alpha)
{
    if (px <= 0 || px > f->px) {
        px = f->px;
    }
    const int cr = color >> 11, cg = (color >> 5) & 63, cb = color & 31;
    const int step = f->px * 256 / px; /* source per screen pixel, 1/256 */
    int pen = 0; /* source pixels */
    while (*s) {
        const saver_glyph_t *g = find(f, next_code(&s));
        if (!g) {
            continue;
        }
        const uint8_t *d = f->data + g->at;
        /* screen pixels touched, counted from the pen start and from the baseline */
        int left = (pen + g->x) * px;
        int x0 = left >= 0 ? left / f->px : -((-left + f->px - 1) / f->px);
        int y0 = -((g->top * px + f->px - 1) / f->px);
        for (int sy = y0; g->h; sy++) {
            int v0 = sy * step + g->top * 256;
            if (v0 >= g->h * 256) {
                break;
            }
            if (y + sy < 0 || y + sy >= fh) {
                if (y + sy >= fh) {
                    break;
                }
                continue;
            }
            for (int sx = x0;; sx++) {
                int u0 = sx * step - (pen + g->x) * 256;
                if (u0 >= g->w * 256) {
                    break;
                }
                if (x + sx < 0 || x + sx >= fw) {
                    continue;
                }
                int a = coverage(d, g, u0, u0 + step, v0, v0 + step) * alpha / 255;
                if (a <= 0) {
                    continue;
                }
                uint16_t *p = &fb[(y + sy) * fw + x + sx];
                int r = *p >> 11, gr = (*p >> 5) & 63, b = *p & 31;
                r += ((cr - r) * a + 127) / 255;
                gr += ((cg - gr) * a + 127) / 255;
                b += ((cb - b) * a + 127) / 255;
                *p = (uint16_t)((r << 11) | (gr << 5) | b);
            }
        }
        pen += g->adv;
    }
}
