#include "display.h"
#include <stdint.h>
#include <string.h>

extern const uint8_t u8g2_font_logisoso58_tr[];
extern const uint8_t u8g2_font_logisoso42_tr[];
extern const uint8_t u8g2_font_unifont_t_cyrillic[];
extern const uint8_t u8g2_font_mystery_quest_32_tr[];

typedef struct {
    const uint8_t *ptr;
    uint8_t bit_pos;
} u8dec_t;

static uint8_t bits_per_0, bits_per_1;
static uint8_t bits_w, bits_h, bits_x, bits_y, bits_dx;
static uint8_t max_h;
static uint16_t pos_A, pos_a, pos_u;
static const uint8_t *s_font;
static int s_ready;
static int s_num = 1;
static int s_den = 1;

static void scale_set(int num, int den)
{
    if (num < 1) {
        num = 1;
    }
    if (den < 1) {
        den = 1;
    }
    s_num = num;
    s_den = den;
}

static int s_round;  /* round instead of truncate (fractional utf8 scale) */

static int scx(int v)
{
    if (s_round) {
        int p = v * s_num;
        return p >= 0 ? (p + s_den / 2) / s_den : -((-p + s_den / 2) / s_den);
    }
    return (v * s_num) / s_den;
}

static uint16_t u8_word(const uint8_t *f, uint8_t off)
{
    return ((uint16_t)f[off] << 8) | f[off + 1];
}

static void u8_bind(const uint8_t *f)
{
    s_font = f;
    bits_per_0 = f[2];
    bits_per_1 = f[3];
    bits_w = f[4];
    bits_h = f[5];
    bits_x = f[6];
    bits_y = f[7];
    bits_dx = f[8];
    max_h = f[10];
    pos_A = u8_word(f, 17);
    pos_a = u8_word(f, 19);
    pos_u = u8_word(f, 21);
    s_ready = 1;
}

static uint8_t dec_u(u8dec_t *d, uint8_t cnt)
{
    uint8_t val = d->ptr[0] >> d->bit_pos;
    uint8_t next = d->bit_pos + cnt;
    if (next >= 8) {
        d->ptr++;
        val |= (uint8_t)(d->ptr[0] << (8 - d->bit_pos));
        next -= 8;
    }
    val &= (uint8_t)((1u << cnt) - 1);
    d->bit_pos = next;
    return val;
}

static int8_t dec_s(u8dec_t *d, uint8_t cnt)
{
    int8_t v = (int8_t)dec_u(d, cnt);
    int8_t bias = (int8_t)(1 << (cnt - 1));
    return (int8_t)(v - bias);
}

static const uint8_t *find_glyph(unsigned enc)
{
    const uint8_t *font = s_font + 23;
    int n = 0;
    if (enc <= 255) {
        if (enc >= 'a') {
            font += pos_a;
        } else if (enc >= 'A') {
            font += pos_A;
        }
        for (; n < 512; n++) {
            if (font[0] == 0xff || font[1] < 2) {
                return NULL;
            }
            if (font[0] == (uint8_t)enc) {
                return font + 2;
            }
            font += font[1];
        }
        return NULL;
    }
    font += pos_u;
    const uint8_t *lut = font;
    for (; n < 256; n++) {
        uint16_t skip = u8_word(lut, 0);
        uint16_t last = u8_word(lut, 2);
        if (skip == 0 && last == 0) {
            return NULL;
        }
        font += skip;
        lut += 4;
        if (last >= enc) {
            break;
        }
    }
    for (n = 0; n < 512; n++) {
        uint8_t sz = font[2];
        uint16_t e = ((uint16_t)font[0] << 8) | font[1];
        if (sz < 3) {
            return NULL;
        }
        if (e == enc) {
            return font + 3;
        }
        font += sz;
    }
    return NULL;
}

