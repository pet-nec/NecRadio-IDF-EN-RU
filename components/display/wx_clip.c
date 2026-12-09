/* Weather strip player. One task reads /sd/weather/<name>.mjpeg, decodes the
 * whole clip into a short RGB565 cache, then the UI only stretches the next
 * frame into the 480x40 strip. Playing from memory keeps the motion even:
 * decoding each JPEG between frames was what made the clip look like slides. */

#include "display.h"
#include "board.h"
#include "app_cores.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "tjpgd.h"

#include <stdio.h>
#include <string.h>

static const char *TAG = "wxplay";

#define DEC_W 480
#define DEC_H 240
#define STRIP_H 40
#define STORE_W 240
#define CACHE_MAX 240
#define FILE_MAX (3 * 1024 * 1024)
#define POOL_SZ (16 * 1024)
#define PLAY_MIN_MS 20

static TaskHandle_t s_task;
static StaticTask_t s_wx_tcb;
static StackType_t s_wx_stack[8192] __attribute__((aligned(16)));
static SemaphoreHandle_t s_lock;
static char s_want[32];
static char s_loaded[32];
static char s_cached[32];
static char s_miss[32];
static uint8_t *s_file;
static int s_file_n;
static uint8_t *s_pool;
static uint16_t *s_back;
static uint16_t *s_cache;
static int s_cache_cap;
static int s_cache_n;
static int s_cache_done;
static int s_cw;
static int s_shown_i = -1;
static TickType_t s_shown_at;
static JDEC s_jd;
static int s_x, s_y, s_dst_w, s_dst_h;
static int s_dec_w, s_dec_h;
static int s_have;
static int s_placed;

typedef struct {
    int off;
    int len;
} fr_t;

static fr_t s_fr[CACHE_MAX];
static int s_fr_n;

typedef struct {
    const uint8_t *p;
    size_t n;
    size_t i;
} jpg_rd_t;

