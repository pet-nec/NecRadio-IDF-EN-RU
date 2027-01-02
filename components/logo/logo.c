#include "esp_attr.h"
#include "logo.h"

#include "app_cores.h"
#include "app_features.h"
#include "art_search.h"
#include "cJSON.h"
#include "display.h"
#include "emg_meta.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "miniz.h"
#include "player.h"
#include "stations.h"
#include "tjpgd.h"
#include "wifi_sta.h"

#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "logo";

#define LOGO_N   (LOGO_WIDTH * LOGO_HEIGHT)
/* buffers for the biggest panel (480x320): the panel is a run-time choice on the DevKit */
#define LOGO_N_MAX (((70L * 480 + UI_BASE_W / 2) / UI_BASE_W) * ((48L * 320 + UI_BASE_H / 2) / UI_BASE_H))
#define LOGO_CAP (256 * 1024)  /* PSRAM; sites serve 1000+ px PNG logos of ~100 KB */

/* big lists live in PSRAM: internal RAM is needed by WiFi, lwIP and DMA */
EXT_RAM_BSS_ATTR static uint16_t s_pix[LOGO_N_MAX];   /* what the display shows */
/* decoders draw here; copied to s_pix only if the request is still current, so a
 * late download of the previous station can no longer paint over the new one */
EXT_RAM_BSS_ATTR static uint16_t s_work[LOGO_N_MAX];

/* Album cover (Yandex / Music Assistant): square, COVER_SIDE px; same decoders */
#define COVER_SIDE_MAX ((124L * 320 + UI_BASE_H / 2) / UI_BASE_H)
EXT_RAM_BSS_ATTR static uint16_t s_cpix[COVER_SIDE_MAX * COVER_SIDE_MAX];
EXT_RAM_BSS_ATTR static uint16_t s_cwork[COVER_SIDE_MAX * COVER_SIDE_MAX];
static volatile bool s_cover_ready;
static volatile bool s_cover_need;
EXT_RAM_BSS_ATTR static char s_cover_url[256];
EXT_RAM_BSS_ATTR static char s_cover_loaded[256];
static volatile uint32_t s_cover_gen;

/* Screensaver cover (logo_art_*): two full-screen buffers, one shown, one being drawn */
#define ART_SETTLE_MS 400   /* artist and title are set one after the other, jingles are short */
#define ART_TRIES     3      /* only when the network fails; "not found" is final */
static uint16_t *s_art_buf[2];
static int s_art_back;                       /* index of the one not shown */
static const uint16_t *volatile s_art_shown; /* NULL = wallpaper */
EXT_RAM_BSS_ATTR static char s_art_artist[96];
EXT_RAM_BSS_ATTR static char s_art_title[96];
EXT_RAM_BSS_ATTR static char s_art_hint[256]; /* cover link of the music service, big size */
EXT_RAM_BSS_ATTR static char s_art_air[256];  /* cover link of the radio song (emg_meta.c) */
static uint32_t s_art_air_gen;                /* player generation it belongs to */
static volatile uint32_t s_art_gen;
static volatile bool s_art_need;
static int s_art_fail;
static volatile TickType_t s_art_at; /* not before this moment */
static volatile TickType_t s_art_t0; /* when the song changed (for the log) */
static int s_cover_fail;
static TickType_t s_cover_retry_at;

/* where the decoders draw: the logo work buffer or the cover work buffer */
static int s_tw;
static int s_th;
static uint16_t *s_tgt;
static int s_fit[4]; /* x, y, w, h of the last picture inside the target */

static void target_logo(void)
{
    s_tw = LOGO_WIDTH;
    s_th = LOGO_HEIGHT;
    s_tgt = s_work;
}

static void target_cover(void)
{
    int side = COVER_SIDE;
    if (side > COVER_SIDE_MAX) {
        side = COVER_SIDE_MAX;
    }
    s_tw = side;
    s_th = side;
    s_tgt = s_cwork;
}
static bool s_ready;
static bool s_need;
static bool s_busy;
static bool s_skip;
static char s_url[256];
static char s_loaded[256];
/* logo_request() runs on the UI task, the download on logo_task. s_url was handed to
 * the HTTP client while the UI could rewrite it, and a finished OLD download cleared
 * the NEW request (wrong logo stuck). Each request gets a number; the task works on a
 * snapshot and only commits if the number is still current. */
static volatile uint32_t s_req_gen;
static portMUX_TYPE s_req_mux = portMUX_INITIALIZER_UNLOCKED;
static int s_fail;
static TickType_t s_retry_at;
static TickType_t s_req_at;
static bool s_from_stream;
/* Order: the station's own logo link (web/list) first; art sent by the stream
 * (ICY StreamUrl) only when the station has no link or its link failed. */
static bool s_st_failed;
static char s_stream_art[256];
static int s_stream_art_idx = -1;  /* station the stream art came with */

static const char *stream_art(void)
{
    return (s_stream_art_idx == stations_current()) ? s_stream_art : "";
}
static void (*s_redraw)(void);

static bool url_is_http(const char *u)
{
    return u && (strncmp(u, "http://", 7) == 0 || strncmp(u, "https://", 8) == 0);
}

static bool url_looks_like_image(const char *u)
{
    if (!url_is_http(u)) {
        return false;
    }
    char low[256];
    size_t n = strlen(u);
    if (n >= sizeof(low)) {
        n = sizeof(low) - 1;
    }
    for (size_t i = 0; i < n; i++) {
        low[i] = (char)tolower((unsigned char)u[i]);
    }
    low[n] = 0;
    return strstr(low, ".jpg") || strstr(low, ".jpeg") || strstr(low, ".png") || strstr(low, ".webp") ||
           strstr(low, "/covers/");
}

static const char *station_logo_url(void)
{
    const char *u = stations_logo(stations_current());
    return url_is_http(u) ? u : "";
}

static uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static uint32_t read_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void clear_pix(void)
{
    s_ready = false;
    for (int i = 0; i < LOGO_N; i++) {
        s_pix[i] = COL_BG;
    }
}

static void clear_work(void)
{
    for (int i = 0; i < s_tw * s_th; i++) {
        s_tgt[i] = COL_BG;
    }
}

static void logo_fit(uint32_t sw, uint32_t sh, int *ox, int *oy, int *dw, int *dh)
{
    if (sw == 0 || sh == 0) {
        *ox = 0;
        *oy = 0;
        *dw = s_tw;
        *dh = s_th;
        return;
    }
    if (sw * (uint32_t)s_th > sh * (uint32_t)s_tw) {
        *dw = s_tw;
        *dh = (int)((sh * (uint32_t)s_tw) / sw);
        if (*dh < 1) {
            *dh = 1;
        }
    } else {
        *dh = s_th;
        *dw = (int)((sw * (uint32_t)s_th) / sh);
        if (*dw < 1) {
            *dw = 1;
        }
    }
    *ox = (s_tw - *dw) / 2;
    *oy = (s_th - *dh) / 2;
    s_fit[0] = *ox;
    s_fit[1] = *oy;
    s_fit[2] = *dw;
    s_fit[3] = *dh;
}

