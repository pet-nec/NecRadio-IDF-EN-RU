#include "wallpaper.h"
#include "display.h"
#include "board.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "miniz.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *TAG = "wallpaper";

#define WP_N (TFT_W * TFT_H)
#define WP_MAX_FILE 200000

extern const uint8_t _binary_bg_png_start[] asm("_binary_bg_png_start");
extern const uint8_t _binary_bg_png_end[] asm("_binary_bg_png_end");

static uint16_t *s_wp;
static bool s_ready;

static uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static uint32_t read_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void wp_put(int dx, int dy, uint8_t r, uint8_t g, uint8_t b)
{
    if (dx < 0 || dy < 0 || dx >= TFT_W || dy >= TFT_H) {
        return;
    }
    if (KIT_DISP == KDISP_ILI9341) {
    /* Richer, darker, warmer. UI colors are drawn later and stay as they are. */
    int rr = r;
    int gg = g;
    int bb = b;
    int avg = (rr + gg + bb) / 3;
    rr = avg + (rr - avg) * 3 / 2;
    gg = avg + (gg - avg) * 3 / 2;
    bb = avg + (bb - avg) * 3 / 2;
    rr = rr * 7 / 10;
    gg = gg * 7 / 10;
    bb = bb * 7 / 10;
    rr += rr / 3;
    gg -= gg / 12;
    bb /= 2;
    if (rr < 0) rr = 0;
    if (gg < 0) gg = 0;
    if (bb < 0) bb = 0;
    if (rr > 255) rr = 255;
    if (gg > 255) gg = 255;
    if (bb > 255) bb = 255;
    r = (uint8_t)rr;
    g = (uint8_t)gg;
    b = (uint8_t)bb;
    }
    s_wp[dy * TFT_W + dx] = rgb565(r, g, b);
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

    ESP_LOGI(TAG, "PNG %lu x %lu type=%u", (unsigned long)w, (unsigned long)h, color_type);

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
    if (w == 0 || h == 0 || bit_depth != 8 || idat_len < 8 || interlace != 0 || bpp == 0 || w > 1600 || h > 1600) {
        ESP_LOGW(TAG, "PNG reject");
        free(idat);
        return false;
    }

    if (!s_wp) {
        s_wp = heap_caps_malloc(WP_N * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_wp) {
            ESP_LOGE(TAG, "PSRAM OOM");
            free(idat);
            return false;
        }
    }
    for (int i = 0; i < WP_N; i++) {
        s_wp[i] = COL_BG;
    }

    const size_t dict_size = TINFL_LZ_DICT_SIZE;
    int stride = (int)w * bpp + 1;
    uint8_t *dict = heap_caps_malloc(dict_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    tinfl_decompressor *dec = heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    uint8_t *prev = calloc((size_t)w * (size_t)bpp + 4, 1);
    uint8_t *cur = malloc((size_t)w * (size_t)bpp + 4);
    uint8_t *line = malloc((size_t)stride + 4);
    if (!dict || !dec || !prev || !cur || !line) {
        ESP_LOGE(TAG, "PNG OOM");
        free(idat);
        free(dict);
        free(dec);
        free(prev);
        free(cur);
        free(line);
        return false;
    }

    int dw, dh, ox, oy;
    if (w * (uint32_t)TFT_H > h * (uint32_t)TFT_W) {
        dh = TFT_H;
        dw = (int)((w * (uint32_t)TFT_H) / h);
    } else {
        dw = TFT_W;
        dh = (int)((h * (uint32_t)TFT_W) / w);
    }
    if (dw < 1) {
        dw = 1;
    }
    if (dh < 1) {
        dh = 1;
    }
    ox = (TFT_W - dw) / 2;
    oy = (TFT_H - dh) / 2;

    memset(dec, 0, sizeof(*dec));
    tinfl_init(dec);
    size_t in_off = 0;
    size_t dict_pos = 0;
    int line_fill = 0;
    uint32_t y = 0;
    tinfl_status zst = TINFL_STATUS_BAD_PARAM;
    for (int step = 0; step < 80000 && y < h; step++) {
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
                if (pa < 128) {
                    continue;
                }
                int dx = ox + (int)((x * (uint32_t)dw) / w);
                int dx2 = ox + (int)(((x + 1) * (uint32_t)dw) / w);
                if (dx2 <= dx) {
                    dx2 = dx + 1;
                }
                for (int yy = dy; yy < dy2 && yy < TFT_H; yy++) {
                    if (yy < 0) {
                        continue;
                    }
                    for (int xx = dx; xx < dx2 && xx < TFT_W; xx++) {
                        if (xx < 0) {
                            continue;
                        }
                        wp_put(xx, yy, pr, pg, pb);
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
    if (y < h) {
        ESP_LOGW(TAG, "PNG incomplete y=%lu/%lu zst=%d", (unsigned long)y, (unsigned long)h, (int)zst);
        return false;
    }
    s_ready = true;
    ESP_LOGI(TAG, "ready");
    return true;
}

static bool load_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return false;
    }
    long sz = ftell(f);
    rewind(f);
    ESP_LOGI(TAG, "file %s %ld bytes", path, sz);
    if (sz < 33 || sz > WP_MAX_FILE) {
        fclose(f);
        return false;
    }
    uint8_t *buf = heap_caps_malloc((size_t)sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        fclose(f);
        return false;
    }
    size_t n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    bool ok = (n == (size_t)sz) && decode_png(buf, (int)sz);
    free(buf);
    return ok;
}

esp_err_t wallpaper_load(void)
{
    s_ready = false;
    if (load_file("/spiffs/bg.png")) {
        return ESP_OK;
    }
    const uint8_t *emb = _binary_bg_png_start;
    int emb_len = (int)(_binary_bg_png_end - _binary_bg_png_start);
    ESP_LOGI(TAG, "embedded bg.png %d bytes", emb_len);
    if (emb_len > 33 && decode_png(emb, emb_len)) {
        return ESP_OK;
    }
    ESP_LOGW(TAG, "none, brown bg");
    return ESP_ERR_NOT_FOUND;
}

void wallpaper_clear(void)
{
    unlink("/spiffs/bg.png");
    s_ready = false;
    wallpaper_load();
}

bool wallpaper_ready(void)
{
    return s_ready && s_wp;
}

const uint16_t *wallpaper_fb(void)
{
    return wallpaper_ready() ? s_wp : NULL;
}