static void decode_runs(u8dec_t *d, int gw, int gh, int ox, int oy, uint16_t color)
{
    int lx = 0;
    int ly = 0;
    int guard = 0;
    while (ly < gh && guard++ < 4096) {
        uint8_t a = dec_u(d, bits_per_0);
        uint8_t b = dec_u(d, bits_per_1);
        do {
            for (int pass = 0; pass < 2; pass++) {
                uint8_t len = (pass == 0) ? a : b;
                uint8_t fg = (uint8_t)pass;
                uint8_t cnt = len;
                while (cnt) {
                    int rem = gw - lx;
                    int cur = cnt;
                    if (cur > rem) {
                        cur = rem;
                    }
                    if (fg && cur > 0) {
                        int x0 = scx(lx);
                        int x1 = scx(lx + cur);
                        int y0 = scx(ly);
                        int y1 = scx(ly + 1);
                        if (x1 > x0 && y1 > y0) {
                            display_fill_rect(ox + x0, oy + y0, x1 - x0, y1 - y0, color);
                        }
                    }
                    cnt = (uint8_t)(cnt - cur);
                    lx += cur;
                    if (lx >= gw) {
                        lx = 0;
                        ly++;
                    }
                }
            }
        } while (dec_u(d, 1) != 0);
        if (ly >= gh) {
            break;
        }
    }
}

static int glyph_advance(unsigned enc, int draw, int x, int y_baseline, uint16_t color)
{
    if (!s_font) {
        u8_bind(u8g2_font_logisoso58_tr);
    }
    const uint8_t *g = find_glyph(enc);
    if (!g) {
        return 0;
    }
    u8dec_t d = {.ptr = g, .bit_pos = 0};
    int gw = dec_u(&d, bits_w);
    int gh = dec_u(&d, bits_h);
    int gx = dec_s(&d, bits_x);
    int gy = dec_s(&d, bits_y);
    int dx = dec_s(&d, bits_dx);
    if (draw && gw > 0) {
        int ox = x + scx(gx);
        int oy = y_baseline - scx(gh + gy);
        decode_runs(&d, gw, gh, ox, oy, color);
    }
    return scx(dx);
}

void display_draw_logisoso(int x, int y_baseline, uint16_t color, const char *s)
{
    if (!s) {
        return;
    }
    scale_set(1, 1);
    u8_bind(u8g2_font_logisoso58_tr);
    for (; *s; s++) {
        x += glyph_advance((unsigned char)*s, 1, x, y_baseline, color);
    }
}

int display_logisoso_width(const char *s)
{
    int w = 0;
    if (!s) {
        return 0;
    }
    scale_set(1, 1);
    u8_bind(u8g2_font_logisoso58_tr);
    for (; *s; s++) {
        w += glyph_advance((unsigned char)*s, 0, 0, 0, 0);
    }
    return w;
}

/* logisoso58 scaled to pct % (tiny panels: the clock has to fit the width) */
void display_draw_logisoso_pct(int x, int y_baseline, uint16_t color, const char *s, int pct)
{
    if (!s) {
        return;
    }
    if (pct < 1) {
        pct = 1;
    }
    scale_set(pct, 100);
    u8_bind(u8g2_font_logisoso58_tr);
    for (; *s; s++) {
        x += glyph_advance((unsigned char)*s, 1, x, y_baseline, color);
    }
    scale_set(1, 1);
}

int display_logisoso_width_pct(const char *s, int pct)
{
    if (!s) {
        return 0;
    }
    if (pct < 1) {
        pct = 1;
    }
    scale_set(pct, 100);
    u8_bind(u8g2_font_logisoso58_tr);
    int w = 0;
    for (; *s; s++) {
        w += glyph_advance((unsigned char)*s, 0, 0, 0, 0);
    }
    scale_set(1, 1);
    return w;
}

int display_logisoso_center_x(const char *s, int canvas_w)
{
    if (!s || !s[0]) {
        return canvas_w / 2;
    }
    scale_set(1, 1);
    u8_bind(u8g2_font_logisoso58_tr);
    int x = 0;
    int minx = 0;
    int maxx = 0;
    int any = 0;
    for (; *s; s++) {
        const uint8_t *g = find_glyph((unsigned char)*s);
        if (!g) {
            continue;
        }
        u8dec_t d = {.ptr = g, .bit_pos = 0};
        int gw = dec_u(&d, bits_w);
        (void)dec_u(&d, bits_h);
        int gx = dec_s(&d, bits_x);
        (void)dec_s(&d, bits_y);
        int dx = dec_s(&d, bits_dx);
        int left = x + gx;
        int right = left + gw;
        if (!any) {
            minx = left;
            maxx = right;
            any = 1;
        } else {
            if (left < minx) {
                minx = left;
            }
            if (right > maxx) {
                maxx = right;
            }
        }
        x += dx;
    }
    if (!any) {
        return canvas_w / 2;
    }
    return (canvas_w - (maxx - minx)) / 2 - minx;
}