static size_t jpg_in(JDEC *jd, uint8_t *buff, size_t nbyte)
{
    jpg_rd_t *r = jd->device;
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

static int jpg_out(JDEC *jd, void *bitmap, JRECT *rect)
{
    (void)jd;
    if (!s_back) {
        return 0;
    }
    const uint16_t *src = bitmap;
    int rw = (int)rect->right - (int)rect->left + 1;
    for (int row = (int)rect->top; row <= (int)rect->bottom; row++) {
        if (row >= 0 && row < s_dec_h && rect->left < s_dec_w) {
            int left = (int)rect->left;
            int copy = rw;
            const uint16_t *s = src;
            if (left < 0) {
                s -= left;
                copy += left;
                left = 0;
            }
            if (left + copy > s_dec_w) {
                copy = s_dec_w - left;
            }
            if (copy > 0) {
                memcpy(s_back + (size_t)row * DEC_W + (size_t)left, s,
                       (size_t)copy * sizeof(uint16_t));
            }
        }
        src += rw;
    }
    return 1;
}

static int bufs_ready(void)
{
    if (!s_back) {
        s_back = heap_caps_malloc((size_t)DEC_W * DEC_H * sizeof(uint16_t),
                                  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (!s_pool) {
        s_pool = heap_caps_malloc(POOL_SZ, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (!s_pool) {
        s_pool = heap_caps_malloc(POOL_SZ, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    return s_back && s_pool;
}

static const char *clip_name(int code, float temp_c, float wind_kmh, int night)
{
    int storm = code >= 95;
    int snow = (code >= 71 && code <= 77) || (code >= 85 && code <= 86);
    int rain = (code >= 51 && code <= 67) || (code >= 80 && code <= 82);
    int fog = code == 45 || code == 48;
    int windy = wind_kmh >= 40.0f;
    if (storm) {
        return night ? "thunderstorm_night" : "thunderstorm_day";
    }
    if (snow) {
        return night ? "snow_night" : "snow_day";
    }
    if (rain) {
        return night ? "rain_night" : "rain";
    }
    if (fog) {
        return night ? "fog_night" : "fog_day";
    }
    if (windy) {
        return night ? "windy_night" : "windy_day";
    }
    if (temp_c >= 30.0f) {
        return "hot";
    }
    if (code <= 0) {
        return "clear";
    }
    if (code == 1) {
        return night ? "clear" : "sunny";
    }
    if (code == 2) {
        return night ? "cloudy_night" : "partly_sunny";
    }
    return night ? "cloudy_night" : "cloudy_day";
}

static void place_once(void)
{
    if (s_placed) {
        return;
    }
    s_x = 0;
    s_y = 0;
    s_dst_w = TFT_W;
    s_dst_h = STRIP_H;
    s_placed = 1;
}

static void free_file(void)
{
    if (s_file) {
        heap_caps_free(s_file);
        s_file = NULL;
    }
    s_file_n = 0;
}

static void retire_cache(void)
{
    uint16_t *old;
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    old = s_cache;
    s_cache = NULL;
    s_cache_cap = 0;
    s_cache_n = 0;
    s_cache_done = 0;
    s_have = 0;
    s_shown_i = -1;
    s_cached[0] = 0;
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
    if (old) {
        heap_caps_free(old);
    }
}

/* 1 when the UI asked for a different clip. Leaving the tab clears the request
 * and must not throw the decoded frames away. */
static int want_replaced(const char *name)
{
    int replaced;
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    replaced = s_want[0] && name && strcmp(s_want, name) != 0;
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
    return replaced;
}

static int load_file(const char *name)
{
    char path[64];
    FILE *fp;
    long n;
    size_t got;

    free_file();
    snprintf(path, sizeof(path), "/sd/weather/%s.mjpeg", name);
    fp = fopen(path, "rb");
    if (!fp) {
        if (strcmp(s_miss, name) != 0) {
            ESP_LOGW(TAG, "нет файла %s", path);
            strlcpy(s_miss, name, sizeof(s_miss));
        }
        return 0;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return 0;
    }
    n = ftell(fp);
    if (n < 4 || n > FILE_MAX || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return 0;
    }
    s_file = heap_caps_malloc((size_t)n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_file) {
        fclose(fp);
        ESP_LOGE(TAG, "нет памяти на %s", path);
        return 0;
    }
    got = fread(s_file, 1, (size_t)n, fp);
    fclose(fp);
    if (got != (size_t)n) {
        free_file();
        return 0;
    }
    s_file_n = (int)n;
    s_miss[0] = 0;
    return 1;
}

static int scan_frames(void)
{
    const uint8_t *p = s_file;
    int n = s_file_n;
    int i = 0;

    s_fr_n = 0;
    while (i + 1 < n && s_fr_n < CACHE_MAX) {
        if (p[i] == 0xFF && p[i + 1] == 0xD8) {
            int start = i;
            i += 2;
            while (i + 1 < n) {
                if (p[i] == 0xFF && p[i + 1] == 0xD9) {
                    i += 2;
                    s_fr[s_fr_n].off = start;
                    s_fr[s_fr_n].len = i - start;
                    s_fr_n++;
                    break;
                }
                i++;
            }
        } else {
            i++;
        }
    }
    return s_fr_n;
}

static int decode_span(const uint8_t *p, int n)
{
    jpg_rd_t rd = {.p = p, .n = (size_t)n, .i = 0};
    JRESULT rc = jd_prepare(&s_jd, jpg_in, s_pool, POOL_SZ, &rd);
    uint8_t scale = 0;

    if (rc != JDR_OK || s_jd.width < 8 || s_jd.height < 8) {
        return 0;
    }
    /* Keep about two strip-heights of detail. A 480x320 frame becomes 120x80,
     * which is enough for a 40 px banner and several times faster to decode. */
    while (scale < 3 && (s_jd.height >> (scale + 1)) >= (STRIP_H * 2)) {
        scale++;
    }
    while (scale < 3 &&
           ((s_jd.width >> scale) > DEC_W || (s_jd.height >> scale) > DEC_H)) {
        scale++;
    }
    s_dec_w = (int)(s_jd.width >> scale);
    s_dec_h = (int)(s_jd.height >> scale);
    if (s_dec_w > DEC_W) {
        s_dec_w = DEC_W;
    }
    if (s_dec_h > DEC_H) {
        s_dec_h = DEC_H;
    }
    if (s_dec_w < 1 || s_dec_h < 1) {
        return 0;
    }
    rc = jd_decomp(&s_jd, jpg_out, scale);
    return rc == JDR_OK;
}

static int alloc_cache(int frames)
{
    int n = frames;
    if (n > CACHE_MAX) {
        n = CACHE_MAX;
    }
    while (n >= 4) {
        size_t bytes = (size_t)n * (size_t)s_cw * STRIP_H * sizeof(uint16_t);
        s_cache = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_cache) {
            s_cache_cap = n;
            return 1;
        }
        n /= 2;
    }
    s_cache_cap = 0;
    return 0;
}

static void resample_slot(int slot)
{
    uint16_t *dst = s_cache + (size_t)slot * (size_t)s_cw * STRIP_H;
    int sw = s_dec_w;
    int sh = s_dec_h;

    for (int dy = 0; dy < STRIP_H; dy++) {
        int sy = (dy * sh) / STRIP_H;
        const uint16_t *src;
        uint16_t *row;
        if (sy >= sh) {
            sy = sh - 1;
        }
        src = s_back + (size_t)sy * DEC_W;
        row = dst + (size_t)dy * (size_t)s_cw;
        if (sw == s_cw) {
            memcpy(row, src, (size_t)s_cw * sizeof(uint16_t));
        } else {
            for (int dx = 0; dx < s_cw; dx++) {
                int sx = (dx * sw) / s_cw;
                if (sx >= sw) {
                    sx = sw - 1;
                }
                row[dx] = src[sx];
            }
        }
    }
}

static void publish(int n, int done)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    s_cache_n = n;
    s_cache_done = done;
    s_have = n > 0;
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

static int build_clip(const char *name)
{
    int filled = 0;
    TickType_t t0;

    retire_cache();
    if (!load_file(name) || !scan_frames()) {
        free_file();
        return 0;
    }
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    strlcpy(s_cached, name, sizeof(s_cached));
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
    t0 = xTaskGetTickCount();
    for (int i = 0; i < s_fr_n; i++) {
        if (want_replaced(name)) {
            free_file();
            retire_cache();
            return 0;
        }
        if (!decode_span(s_file + s_fr[i].off, s_fr[i].len)) {
            continue;
        }
        if (!s_cache) {
            s_cw = s_dec_w;
            if (s_cw > STORE_W) {
                s_cw = STORE_W;
            }
            if (s_cw < 1 || !alloc_cache(s_fr_n)) {
                ESP_LOGE(TAG, "нет памяти на кадры");
                free_file();
                retire_cache();
                return 0;
            }
        }
        if (filled >= s_cache_cap) {
            break;
        }
        resample_slot(filled);
        filled++;
        publish(filled, 0); /* show this frame now; the rest keep filling in */
        vTaskDelay(1);
    }
    free_file();
    if (filled < 1) {
        retire_cache();
        return 0;
    }
    publish(filled, 1);
    ESP_LOGI(TAG, "%s %d кадров за %u мс", name, filled,
             (unsigned)pdTICKS_TO_MS(xTaskGetTickCount() - t0));
    return 1;
}

static void player_task(void *arg)
{
    char want[32];

    (void)arg;
    for (;;) {
        if (!bufs_ready()) {
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        if (s_lock) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
        }
        strlcpy(want, s_want, sizeof(want));
        if (s_lock) {
            xSemaphoreGive(s_lock);
        }
        if (!want[0]) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        if (strcmp(s_loaded, want) != 0) {
            if (!build_clip(want)) {
                vTaskDelay(pdMS_TO_TICKS(500));
                continue;
            }
            strlcpy(s_loaded, want, sizeof(s_loaded));
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

static void ensure_task(void)
{
    if (s_task) {
        return;
    }
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    place_once();
    /* Static stack: USB host eats the internal heap, and a late 8 KB alloc
     * then fails. The task never starts and the strip stays empty. Same core
     * as the UI. After the clip is cached the task sleeps. */
    s_task = xTaskCreateStaticPinnedToCore(player_task, "wxplay", sizeof(s_wx_stack),
                                           NULL, NR_PRIO_UI, s_wx_stack, &s_wx_tcb,
                                           NR_CORE_UI);
    if (!s_task) {
        ESP_LOGE(TAG, "task");
    }
}

void display_weather_clip_stop(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    s_want[0] = 0;
    s_have = 0;
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

void display_weather_clip_paint(void)
{
    int sw;
    int sh;
    int dw;
    int dh;
    int idx;
    const uint16_t *frame;
    uint16_t rowpx[480];

    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    if (!s_have || !s_cache || s_cache_n < 1 || s_cw < 1) {
        if (s_lock) {
            xSemaphoreGive(s_lock);
        }
        return;
    }
    idx = s_shown_i;
    if (idx < 0 || idx >= s_cache_n) {
        idx = 0;
    }
    sw = s_cw;
    sh = STRIP_H;
    frame = s_cache + (size_t)idx * (size_t)sw * (size_t)sh;
    dw = s_dst_w > 0 ? s_dst_w : sw;
    dh = s_dst_h > 0 ? s_dst_h : sh;
    if (dw > 480) {
        dw = 480;
    }
    if (dh > sh) {
        dh = sh;
    }
    for (int dy = 0; dy < dh; dy++) {
        const uint16_t *src = frame + (size_t)dy * (size_t)sw;
        for (int dx = 0; dx < dw; dx++) {
            int sx = (dx * sw) / dw;
            if (sx >= sw) {
                sx = sw - 1;
            }
            rowpx[dx] = src[sx];
        }
        display_blit(s_x, s_y + dy, dw, 1, rowpx);
    }
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
    if (TFT_H >= 280) {
        /* The strip covers this title. Draw it again after every frame, or it
         * only shows on the 5 s page redraw. */
        display_draw_script(6, 38, COL_HEADER, "NecRadio");
    }
}

int display_weather_clip_begin(int fetched, int code, float temp_c, float wind_kmh, int night)
{
    if (TFT_H < 280) {
        display_weather_clip_stop();
        return 0;
    }
    const char *name;
    if (!fetched) {
        display_weather_clip_stop();
        return 0;
    }
    ensure_task();
    place_once();
    name = clip_name(code, temp_c, wind_kmh, night);
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    if (strcmp(s_want, name) != 0) {
        strlcpy(s_want, name, sizeof(s_want));
    }
    /* Same clip already decoded: draw it on this refresh, don't build it again. */
    if (s_cache && s_cache_n > 0 && strcmp(s_cached, name) == 0) {
        s_have = 1;
    } else if (s_cached[0] && strcmp(s_cached, name) != 0) {
        s_have = 0;
    }
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
    return s_y + (s_dst_h > 0 ? s_dst_h : STRIP_H);
}

int display_weather_clip_tick(void)
{
    TickType_t now = xTaskGetTickCount();
    int n;
    int done;
    int cur;
    int nxt;

    if (s_shown_i >= 0 && (now - s_shown_at) < pdMS_TO_TICKS(PLAY_MIN_MS)) {
        return 0;
    }
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    n = s_cache_n;
    done = s_cache_done;
    cur = s_shown_i;
    if (n < 1 || !s_cache) {
        if (s_lock) {
            xSemaphoreGive(s_lock);
        }
        return 0;
    }
    if (cur < 0) {
        nxt = 0;
    } else if (cur + 1 < n) {
        nxt = cur + 1;
    } else if (done) {
        nxt = 0;
    } else {
        if (s_lock) {
            xSemaphoreGive(s_lock);
        }
        return 0;
    }
    if (nxt == cur) {
        if (s_lock) {
            xSemaphoreGive(s_lock);
        }
        return 0;
    }
    s_shown_i = nxt;
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
    s_shown_at = now;
    display_weather_clip_paint();
#if defined(DISP_AXS15231B_QSPI)
    display_flush();
#else
    display_flush_rect(s_x, s_y, s_dst_w > 0 ? s_dst_w : s_cw,
                       s_dst_h > 0 ? s_dst_h : STRIP_H);
#endif
    return 1;
}