static void put_px(int dx, int dy, uint8_t r, uint8_t g, uint8_t b)
{
    if (dx < 0 || dy < 0 || dx >= s_tw || dy >= s_th) {
        return;
    }
    s_tgt[dy * s_tw + dx] = rgb565(r, g, b);
}

static void put_a(int dx, int dy, uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    if (a == 0) {
        return;
    }
    if (a < 255) {
        uint16_t bg = COL_BG;
        uint8_t br = (uint8_t)(((bg >> 11) & 31) * 255 / 31);
        uint8_t bgc = (uint8_t)(((bg >> 5) & 63) * 255 / 63);
        uint8_t bb = (uint8_t)((bg & 31) * 255 / 31);
        r = (uint8_t)((r * a + br * (255 - a)) / 255);
        g = (uint8_t)((g * a + bgc * (255 - a)) / 255);
        b = (uint8_t)((b * a + bb * (255 - a)) / 255);
    }
    put_px(dx, dy, r, g, b);
}

static int paeth(int a, int b, int c)
{
    int p = a + b - c;
    int pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    if (pa <= pb && pa <= pc) {
        return a;
    }
    if (pb <= pc) {
        return b;
    }
    return c;
}

static bool decode_png(const uint8_t *data, int len)
{
    static const uint8_t sig[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    if (len < 33 || memcmp(data, sig, 8) != 0) {
        return false;
    }
    uint32_t w = 0, h = 0;
    uint8_t bit_depth = 0, color_type = 0, interlace = 0;
    uint8_t pal[256 * 3];
    uint8_t pal_a[256];
    int pal_n = 0;
    memset(pal_a, 255, 256);
    uint8_t *idat = heap_caps_malloc((size_t)len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!idat) {
        return false;
    }
    int idat_len = 0;
    int off = 8;
    while (off + 12 <= len) {
        uint32_t clen = read_be32(data + off);
        if (clen > (uint32_t)(len - off - 12)) {  /* unsigned: a huge clen no longer wraps negative */
            break;
        }
        const char *typ = (const char *)(data + off + 4);
        const uint8_t *cd = data + off + 8;
        if (memcmp(typ, "IHDR", 4) == 0 && clen >= 13) {
            w = read_be32(cd);
            h = read_be32(cd + 4);
            bit_depth = cd[8];
            color_type = cd[9];
            interlace = cd[12];
        } else if (memcmp(typ, "PLTE", 4) == 0) {
            pal_n = (int)clen / 3;
            if (pal_n > 256) {
                pal_n = 256;
            }
            memcpy(pal, cd, (size_t)pal_n * 3);
        } else if (memcmp(typ, "tRNS", 4) == 0 && color_type == 3) {
            int n = (int)clen;
            if (n > 256) {
                n = 256;
            }
            memcpy(pal_a, cd, (size_t)n);
        } else if (memcmp(typ, "IDAT", 4) == 0) {
            if (idat_len + (int)clen <= len) {
                memcpy(idat + idat_len, cd, clen);
                idat_len += (int)clen;
            }
        } else if (memcmp(typ, "IEND", 4) == 0) {
            break;
        }
        off += 12 + (int)clen;
    }
    int bpp = 0;
    if (color_type == 2) {
        bpp = 3;
    } else if (color_type == 6) {
        bpp = 4;
    } else if (color_type == 4) {
        bpp = 2;
    } else if (color_type == 0 || color_type == 3) {
        bpp = 1;
    }
    if (w == 0 || h == 0 || bit_depth != 8 || idat_len < 8 || interlace != 0 || bpp == 0 || w > 4096 ||
        h > 4096 || (uint32_t)w * h > 4000000UL) {  /* row by row in PSRAM: size only costs time */
        ESP_LOGW(TAG, "PNG skip %lux%lu", (unsigned long)w, (unsigned long)h);
        free(idat);
        return false;
    }
    const size_t dict_size = TINFL_LZ_DICT_SIZE;
    int stride = (int)w * bpp + 1;
    uint8_t *dict = heap_caps_malloc(dict_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    tinfl_decompressor *dec = heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *prev = heap_caps_calloc((size_t)w * (size_t)bpp + 4, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *cur = heap_caps_malloc((size_t)w * (size_t)bpp + 4, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *line = heap_caps_malloc((size_t)stride + 4, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!dict || !dec || !prev || !cur || !line) {
        free(idat);
        free(dict);
        free(dec);
        free(prev);
        free(cur);
        free(line);
        return false;
    }
    clear_work();
    int ox, oy, dw, dh;
    logo_fit(w, h, &ox, &oy, &dw, &dh);
    memset(dec, 0, sizeof(*dec));
    tinfl_init(dec);
    size_t in_off = 0, dict_pos = 0;
    int line_fill = 0;
    uint32_t y = 0;
    tinfl_status zst = TINFL_STATUS_BAD_PARAM;
    for (int step = 0; step < 20000 && y < h; step++) {
        size_t in_bytes = (size_t)idat_len - in_off;
        size_t next_off = dict_pos & (dict_size - 1);
        size_t out_bytes = dict_size - next_off;
        zst = tinfl_decompress(dec, idat + in_off, &in_bytes, dict, dict + next_off, &out_bytes,
                               TINFL_FLAG_PARSE_ZLIB_HEADER);
        in_off += in_bytes;
        for (size_t i = 0; i < out_bytes && y < h; i++) {
            line[line_fill++] = dict[(next_off + i) & (dict_size - 1)];
            if (line_fill < stride) {
                continue;
            }
            uint8_t f = line[0];
            const uint8_t *src = line + 1;
            for (uint32_t x = 0; x < w * (uint32_t)bpp; x++) {
                uint8_t a = (x >= (uint32_t)bpp) ? cur[x - bpp] : 0;
                uint8_t b = prev[x];
                uint8_t c = (x >= (uint32_t)bpp) ? prev[x - bpp] : 0;
                uint8_t v = src[x];
                if (f == 1) {
                    v = (uint8_t)(v + a);
                } else if (f == 2) {
                    v = (uint8_t)(v + b);
                } else if (f == 3) {
                    v = (uint8_t)(v + ((a + b) >> 1));
                } else if (f == 4) {
                    v = (uint8_t)(v + paeth(a, b, c));
                }
                cur[x] = v;
            }
            int dy = oy + (int)((y * (uint32_t)dh) / h);
            int dy2 = oy + (int)(((y + 1) * (uint32_t)dh) / h);
            if (dy2 <= dy) {
                dy2 = dy + 1;
            }
            for (uint32_t x = 0; x < w; x++) {
                uint8_t pr, pg, pb, pa = 255;
                if (color_type == 2) {
                    pr = cur[x * 3];
                    pg = cur[x * 3 + 1];
                    pb = cur[x * 3 + 2];
                } else if (color_type == 6) {
                    pr = cur[x * 4];
                    pg = cur[x * 4 + 1];
                    pb = cur[x * 4 + 2];
                    pa = cur[x * 4 + 3];
                } else if (color_type == 4) {
                    pr = pg = pb = cur[x * 2];
                    pa = cur[x * 2 + 1];
                } else if (color_type == 3) {
                    uint8_t idx = cur[x];
                    if (idx >= pal_n) {
                        idx = 0;
                    }
                    pr = pal[idx * 3];
                    pg = pal[idx * 3 + 1];
                    pb = pal[idx * 3 + 2];
                    pa = pal_a[idx];
                } else {
                    pr = pg = pb = cur[x];
                }
                if (pa == 0) {
                    continue;
                }
                int dx = ox + (int)((x * (uint32_t)dw) / w);
                int dx2 = ox + (int)(((x + 1) * (uint32_t)dw) / w);
                if (dx2 <= dx) {
                    dx2 = dx + 1;
                }
                for (int yy = dy; yy < dy2 && yy < s_th; yy++) {
                    for (int xx = dx; xx < dx2 && xx < s_tw; xx++) {
                        put_a(xx, yy, pr, pg, pb, pa);
                    }
                }
            }
            memcpy(prev, cur, (size_t)w * (size_t)bpp);
            line_fill = 0;
            y++;
        }
        dict_pos += out_bytes;
        if (zst == TINFL_STATUS_DONE) {
            break;
        }
        if ((int)zst < 0) {
            break;
        }
        if (out_bytes == 0 && in_bytes == 0) {
            break;
        }
    }
    free(dec);
    free(idat);
    free(dict);
    free(prev);
    free(cur);
    free(line);
    return y >= h;
}

typedef struct {
    const uint8_t *src;
    int src_len;
    int bit_pos;
    int code_size;
    int mask;
} gif_bits_t;

static int gif_read_code(gif_bits_t *b)
{
    int v = 0, got = 0;
    while (got < b->code_size) {
        int bi = b->bit_pos >> 3;
        if (bi >= b->src_len) {
            return -1;
        }
        int o = b->bit_pos & 7;
        int take = b->code_size - got;
        if (take > 8 - o) {
            take = 8 - o;
        }
        v |= ((b->src[bi] >> o) & ((1 << take) - 1)) << got;
        b->bit_pos += take;
        got += take;
    }
    return v & b->mask;
}

static bool gif_lzw(const uint8_t *src, int src_len, int min_code, uint8_t *out, int out_need)
{
    if (min_code < 2 || min_code > 8 || src_len <= 0) {
        return false;
    }
    int clear = 1 << min_code;
    int eoi = clear + 1;
    uint16_t *prefix = heap_caps_malloc(4096 * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *suffix = heap_caps_malloc(4096, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *stk = heap_caps_malloc(4096, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!prefix || !suffix || !stk) {
        free(prefix);
        free(suffix);
        free(stk);
        return false;
    }
    for (int i = 0; i < 4096; i++) {
        prefix[i] = 0xFFFF;
    }
    for (int i = 0; i < clear; i++) {
        suffix[i] = (uint8_t)i;
    }
    gif_bits_t bits = {.src = src, .src_len = src_len, .bit_pos = 0, .code_size = min_code + 1,
                       .mask = (1 << (min_code + 1)) - 1};
    int next_code = eoi + 1;
    int prev = -1;
    int out_n = 0;
    bool ok = false;
    while (out_n < out_need) {
        int code = gif_read_code(&bits);
        if (code < 0 || code == eoi) {
            break;
        }
        if (code == clear) {
            bits.code_size = min_code + 1;
            bits.mask = (1 << bits.code_size) - 1;
            next_code = eoi + 1;
            prev = -1;
            continue;
        }
        int t = code;
        if (t == next_code) {
            if (prev < 0) {
                break;
            }
            t = prev;
        } else if (t > next_code) {
            break;
        }
        int sp = 0;
        while (t >= clear) {
            if (sp >= 4095 || t >= 4096) {
                goto done;
            }
            stk[sp++] = suffix[t];
            t = prefix[t];
            if (t == 0xFFFF) {
                goto done;
            }
        }
        if (t < 0 || t >= 4096) {
            break;
        }
        stk[sp++] = suffix[t];
        uint8_t first = stk[sp - 1];
        while (sp > 0 && out_n < out_need) {
            out[out_n++] = stk[--sp];
        }
        if (code == next_code && out_n < out_need) {
            out[out_n++] = first;
        }
        if (prev >= 0 && next_code < 4096) {
            prefix[next_code] = (uint16_t)prev;
            suffix[next_code] = first;
            next_code++;
            if (next_code >= (1 << bits.code_size) && bits.code_size < 12) {
                bits.code_size++;
                bits.mask = (1 << bits.code_size) - 1;
            }
        }
        prev = code;
    }
    ok = (out_n > 0);
done:
    free(prefix);
    free(suffix);
    free(stk);
    return ok;
}

static int skip_gif_subs(const uint8_t *data, int len, int off)
{
    while (off < len) {
        uint8_t sz = data[off++];
        if (sz == 0) {
            return off;
        }
        if (off + sz > len) {
            return -1;
        }
        off += sz;
    }
    return -1;
}

static bool decode_gif(const uint8_t *data, int len)
{
    if (len < 13 || (memcmp(data, "GIF87a", 6) != 0 && memcmp(data, "GIF89a", 6) != 0)) {
        return false;
    }
    uint16_t gw = (uint16_t)(data[6] | (data[7] << 8));
    uint16_t gh = (uint16_t)(data[8] | (data[9] << 8));
    uint8_t gpack = data[10];
    bool has_gct = (gpack & 0x80) != 0;
    int gct_n = has_gct ? (2 << (gpack & 7)) : 0;
    int off = 13;
    const uint8_t *gpal = data + 13;
    if (has_gct) {
        off += gct_n * 3;
    }
    if (off >= len || gw == 0 || gh == 0 || (uint32_t)gw * gh > 512UL * 512UL) {
        return false;
    }
    int trans = -1;
    uint16_t iw = 0, ih = 0, il = 0, it = 0;
    const uint8_t *pal = gpal;
    int pal_n = gct_n;
    const uint8_t *lzw = NULL;
    int packed = 0;
    int min_code = 0;
    bool got = false;
    while (off < len && !got) {
        uint8_t b = data[off++];
        if (b == 0x3B) {
            break;
        }
        if (b == 0x21) {
            if (off >= len) {
                break;
            }
            uint8_t lab = data[off++];
            if (lab == 0xF9 && off + 6 <= len && data[off] == 4) {
                if (data[off + 1] & 1) {
                    trans = data[off + 4];
                }
            }
            off = skip_gif_subs(data, len, off);
            if (off < 0) {
                return false;
            }
            continue;
        }
        if (b != 0x2C || off + 9 > len) {
            return false;
        }
        il = (uint16_t)(data[off] | (data[off + 1] << 8));
        it = (uint16_t)(data[off + 2] | (data[off + 3] << 8));
        iw = (uint16_t)(data[off + 4] | (data[off + 5] << 8));
        ih = (uint16_t)(data[off + 6] | (data[off + 7] << 8));
        uint8_t ip = data[off + 8];
        off += 9;
        if (ip & 0x40) {
            return false;
        }
        if (ip & 0x80) {
            pal_n = 2 << (ip & 7);
            pal = data + off;
            off += pal_n * 3;
        }
        if (off >= len || iw == 0 || ih == 0) {
            return false;
        }
        min_code = data[off++];
        lzw = data + off;
        packed = 0;
        while (off < len) {
            uint8_t sz = data[off];
            if (sz == 0) {
                break;
            }
            packed += sz;
            off += 1 + sz;
        }
        got = true;
    }
    if (!got || iw == 0 || ih == 0) {
        return false;
    }
    uint8_t *comp = heap_caps_malloc((size_t)packed + 8, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!comp) {
        return false;
    }
    int n = 0, p = 0;
    int remain = (int)(data + len - lzw);
    while (remain > 0 && n < packed) {
        uint8_t sz = lzw[p++];
        remain--;
        if (sz == 0) {
            break;
        }
        if (sz > remain || n + sz > packed) {
            break;
        }
        memcpy(comp + n, lzw + p, sz);
        n += sz;
        p += sz;
        remain -= sz;
    }
    if (iw == 0 || ih == 0 || (uint32_t)iw * ih > 512u * 512u) {  /* frame size was unchecked */
        free(comp);
        return false;
    }
    int pix_n = (int)iw * (int)ih;
    uint8_t *idx = heap_caps_malloc((size_t)pix_n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!idx) {
        free(comp);
        return false;
    }
    bool ok = gif_lzw(comp, n, min_code, idx, pix_n);
    free(comp);
    if (!ok) {
        free(idx);
        return false;
    }
    clear_work();
    int ox, oy, dw, dh;
    logo_fit(gw, gh, &ox, &oy, &dw, &dh);
    for (int y = 0; y < (int)ih; y++) {
        int dy = oy + (int)(((it + y) * (uint32_t)dh) / gh);
        int dy2 = oy + (int)(((it + y + 1) * (uint32_t)dh) / gh);
        if (dy2 <= dy) {
            dy2 = dy + 1;
        }
        for (int x = 0; x < (int)iw; x++) {
            uint8_t i = idx[y * iw + x];
            if ((int)i == trans) {
                continue;
            }
            if (i >= pal_n) {
                i = 0;
            }
            uint8_t pr = pal[i * 3], pg = pal[i * 3 + 1], pb = pal[i * 3 + 2];
            int dx = ox + (int)(((il + x) * (uint32_t)dw) / gw);
            int dx2 = ox + (int)(((il + x + 1) * (uint32_t)dw) / gw);
            if (dx2 <= dx) {
                dx2 = dx + 1;
            }
            for (int yy = dy; yy < dy2 && yy < s_th; yy++) {
                for (int xx = dx; xx < dx2 && xx < s_tw; xx++) {
                    put_px(xx, yy, pr, pg, pb);
                }
            }
        }
    }
    free(idx);
    return true;
}

/* JPEG (most radio-browser favicons and stream covers are .jpg): TJpgDec from the
 * display component, RGB565 out, descaled while decoding. Baseline only. */
typedef struct {
    const uint8_t *p;
    size_t n;
    size_t i;
    int sw, sh;          /* decoded (descaled) size */
    int ox, oy, dw, dh;  /* placement in the logo box */
} logo_jpg_t;

static size_t logo_jpg_in(JDEC *jd, uint8_t *buff, size_t nbyte)
{
    logo_jpg_t *r = jd->device;
    size_t left = (r->i < r->n) ? (r->n - r->i) : 0;
    if (nbyte > left) {
        nbyte = left;
    }
    if (nbyte && buff) {
        memcpy(buff, r->p + r->i, nbyte);
    }
    r->i += nbyte;
    return nbyte;
}

static int logo_jpg_out(JDEC *jd, void *bitmap, JRECT *rect)
{
    logo_jpg_t *r = jd->device;
    const uint16_t *src = bitmap;
    int rw = (int)rect->right - (int)rect->left + 1;
    for (int y = (int)rect->top; y <= (int)rect->bottom && y < r->sh; y++) {
        const uint16_t *row = src + (size_t)(y - (int)rect->top) * (size_t)rw;
        int dy = r->oy + (y * r->dh) / r->sh;
        int dy2 = r->oy + ((y + 1) * r->dh) / r->sh;
        if (dy2 <= dy) {
            dy2 = dy + 1;
        }
        for (int x = (int)rect->left; x <= (int)rect->right && x < r->sw; x++) {
            uint16_t px = row[x - (int)rect->left];
            int dx = r->ox + (x * r->dw) / r->sw;
            int dx2 = r->ox + ((x + 1) * r->dw) / r->sw;
            if (dx2 <= dx) {
                dx2 = dx + 1;
            }
            for (int yy = dy; yy < dy2 && yy < s_th; yy++) {
                for (int xx = dx; xx < dx2 && xx < s_tw; xx++) {
                    if (xx >= 0 && yy >= 0) {
                        s_tgt[yy * s_tw + xx] = px;
                    }
                }
            }
        }
    }
    return 1;
}

static bool decode_jpeg(const uint8_t *data, int len)
{
    const size_t pool_sz = 16 * 1024;
    void *pool = heap_caps_malloc(pool_sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    JDEC *jd = heap_caps_malloc(sizeof(JDEC), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!pool || !jd) {
        free(pool);
        free(jd);
        return false;
    }
    logo_jpg_t r = {.p = data, .n = (size_t)len, .i = 0};
    JRESULT rc = jd_prepare(jd, logo_jpg_in, pool, pool_sz, &r);
    bool ok = false;
    if (rc != JDR_OK || jd->width == 0 || jd->height == 0) {
        ESP_LOGW(TAG, "JPEG prepare rc=%d (progressive JPEG is not supported)", (int)rc);
    } else {
        /* largest 1/2^n step that still covers the logo box */
        uint8_t scale = 0;
        while (scale < 3 && (jd->width >> (scale + 1)) >= s_tw &&
               (jd->height >> (scale + 1)) >= s_th) {
            scale++;
        }
        r.sw = (int)((jd->width + (1u << scale) - 1) >> scale);
        r.sh = (int)((jd->height + (1u << scale) - 1) >> scale);
        logo_fit((uint32_t)r.sw, (uint32_t)r.sh, &r.ox, &r.oy, &r.dw, &r.dh);
        clear_work();
        rc = jd_decomp(jd, logo_jpg_out, scale);
        ok = (rc == JDR_OK);
        if (!ok) {
            ESP_LOGW(TAG, "JPEG decomp rc=%d", (int)rc);
        }
    }
    free(jd);
    free(pool);
    return ok;
}

static int find_image_off(const uint8_t *data, int len)
{
    int lim = len - 8;
    if (lim > 64) {
        lim = 64;
    }
    for (int i = 0; i <= lim; i++) {
        if (data[i] == 0x89 && data[i + 1] == 0x50 && data[i + 2] == 0x4E && data[i + 3] == 0x47) {
            return i;
        }
        if (data[i] == 0x47 && data[i + 1] == 0x49 && data[i + 2] == 0x46 && data[i + 3] == 0x38) {
            return i;
        }
        if (data[i] == 0xFF && data[i + 1] == 0xD8 && data[i + 2] == 0xFF) {
            return i;
        }
    }
    return 0;
}

static bool decode_image(const uint8_t *data, int len)
{
    if (len < 8) {
        return false;
    }
    int off = find_image_off(data, len);
    data += off;
    len -= off;
    if (data[0] == 0x89 && data[1] == 0x50) {
        return decode_png(data, len);
    }
    if (data[0] == 0x47 && data[1] == 0x49 && data[2] == 0x46) {
        return decode_gif(data, len);
    }
    if (data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF) {
        return decode_jpeg(data, len);
    }
    ESP_LOGW(TAG, "not PNG/GIF/JPEG mag=%02X %02X %02X %02X", data[0], data[1], data[2], data[3]);
    return false;
}

typedef struct {
    uint8_t *buf;
    int cap;
    int n;
} acc_t;

static esp_err_t http_ev(esp_http_client_event_t *evt)
{
    acc_t *a = evt->user_data;
    if (evt->event_id == HTTP_EVENT_ON_DATA && evt->data && evt->data_len > 0 && a) {
        int room = a->cap - a->n;
        int n = evt->data_len < room ? evt->data_len : room;
        if (n > 0) {
            memcpy(a->buf + a->n, evt->data, (size_t)n);
            a->n += n;
        }
    }
    return ESP_OK;
}

/* GET into a new PSRAM buffer (LOGO_CAP, zero-terminated; free() it). Returns the HTTP code,
 * 0 = no connection or the transfer broke. */
static int http_fetch(const char *url, uint8_t **out, int *out_n, int *out_clen)
{
    *out = NULL;
    *out_n = 0;
    *out_clen = 0;
    uint8_t *buf = heap_caps_malloc(LOGO_CAP + 8, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        return 0;
    }
    acc_t acc = {.buf = buf, .cap = LOGO_CAP, .n = 0};
    bool tls = strncmp(url, "https://", 8) == 0;
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 8000,
        .buffer_size = 2048,
        .buffer_size_tx = strlen(url) > 300 ? 1536 : 512, /* a search for a Cyrillic title is long */
        .user_agent = "Mozilla/5.0 (Linux; Android 10) AppleWebKit/537.36 NecRadio/" FW_VERSION,
        .event_handler = http_ev,
        .user_data = &acc,
        .disable_auto_redirect = false,
        .max_redirection_count = 6,
        .keep_alive_enable = false,
        .skip_cert_common_name_check = false,
        .crt_bundle_attach = tls ? esp_crt_bundle_attach : NULL,
        .addr_type = HTTP_ADDR_TYPE_INET,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        free(buf);
        return 0;
    }
    esp_http_client_set_header(c, "Accept", "image/png,image/gif,image/jpeg,*/*;q=0.8");
    esp_http_client_set_header(c, "Accept-Encoding", "identity");
    esp_err_t err = esp_http_client_perform(c);
    int code = esp_http_client_get_status_code(c);
    *out_clen = (int)esp_http_client_get_content_length(c);
    esp_http_client_cleanup(c);
    buf[acc.n] = 0;
    *out = buf;
    *out_n = acc.n;
    return err == ESP_OK ? code : 0;
}

static bool fetch_logo(const char *url)
{
    s_skip = false;
    if (strlen(url) < 8) {
        return false;
    }
    ESP_LOGI(TAG, "GET %s", url);
    uint8_t *buf;
    int n;
    int clen;
    int code = http_fetch(url, &buf, &n, &clen);
    bool ok = false;
    if (clen > LOGO_CAP) {
        ESP_LOGW(TAG, "skip Content-Length %d", clen);
        s_skip = true;
    } else if (code == 200 && n > 32) {
        ok = decode_image(buf, n);
    }
    ESP_LOGI(TAG, "fetch code=%d bytes=%d ok=%d int=%u min=%u", code, n, ok ? 1 : 0,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    free(buf);
    return ok;
}

void logo_request(void)
{
    const char *u = station_logo_url();
    s_from_stream = false;
    s_st_failed = false;
    if (!u[0] && stream_art()[0]) {
        /* no link of its own: use what the stream already sent */
        u = stream_art();
        s_from_stream = true;
    }
    if (s_ready && s_loaded[0] && strcmp(s_loaded, u) == 0) {
        return;
    }
    /* Same URL already in flight — do not abort/restart on every UI paint. */
    if (s_need && s_url[0] && strcmp(s_url, u) == 0) {
        return;
    }
    clear_pix();
    portENTER_CRITICAL(&s_req_mux);
    strlcpy(s_url, u, sizeof(s_url));
    s_req_gen++;
    portEXIT_CRITICAL(&s_req_mux);
    s_loaded[0] = 0;
    s_fail = 0;
    s_retry_at = 0;
    s_req_at = xTaskGetTickCount();
    s_need = url_is_http(u);
}

void logo_request_url(const char *url)
{
    char u[256];
    if (!url) {
        return;
    }
    if (player_source() == SRC_YANDEX) {
        logo_cover_request(url); /* Music Assistant: StreamURL = the track's cover */
        return;
    }
    if (player_source() == SRC_AUDIUS || player_source() == SRC_JAMENDO) {
        return; /* the cover comes from the track list */
    }
    while (*url == ' ' || *url == '\'' || *url == '"') {
        url++;
    }
    strlcpy(u, url, sizeof(u));
    size_t n = strlen(u);
    while (n && (u[n - 1] == ' ' || u[n - 1] == '\'' || u[n - 1] == '"' || u[n - 1] == ';')) {
        u[--n] = 0;
    }
    if (!url_looks_like_image(u)) {
        return;
    }
    strlcpy(s_stream_art, u, sizeof(s_stream_art));
    s_stream_art_idx = stations_current();
    /* the station's own logo link wins; stream art only if there is none or it failed */
    if (station_logo_url()[0] && !s_st_failed) {
        return;
    }
    if (s_ready && s_loaded[0] && strcmp(s_loaded, u) == 0) {
        return;
    }
    if (s_need && s_url[0] && strcmp(s_url, u) == 0) {
        return;
    }
    s_from_stream = true;
    portENTER_CRITICAL(&s_req_mux);
    strlcpy(s_url, u, sizeof(s_url));
    s_req_gen++;
    portEXIT_CRITICAL(&s_req_mux);
    s_fail = 0;
    s_retry_at = 0;
    /* stream already running: do not wait the 8 s station-start delay */
    s_req_at = xTaskGetTickCount() - pdMS_TO_TICKS(8000);
    s_need = true;
}

const char *logo_url(void)
{
    if (s_loaded[0]) {
        return s_loaded;
    }
    if (url_is_http(s_url)) {
        return s_url;
    }
    return station_logo_url();
}

bool logo_ready(void)
{
    return s_ready;
}

const uint16_t *logo_pixels(void)
{
    return s_ready ? s_pix : NULL;
}

void logo_set_redraw(void (*fn)(void))
{
    s_redraw = fn;
}

/* one cover download; true = something was done (skip the logo this round) */
static bool cover_step(void)
{
    if (!s_cover_need || !wifi_sta_ready()) {
        return false;
    }
    if (s_cover_retry_at && (int32_t)(xTaskGetTickCount() - s_cover_retry_at) < 0) {
        return false;
    }
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < 14000 ||
        heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) < 4096) {
        return false;
    }
    char url[256];
    uint32_t gen;
    portENTER_CRITICAL(&s_req_mux);
    strlcpy(url, s_cover_url, sizeof(url));
    gen = s_cover_gen;
    portEXIT_CRITICAL(&s_req_mux);
    target_cover();
    bool ok = fetch_logo(url);
    target_logo();
    if (gen != s_cover_gen) {
        return true; /* a newer cover was asked for meanwhile */
    }
    if (ok) {
        int side = COVER_SIDE > COVER_SIDE_MAX ? COVER_SIDE_MAX : COVER_SIDE;
        memcpy(s_cpix, s_cwork, (size_t)side * side * sizeof(s_cpix[0]));
        s_cover_ready = true;
        s_cover_need = false;
        strlcpy(s_cover_loaded, url, sizeof(s_cover_loaded));
        if (s_redraw) {
            s_redraw();
        }
    } else if (s_skip || ++s_cover_fail >= 3) {
        s_cover_need = false;
        ESP_LOGW(TAG, "cover: give up");
    } else {
        s_cover_retry_at = xTaskGetTickCount() + pdMS_TO_TICKS(3000 * s_cover_fail);
    }
    return true;
}

/* Music Assistant image proxy: ask for a small JPEG. Yandex avatars: 200x200 instead of
 * 1000x1000 (~200 KB). side = 200, or 400 for the screensaver. */
static void cover_url_sized(const char *in, char *out, size_t n, int side)
{
    char px[16];
    snprintf(px, sizeof(px), "%dx%d", side, side);
    strlcpy(out, in, n);
    char *pp = strstr(out, "%%");
    if (pp) {
        char tail[256];
        strlcpy(tail, pp + 2, sizeof(tail));
        *pp = 0;
        strlcat(out, px, n);
        strlcat(out, tail, n);
        return;
    }
    if (strstr(out, "avatars.yandex.net/")) {
        char *slash = strrchr(out, '/');
        if (slash && strchr(slash, 'x') && slash[1] >= '0' && slash[1] <= '9') {
            *slash = 0;
            strlcat(out, "/", n);
            strlcat(out, px, n);
        }
        return;
    }
    char *ip = strstr(out, "/imageproxy");
    if (ip) {
        char *q = strchr(ip, '?');
        if (q) {
            *q = 0;
        }
        char qs[40];
        snprintf(qs, sizeof(qs), "?size=%d&fmt=jpeg", side);
        strlcat(out, qs, n);
        return;
    }
    if (side > 200) { /* the lists of Audius and Jamendo give links to small pictures */
        char *sz = strstr(out, "150x150");
        if (sz) {
            memcpy(sz, "480x480", 7);
        } else if ((sz = strstr(out, "width=200")) != NULL) {
            memcpy(sz, "width=500", 9);
        }
    }
}

void logo_cover_request(const char *url)
{
    char u[256];
    if (!url) {
        return;
    }
    while (*url == ' ' || *url == '\'' || *url == '"') {
        url++;
    }
    char raw[256];
    strlcpy(raw, url, sizeof(raw));
    size_t n = strlen(raw);
    while (n && (raw[n - 1] == ' ' || raw[n - 1] == '\'' || raw[n - 1] == '"' || raw[n - 1] == ';')) {
        raw[--n] = 0;
    }
    if (!url_is_http(raw)) {
        return;
    }
    char big[256];
    cover_url_sized(raw, big, sizeof(big), 400);
    portENTER_CRITICAL(&s_req_mux);
    strlcpy(s_art_hint, big, sizeof(s_art_hint));
    portEXIT_CRITICAL(&s_req_mux);
    cover_url_sized(raw, u, sizeof(u), 200);
    if ((s_cover_ready && strcmp(s_cover_loaded, u) == 0) || (s_cover_need && strcmp(s_cover_url, u) == 0)) {
        return;
    }
    portENTER_CRITICAL(&s_req_mux);
    strlcpy(s_cover_url, u, sizeof(s_cover_url));
    s_cover_gen++;
    portEXIT_CRITICAL(&s_req_mux);
    s_cover_fail = 0;
    s_cover_retry_at = 0;
    s_cover_need = true;
}

void logo_cover_clear(void)
{
    portENTER_CRITICAL(&s_req_mux);
    s_cover_gen++;
    s_art_hint[0] = 0;
    portEXIT_CRITICAL(&s_req_mux);
    s_cover_need = false;
    s_cover_ready = false;
    s_cover_loaded[0] = 0;
    s_cover_url[0] = 0;
}

const uint16_t *logo_cover_pixels(void)
{
    return s_cover_ready ? s_cpix : NULL;
}

int logo_cover_side(void)
{
    return COVER_SIDE > COVER_SIDE_MAX ? COVER_SIDE_MAX : COVER_SIDE;
}

/* Darken, so the clock stays readable on a white cover; more at the bottom (date line). */
static void art_dim(uint16_t *p)
{
    int band = TFT_H * 3 / 4;
    for (int y = 0; y < TFT_H; y++) {
        uint32_t k = 20; /* of 32 */
        if (y > band) {
            k -= (uint32_t)(10 * (y - band) / (TFT_H - band));
        }
        for (int x = 0; x < TFT_W; x++, p++) {
            uint32_t c = *p;
            uint32_t r = ((c >> 11) * k) >> 5;
            uint32_t g = (((c >> 5) & 63) * k) >> 5;
            uint32_t b = ((c & 31) * k) >> 5;
            *p = (uint16_t)((r << 11) | (g << 5) | b);
        }
    }
}

/* One row or column: the picture of n pixels at "from" becomes len pixels. Not evenly: the
 * middle (faces, text) stays almost as it is, the outer parts take most of the stretching. */
static void art_stretch_line(uint16_t *line, int step, int len, int from, int n, uint16_t *tmp)
{
    const float k = 1.2f; /* 1 = evenly, 1.5 = the very edge would be smeared without end */
    for (int i = 0; i < n; i++) {
        tmp[i] = line[(from + i) * step];
    }
    for (int i = 0; i < len; i++) {
        float u = (float)(2 * i + 1) / (float)len - 1.0f; /* -1 .. 1 */
        float s = ((k * u + (1.0f - k) * u * u * u) + 1.0f) * 0.5f * (float)n - 0.5f;
        s = s < 0.0f ? 0.0f : s > (float)(n - 1) ? (float)(n - 1) : s;
        int a = (int)s;
        int b = a + 1 < n ? a + 1 : a;
        uint32_t f = (uint32_t)((s - (float)a) * 32.0f);
        /* blend two RGB565 pixels at once: the colours spread over 32 bits with gaps */
        uint32_t pa = (tmp[a] | ((uint32_t)tmp[a] << 16)) & 0x07E0F81F;
        uint32_t pb = (tmp[b] | ((uint32_t)tmp[b] << 16)) & 0x07E0F81F;
        uint32_t m = ((pa * (32 - f) + pb * f) >> 5) & 0x07E0F81F;
        line[i * step] = (uint16_t)(m | (m >> 16));
    }
}

/* The whole cover is in the middle of the screen: widen it over the empty stripes. */
static void art_stretch(uint16_t *buf)
{
    const int x = s_fit[0], y = s_fit[1], w = s_fit[2], h = s_fit[3];
    uint16_t *tmp = heap_caps_malloc((size_t)(TFT_W > TFT_H ? TFT_W : TFT_H) * sizeof(uint16_t),
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!tmp) {
        return;
    }
    if (w < TFT_W && x >= 0) {
        for (int r = 0; r < TFT_H; r++) {
            art_stretch_line(buf + (size_t)r * TFT_W, 1, TFT_W, x, w, tmp);
        }
    }
    if (h < TFT_H && y >= 0) {
        for (int c = 0; c < TFT_W; c++) {
            art_stretch_line(buf + c, TFT_W, TFT_H, y, h, tmp);
        }
    }
    free(tmp);
}

enum { ART_NONE, ART_OK, ART_NET };

/* picture link -> back buffer */
static int art_picture(const char *url)
{
    s_tw = TFT_W;
    s_th = TFT_H;
    s_tgt = s_art_buf[s_art_back];
    vTaskPrioritySet(NULL, NR_PRIO_NET);
    bool ok = fetch_logo(url);
    vTaskPrioritySet(NULL, NR_PRIO_UI);
    if (ok) {
        art_stretch(s_tgt);
    }
    target_logo();
    return ok ? ART_OK : ART_NONE;
}

/* src: 0 iTunes, 1 Deezer, 2 the artist's photo on Deezer */
static int art_lookup(int src, const char *artist, const char *title, uint32_t gen)
{
    const size_t un = 1100;
    char *url = heap_caps_malloc(un, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!url) {
        return ART_NONE;
    }
    int side = TFT_W > TFT_H ? TFT_W : TFT_H;
    if (src == 0) {
        strlcpy(url, "https://itunes.apple.com/search?media=music&entity=song&limit=5", un);
        if (art_has_cyrillic(artist) || art_has_cyrillic(title)) {
            strlcat(url, "&country=RU", un); /* the US shop writes "Kino", "Zemfira" */
        }
        strlcat(url, "&term=", un);
    } else {
        strlcpy(url, src == 1 ? "https://api.deezer.com/search?limit=5&q="
                              : "https://api.deezer.com/search/artist?limit=5&q=", un);
    }
    art_url_add(url, un, artist);
    if (src < 2) {
        char t[96];
        art_clean_title(title, t, sizeof(t));
        art_url_add(url, un, " ");
        art_url_add(url, un, t);
    }
    uint8_t *json;
    int n;
    int clen;
    /* At the UI priority the TLS handshake shared the core with the weather clip and the
     * screen: under a 1.7 Mbit/s FLAC stream it took 17..22 s and the server hung up. */
    vTaskPrioritySet(NULL, NR_PRIO_NET);
    int code = http_fetch(url, &json, &n, &clen);
    vTaskPrioritySet(NULL, NR_PRIO_UI);
    char pic[256];
    bool found = false;
    if (code == 200 && n > 2) {
        const char *j = (const char *)json;
        found = src == 0   ? art_pick_itunes(j, artist, title, side, pic, sizeof(pic))
                : src == 1 ? art_pick_deezer(j, artist, title, side, pic, sizeof(pic))
                           : art_pick_deezer_artist(j, artist, side, pic, sizeof(pic));
    }
    free(json);
    free(url);
    ESP_LOGI(TAG, "art %s: code=%d %s", src == 0 ? "iTunes" : src == 1 ? "Deezer" : "artist photo", code,
             found ? "found" : "no match");
    if (!found) {
        return code == 0 || code == 429 || code >= 500 ? ART_NET : ART_NONE;
    }
    return gen == s_art_gen ? art_picture(pic) : ART_NONE; /* not for a song that is over */
}

/* one cover search for the screensaver; true = something was done */
static bool art_step(void)
{
    if (!s_art_need || (int32_t)(xTaskGetTickCount() - s_art_at) < 0 || !wifi_sta_ready()) {
        return false;
    }
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < 14000 ||
        heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) < 4096) {
        return false;
    }
    for (int i = 0; i < 2; i++) {
        if (!s_art_buf[i]) {
            s_art_buf[i] = heap_caps_malloc((size_t)TFT_W * TFT_H * sizeof(uint16_t),
                                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        }
        if (!s_art_buf[i]) {
            ESP_LOGW(TAG, "art: no PSRAM");
            s_art_need = false;
            return true;
        }
    }
    char raw[96];
    char artist[96];
    char title[96];
    char hint[256];
    portENTER_CRITICAL(&s_req_mux);
    strlcpy(raw, s_art_artist, sizeof(raw));
    strlcpy(title, s_art_title, sizeof(title));
    strlcpy(hint, s_art_hint, sizeof(hint));
    uint32_t gen = s_art_gen;
    bool air = s_art_air[0] && s_art_air_gen == player_gen() && player_source() == SRC_STREAM;
    if (air) {
        strlcpy(hint, s_art_air, sizeof(hint));
    }
    portEXIT_CRITICAL(&s_req_mux);
    art_fix_artist(raw, artist, sizeof(artist));
    play_source_t src = player_source();
    bool svc = src == SRC_YANDEX || src == SRC_AUDIUS || src == SRC_JAMENDO;

    int res = (svc || air) && hint[0] ? art_picture(hint) : ART_NONE;
    bool net = false;
    for (int i = 0; i < 3 && res != ART_OK && artist[0] && gen == s_art_gen; i++) {
        res = art_lookup(i, artist, title, gen);
        net |= res == ART_NET;
    }
    if (gen != s_art_gen) {
        return true; /* another song already */
    }
    if (res == ART_OK) {
        art_dim(s_art_buf[s_art_back]);
        s_art_shown = s_art_buf[s_art_back];
        s_art_back ^= 1;
        ESP_LOGI(TAG, "art: shown %u ms after the song change",
                 (unsigned)pdTICKS_TO_MS(xTaskGetTickCount() - s_art_t0));
    } else if (net && ++s_art_fail < ART_TRIES) {
        s_art_at = xTaskGetTickCount() + pdMS_TO_TICKS(5000 * s_art_fail);
        return true;
    } else {
        s_art_shown = NULL;
    }
    s_art_need = false;
    if (s_redraw) {
        s_redraw();
    }
    return true;
}

void logo_art_song_cover(uint32_t gen, const char *url)
{
    portENTER_CRITICAL(&s_req_mux);
    strlcpy(s_art_air, url, sizeof(s_art_air));
    s_art_air_gen = gen;
    portEXIT_CRITICAL(&s_req_mux);
}

void logo_art_track(const char *artist, const char *title)
{
    static TickType_t last_call;
    TickType_t now = xTaskGetTickCount();
    bool resumed = now - last_call > pdMS_TO_TICKS(3000); /* the screensaver has just started */
    last_call = now;
    artist = artist ? artist : "";
    title = title ? title : "";
    char a[sizeof(s_art_artist)];
    char t[sizeof(s_art_title)];
    strlcpy(a, artist, sizeof(a));
    strlcpy(t, title, sizeof(t));
    if (strcmp(a, s_art_artist) == 0 && strcmp(t, s_art_title) == 0) {
        return;
    }
    portENTER_CRITICAL(&s_req_mux);
    strlcpy(s_art_artist, a, sizeof(s_art_artist));
    strlcpy(s_art_title, t, sizeof(s_art_title));
    s_art_gen++;
    portEXIT_CRITICAL(&s_req_mux);
    s_art_fail = 0;
    s_art_t0 = now;
    s_art_at = now + pdMS_TO_TICKS(ART_SETTLE_MS);
    s_art_need = t[0] != 0;
    if (resumed || !t[0]) {
        /* otherwise the old cover stays until the new one is ready */
        bool had = s_art_shown != NULL;
        s_art_shown = NULL;
        if (had && s_redraw) {
            s_redraw();
        }
    }
}

const uint16_t *logo_art_pixels(void)
{
    return s_art_shown;
}

static void *art_json_malloc(size_t n)
{
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static void logo_task(void *arg)
{
    (void)arg;
    while (1) {
        if (!s_busy && (cover_step() || art_step())) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        if (s_need && !s_busy && wifi_sta_ready()) {
            /* Logos used to wait until playback stopped (and for the HTTP lock the stream
             * holds for its whole life), so a playing radio never showed one. Internal RAM
             * is no longer the limit (big tables moved to PSRAM): fetch while playing, a few
             * seconds after the station started. */
            if ((xTaskGetTickCount() - s_req_at) < pdMS_TO_TICKS(8000)) {
                vTaskDelay(pdMS_TO_TICKS(200));
                continue;
            }
            if (s_retry_at && (int32_t)(xTaskGetTickCount() - s_retry_at) < 0) {
                vTaskDelay(pdMS_TO_TICKS(200));
                continue;
            }
            /* mbedTLS (CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC) and lwIP/WiFi buffers live in PSRAM,
             * so a logo download costs only a few KB of internal RAM. The old 60 KB gate
             * dated from internal TLS buffers: with a stream playing only ~50 KB are free,
             * and the logo waited forever. Keep a reserve for WiFi/the stream instead.
             * The 30000/8192 gate was still too high: with every option on (BT, FM, SD, USB,
             * LAN update) a playing HTTPS stream leaves ~17-23 KB free and the largest block
             * is 7680, so the logo never started. A fetch takes only ~6-8 KB of internal RAM
             * (small http_client buffers; TLS and lwIP live in PSRAM). */
            size_t int_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
            size_t int_big = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
            if (int_free < 14000 || int_big < 4096) {
                static TickType_t s_heap_log;
                if ((xTaskGetTickCount() - s_heap_log) > pdMS_TO_TICKS(30000)) {
                    s_heap_log = xTaskGetTickCount();
                    ESP_LOGW(TAG, "waiting for internal RAM: free=%u block=%u (need 14000/4096)",
                             (unsigned)int_free, (unsigned)int_big);
                }
                vTaskDelay(pdMS_TO_TICKS(500));
                continue;
            }
            /* the lock is free when nothing plays; a running stream keeps it, then go anyway */
            bool locked = player_http_lock_timeout(80);
            s_busy = true;
            target_logo();
            char url[256];
            uint32_t gen;
            portENTER_CRITICAL(&s_req_mux);
            strlcpy(url, s_url, sizeof(url));
            gen = s_req_gen;
            portEXIT_CRITICAL(&s_req_mux);
            bool ok = fetch_logo(url);
            if (locked) {
                player_http_unlock();
            }
            if (gen != s_req_gen) {
                /* newer request owns the slot; keep whatever is already on screen */
                s_busy = false;
                continue;
            }
            if (ok) {
                s_need = false;
                memcpy(s_pix, s_work, (size_t)LOGO_N * sizeof(s_pix[0]));
                s_ready = true;
                strlcpy(s_loaded, url, sizeof(s_loaded));
                if (s_redraw) {
                    s_redraw();
                }
            } else {
                bool give_up = s_skip || s_fail + 1 >= 6;
                const char *art = stream_art();
                if (!s_from_stream && (give_up || art[0])) {
                    s_st_failed = true;  /* station link failed: stream art may be used */
                }
                if (!s_from_stream && s_st_failed && art[0] && strcmp(art, url) != 0) {
                    ESP_LOGI(TAG, "station logo failed, using stream art %s", art);
                    s_from_stream = true;
                    portENTER_CRITICAL(&s_req_mux);
                    strlcpy(s_url, art, sizeof(s_url));
                    s_req_gen++;
                    portEXIT_CRITICAL(&s_req_mux);
                    s_fail = 0;
                    s_retry_at = 0;
                    s_req_at = xTaskGetTickCount() - pdMS_TO_TICKS(8000);
                    s_need = true;
                } else if (give_up) {
                    s_need = false;
                    if (!s_ready) {
                        s_url[0] = 0;
                    }
                    ESP_LOGW(TAG, "give up");
                } else {
                    s_fail++;
                    s_retry_at = xTaskGetTickCount() + pdMS_TO_TICKS(4000 * s_fail);
                }
            }
            s_busy = false;
        }
        vTaskDelay(pdMS_TO_TICKS(250));
    }
}

esp_err_t logo_start(void)
{
    /* the search answers are ~10 KB of small strings: not in internal RAM */
    cJSON_Hooks hooks = {.malloc_fn = art_json_malloc, .free_fn = free};
    cJSON_InitHooks(&hooks);
    player_set_stream_url_cb(logo_request_url);
    target_logo();
    clear_pix();
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(
        logo_task, "logo", 12288, NULL, NR_PRIO_UI, NULL, NR_CORE_NET,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        xTaskCreatePinnedToCore(logo_task, "logo", 4096, NULL, NR_PRIO_UI, NULL, NR_CORE_NET);
    }
    emg_meta_start();
    return ESP_OK;
}