int display_logisoso_height(void)
{
    u8_bind(u8g2_font_logisoso58_tr);
    return max_h;
}

int display_logisoso_ascent(void)
{
    u8_bind(u8g2_font_logisoso58_tr);
    /* Capital/digit rise. max_h includes glyphs that hang far below the baseline. */
    return s_font[13];
}

void display_draw_logisoso42(int x, int y_baseline, uint16_t color, const char *s)
{
    if (!s) {
        return;
    }
    scale_set(1, 1);
    u8_bind(u8g2_font_logisoso42_tr);
    for (; *s; s++) {
        x += glyph_advance((unsigned char)*s, 1, x, y_baseline, color);
    }
}

int display_logisoso42_width(const char *s)
{
    int w = 0;
    if (!s) {
        return 0;
    }
    scale_set(1, 1);
    u8_bind(u8g2_font_logisoso42_tr);
    for (; *s; s++) {
        w += glyph_advance((unsigned char)*s, 0, 0, 0, 0);
    }
    return w;
}

int display_logisoso42_height(void)
{
    u8_bind(u8g2_font_logisoso42_tr);
    return max_h;
}

void display_draw_script_pct(int x, int y_baseline, uint16_t color, const char *s, int pct)
{
    if (!s) {
        return;
    }
    if (pct < 1) {
        pct = 1;
    }
    scale_set(pct, 100);
    u8_bind(u8g2_font_mystery_quest_32_tr);
    for (; *s; s++) {
        x += glyph_advance((unsigned char)*s, 1, x, y_baseline, color);
    }
    scale_set(1, 1);
}

void display_draw_script(int x, int y_baseline, uint16_t color, const char *s)
{
    display_draw_script_pct(x, y_baseline, color, s, 100);
}

int display_script_width_pct(const char *s, int pct)
{
    if (!s) {
        return 0;
    }
    if (pct < 1) {
        pct = 1;
    }
    scale_set(pct, 100);
    u8_bind(u8g2_font_mystery_quest_32_tr);
    int w = 0;
    for (; *s; s++) {
        w += glyph_advance((unsigned char)*s, 0, 0, 0, 0);
    }
    scale_set(1, 1);
    return w;
}

void display_utf8_trim_tail(char *s)
{
    if (!s) {
        return;
    }
    size_t n = strlen(s);
    size_t i = n;
    while (i > 0 && ((unsigned char)s[i - 1] & 0xC0) == 0x80) {
        i--;  // back over continuation bytes
    }
    if (i == 0) {
        return;
    }
    unsigned char lead = (unsigned char)s[i - 1];
    size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    if (n - (i - 1) < need) {
        s[i - 1] = 0;  // the last character was cut: a lone lead byte drew as "\xD0"/"\xD1"
    }
}

static unsigned next_cp(const char **s)
{
    const unsigned char *p = (const unsigned char *)*s;
    if (p[0] < 0x80) {
        *s += 1;
        return p[0];
    }
    if ((p[0] & 0xf8) == 0xf0 && p[1] && p[2] && p[3]) {
        *s += 4;  // 4-byte char (emoji): no glyph, skip it whole instead of 4 junk glyphs
        return '?';
    }
    if ((p[0] & 0xe0) == 0xc0 && p[1]) {
        unsigned c = ((p[0] & 0x1f) << 6) | (p[1] & 0x3f);
        *s += 2;
        return c;
    }
    if ((p[0] & 0xf0) == 0xe0 && p[1] && p[2]) {
        unsigned c = ((p[0] & 0x0f) << 12) | ((p[1] & 0x3f) << 6) | (p[2] & 0x3f);
        *s += 3;
        return c;
    }
    *s += 1;
    return p[0];
}

void display_draw_utf8_ex(int x, int y_baseline, uint16_t color, const char *s, int scale)
{
    if (!s) {
        return;
    }
    scale_set(scale < 1 ? 1 : scale, 1);
    u8_bind(u8g2_font_unifont_t_cyrillic);
    while (*s) {
        x += glyph_advance(next_cp(&s), 1, x, y_baseline, color);
    }
    scale_set(1, 1);
}

void display_draw_utf8(int x, int y_baseline, uint16_t color, const char *s)
{
    display_draw_utf8_ex(x, y_baseline, color, s, 1);
}

int display_utf8_width_ex(const char *s, int scale)
{
    int w = 0;
    if (!s) {
        return 0;
    }
    scale_set(scale < 1 ? 1 : scale, 1);
    u8_bind(u8g2_font_unifont_t_cyrillic);
    while (*s) {
        w += glyph_advance(next_cp(&s), 0, 0, 0, 0);
    }
    scale_set(1, 1);
    return w;
}

/* Faux-bold unifont: every glyph is drawn bold + 1 times, 1 px apart (strokes get
 * bold + 1 px thick), and the pen moves on by the glyph advance + spacing px. */
static int utf8_bold_run(int x, int y_baseline, uint16_t color, const char *s, int bold, int spacing,
                         int draw)
{
    if (!s) {
        return 0;
    }
    if (bold < 0) {
        bold = 0;
    }
    scale_set(1, 1);
    u8_bind(u8g2_font_unifont_t_cyrillic);
    int x0 = x;
    while (*s) {
        unsigned cp = next_cp(&s);
        int adv = glyph_advance(cp, 0, 0, 0, 0);
        if (draw) {
            for (int i = 0; i <= bold; i++) {
                (void)glyph_advance(cp, 1, x + i, y_baseline, color);
            }
        }
        x += adv + spacing;
    }
    return x - x0;
}

void display_draw_utf8_bold(int x, int y_baseline, uint16_t color, const char *s, int bold, int spacing)
{
    (void)utf8_bold_run(x, y_baseline, color, s, bold, spacing, 1);
}

int display_utf8_width_bold(const char *s, int bold, int spacing)
{
    return utf8_bold_run(0, 0, 0, s, bold, spacing, 0);
}

int display_utf8_width(const char *s)
{
    return display_utf8_width_ex(s, 1);
}

/* Unifont scaled by pct/100. The pen advances in unscaled units, so small
 * fractions (e.g. 105%) accumulate instead of being lost per glyph. */
static int utf8_pct_run(int x, int y_baseline, uint16_t color, const char *s, int pct, int draw)
{
    if (!s) {
        return 0;
    }
    if (pct < 1) {
        pct = 1;
    }
    scale_set(pct, 100);
    s_round = 1;
    u8_bind(u8g2_font_unifont_t_cyrillic);
    int ux = 0;
    while (*s) {
        unsigned cp = next_cp(&s);
        /* glyph_advance scales dx; recover the unscaled advance via 1:1 query */
        s_round = 0;
        scale_set(1, 1);
        int adv = glyph_advance(cp, 0, 0, 0, 0);
        scale_set(pct, 100);
        s_round = 1;
        if (draw) {
            (void)glyph_advance(cp, 1, x + scx(ux), y_baseline, color);
        }
        ux += adv;
    }
    int w = scx(ux);
    s_round = 0;
    scale_set(1, 1);
    return w;
}

void display_draw_utf8_pct(int x, int y_baseline, uint16_t color, const char *s, int pct)
{
    (void)utf8_pct_run(x, y_baseline, color, s, pct, 1);
}

int display_utf8_width_pct(const char *s, int pct)
{
    return utf8_pct_run(0, 0, 0, s, pct, 0);
}

int display_utf8_chars(const char *s)
{
    int n = 0;
    if (!s) {
        return 0;
    }
    while (*s) {
        (void)next_cp(&s);
        n++;
    }
    return n;
}
