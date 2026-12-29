/* Firmware update from a folder on the LAN.
 *
 * The .bin is either in a PC folder served over plain HTTP (tools/update_server) or on
 * the internet over HTTPS, e.g. a GitHub release asset
 * (https://github.com/<user>/<repo>/releases/latest/download/NecRadio-update.bin, which
 * answers with a 302 to the asset host). If that saved address is a GitHub release
 * of one of the published universal images, the fetch uses the file for this board
 * (NecRadio-update.bin / NecRadio-devkit-update.bin). Both voice sets are in every
 * image now, so an address saved by an older English radio (...-en.bin) is mapped to
 * the same file. Any other address (a PC folder, a renamed file) is requested unchanged.
 * The radio reads only the first bytes of the .bin (image header + esp_app_desc_t) every few minutes and
 * compares its ELF SHA-256 with the running program. A different build = "update
 * available"; the web page shows a banner and, on request, the radio downloads the file
 * and installs it into the other OTA slot, then reboots. Settings are not touched.
 *
 * Some releases also change what a web update cannot write (the bootloader). Such a release
 * has a higher "level" in NecRadio-notice.json next to the .bin; a radio whose bootloader
 * carries a lower one gets the message from that file instead of the Install button.
 *
 * One worker task does both the checks and the install, so they never overlap. Its stack
 * is in PSRAM (internal RAM is short while a stream plays); only the flash writes of an
 * install run in a short-lived small internal-stack task, because they switch the cache off. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_crt_bundle.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"

#include "app_cores.h"
#include "board.h"
#include "netupd.h"
#include "player.h"
#include "wifi_sta.h"
#include "nr_lang.h"

static const char *TAG = "netupd";

#define NU_NVS_NS "netupd"
#define NU_NVS_URL "url"
/* Used while NVS has no saved address (new radio, full flash erased NVS). A saved
 * address wins, and a saved empty one means "updates off". The file name is
 * rewritten for DevKit / English radios by prepare_fetch_url(). */
#ifndef NU_DEFAULT_URL
#define NU_DEFAULT_URL "https://github.com/pet-nec/NecRadio-IDF-EN-RU/releases/latest/download/NecRadio-update.bin"
#endif
/* background check and "the open web page wants a fresher one": LAN folder often,
 * internet (TLS handshake, GitHub) more rarely */
#define NU_PERIOD_LAN_MS (3 * 60 * 1000)
#define NU_PERIOD_NET_MS (30 * 60 * 1000)
#define NU_STALE_LAN_MS (45 * 1000)
#define NU_STALE_NET_MS (5 * 60 * 1000)
#define NU_MAX_REDIRECTS 5
#define NU_HEAD_LEN (sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(esp_app_desc_t))
#define NU_BIT_CHECK 1u
#define NU_BIT_INSTALL 2u

typedef enum {
    NU_IDLE = 0,
    NU_CHECKING,
    NU_DOWNLOADING,
    NU_DONE,
} nu_state_t;

static TaskHandle_t s_task;
static char s_url[256];
static volatile nu_state_t s_state;
static volatile int s_pct;
static volatile int s_avail;
static volatile int s_reach;        /* 1 = the last check got a valid image */
static char s_ver[32];
static char s_date[16];
static char s_time[16];
static char s_err[128];  /* Cyrillic messages take 2 bytes per letter */
static volatile int64_t s_last_check_us;
static volatile int s_big;          /* the last checked image is larger than the free OTA slot */

/* usb_notice.json (written by release.bat) is in the program and, as NecRadio-notice.json,
 * in every GitHub release. "level" grows with each release that needs a USB flash. */
#define NU_NOTICE_ASSET "NecRadio-notice.json"
#define NU_NOTICE_MAX 4096
#define NU_BOOT_SIZE 0x8000 /* the partition table follows */

extern const char usb_notice_start[] asm("_binary_usb_notice_json_start");

typedef struct {
    int level;
    char ver[32];
    char ru[640];
    char en[640];
} nu_notice_t;

static int s_usb_have;              /* level of the bootloader in flash, 0 = no mark */
static nu_notice_t *s_usb_own;      /* this program wants a newer bootloader (NULL = fine) */
static nu_notice_t *s_usb_new;      /* text of the release on the server */
static volatile int s_usb_need;     /* ... which this radio may only get over USB */

static bool notice_parse(const char *txt, nu_notice_t *n)
{
    memset(n, 0, sizeof(*n));
    cJSON *j = cJSON_Parse(txt);
    const cJSON *lv = cJSON_GetObjectItem(j, "level");
    bool ok = cJSON_IsNumber(lv);
    if (ok) {
        const char *v = cJSON_GetStringValue(cJSON_GetObjectItem(j, "version"));
        const char *ru = cJSON_GetStringValue(cJSON_GetObjectItem(j, "ru"));
        const char *en = cJSON_GetStringValue(cJSON_GetObjectItem(j, "en"));
        n->level = lv->valueint;
        strlcpy(n->ver, v ? v : "", sizeof(n->ver));
        strlcpy(n->ru, ru ? ru : "", sizeof(n->ru));
        strlcpy(n->en, en ? en : "", sizeof(n->en));
    }
    cJSON_Delete(j);
    return ok;
}

static nu_notice_t *notice_alloc(void)
{
    return heap_caps_calloc(1, sizeof(nu_notice_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

/* The mark "NRUSBLVL=n;" of bootloader_components/nr_backlight_off/hooks.c. Call from a
 * task with an internal stack: reading flash switches the cache off. */
static int boot_usb_level(void)
{
    static const char mark[] = "NRUSBLVL=";
    const size_t ml = sizeof(mark) - 1;
    const size_t step = 1024, tail = 24; /* overlap: the mark may cross a block edge */
    char *b = heap_caps_malloc(step + tail + 1, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    int level = 0;
    if (!b) {
        return 0;
    }
    for (size_t off = 0; off < NU_BOOT_SIZE && !level; off += step) {
        size_t n = off + step + tail <= NU_BOOT_SIZE ? step + tail : step;
        if (esp_flash_read(NULL, b, off, n) != ESP_OK) {
            break;
        }
        b[n] = 0;
        for (size_t i = 0; i < step && i + ml < n; i++) {
            if (b[i] == mark[0] && memcmp(b + i, mark, ml) == 0) {
                level = atoi(b + i + ml);
                break;
            }
        }
    }
    free(b);
    return level;
}

static void usb_level_init(void)
{
    s_usb_have = boot_usb_level();
    s_usb_new = notice_alloc();
    nu_notice_t *own = notice_alloc();
    if (own && notice_parse(usb_notice_start, own) && own->level > s_usb_have) {
        s_usb_own = own;
        ESP_LOGW(TAG, "bootloader level %d, this version needs %d: flash once over USB", s_usb_have, own->level);
    } else {
        free(own);
    }
}

/* Slots of the current layout are 5 MB; the old layout had 3 MB ones. */
#define NU_SLOT_NEW_LAYOUT 0x500000

bool netupd_layout_old(void)
{
    const esp_partition_t *p = esp_ota_get_running_partition();
    return p && p->size < NU_SLOT_NEW_LAYOUT;
}

/* An image larger than the other OTA slot cannot be installed: say why instead of
 * downloading 3 MB and failing with "OTA write failed". len <= 0 = size unknown. */
static int image_too_big(int64_t len)
{
    const esp_partition_t *dst = esp_ota_get_next_update_partition(NULL);
    return dst && len > 0 && len > (int64_t)dst->size;
}

#define NU_ERR_TOO_BIG TR("новая прошивка больше раздела: нужна перепрошивка по USB", \
                          "new firmware is larger than the slot: reflash over USB")

static int url_is_https(void)
{
    return strncasecmp(s_url, "https://", 8) == 0;
}

/* One image per board, both languages. */
#if defined(NEC_BOARD_S3DEVKIT)
#define NU_ASSET "NecRadio-devkit-update.bin"
#else
#define NU_ASSET "NecRadio-update.bin"
#endif

/* The names CI publishes. The -en names are copies of the plain ones, kept for radios
 * on 2.8.7 and older (one image per language) that still request them. Anything else,
 * including a LAN copy of one of these names, is the user's file and is not rewritten. */
static const char *const s_release_assets[] = {
    "NecRadio-update.bin",
    "NecRadio-update-en.bin",
    "NecRadio-devkit-update.bin",
    "NecRadio-devkit-update-en.bin",
};

static char s_fetch[320];

static int ci_has(const char *s, const char *lit)
{
    size_t n = strlen(lit);
    if (!n) {
        return 0;
    }
    for (; *s; s++) {
        size_t i = 0;
        for (; i < n; i++) {
            unsigned char a = (unsigned char)s[i];
            unsigned char b = (unsigned char)lit[i];
            if (!a) {
                return 0;
            }
            if (a >= 'A' && a <= 'Z') {
                a = (unsigned char)(a - 'A' + 'a');
            }
            if (b >= 'A' && b <= 'Z') {
                b = (unsigned char)(b - 'A' + 'a');
            }
            if (a != b) {
                break;
            }
        }
        if (i == n) {
            return 1;
        }
    }
    return 0;
}

static int is_release_asset(const char *name, size_t n)
{
    for (size_t i = 0; i < sizeof(s_release_assets) / sizeof(s_release_assets[0]); i++) {
        if (strlen(s_release_assets[i]) == n && memcmp(name, s_release_assets[i], n) == 0) {
            return 1;
        }
    }
    return 0;
}

/* s_url stays what the user saved. s_fetch is what open_url requests.
 * false = the notice was asked for, but the address is not a GitHub release. */
static bool prepare_fetch_url(bool notice)
{
    snprintf(s_fetch, sizeof(s_fetch), "%s", s_url);
    if (!s_url[0] || !ci_has(s_url, "github.com") || !ci_has(s_url, "/releases/") ||
        !ci_has(s_url, "/download/")) {
        return !notice;
    }
    const char *slash = strrchr(s_url, '/');
    if (!slash || !slash[1]) {
        return !notice;
    }
    const char *name = slash + 1;
    size_t namelen = strcspn(name, "?#");
    if (!is_release_asset(name, namelen)) {
        return !notice;
    }
    const char *want = notice ? NU_NOTICE_ASSET : NU_ASSET;
    if (strlen(want) == namelen && memcmp(name, want, namelen) == 0) {
        return true;
    }
    size_t prefix = (size_t)(name - s_url);
    const char *suffix = name + namelen;
    if (prefix + strlen(want) + strlen(suffix) + 1 > sizeof(s_fetch)) {
        return !notice;
    }
    memcpy(s_fetch, s_url, prefix);
    memcpy(s_fetch + prefix, want, strlen(want));
    memcpy(s_fetch + prefix + strlen(want), suffix, strlen(suffix) + 1);
    ESP_LOGI(TAG, "GitHub release file for this kit: %s", want);
    return true;
}

static void url_load(void)
{
    nvs_handle_t h;
    bool saved = false;
    s_url[0] = 0;
    if (nvs_open(NU_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof(s_url);
        saved = nvs_get_str(h, NU_NVS_URL, s_url, &n) == ESP_OK;
        if (!saved) {
            s_url[0] = 0;
        }
        nvs_close(h);
    }
    if (!saved) {
        snprintf(s_url, sizeof(s_url), "%s", NU_DEFAULT_URL);
        ESP_LOGI(TAG, "no saved update address, using the built-in one");
    }
}

static esp_http_client_handle_t open_url(int64_t *len, bool notice)
{
    if (!prepare_fetch_url(notice)) {
        return NULL;
    }
    esp_http_client_config_t cfg = {
        .url = s_fetch,
        .timeout_ms = 10000,
        .buffer_size = 4096,     /* GitHub's redirect Location is a ~1 KB signed URL */
        .buffer_size_tx = 3072,  /* ... and it goes into the next request line */
        .user_agent = "NecRadio-updater",
        .crt_bundle_attach = esp_crt_bundle_attach,
        .keep_alive_enable = false,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        snprintf(s_err, sizeof(s_err), TR("нет памяти", "no memory"));
        return NULL;
    }
    int64_t l = 0;
    int st = 0;
    int bad_redirect = 0;
    for (int hop = 0;; hop++) {
        esp_err_t e = esp_http_client_open(c, 0);
        if (e != ESP_OK) {
            snprintf(s_err, sizeof(s_err), TR("сервер недоступен (%s)", "server not reachable (%s)"), esp_err_to_name(e));
            esp_http_client_cleanup(c);
            return NULL;
        }
        l = esp_http_client_fetch_headers(c);
        st = esp_http_client_get_status_code(c);
        if ((st == 301 || st == 302 || st == 303 || st == 307 || st == 308) && hop < NU_MAX_REDIRECTS) {
            /* streaming open() does not follow redirects by itself */
            esp_http_client_flush_response(c, NULL);
            if (esp_http_client_set_redirection(c) != ESP_OK) {
                bad_redirect = 1;
                break;
            }
            esp_http_client_close(c);
            continue;
        }
        break;
    }
    if (st != 200) {
        if (st == 404) {
            snprintf(s_err, sizeof(s_err), TR("файл не найден (404)", "file not found (404)"));
        } else if (bad_redirect) {
            snprintf(s_err, sizeof(s_err), TR("неверное перенаправление (HTTP %d)", "bad redirect (HTTP %d)"), st);
        } else {
            snprintf(s_err, sizeof(s_err), "HTTP %d", st);
        }
        esp_http_client_close(c);
        esp_http_client_cleanup(c);
        return NULL;
    }
    if (len) {
        *len = l;
    }
    return c;
}

static int read_full(esp_http_client_handle_t c, uint8_t *buf, int want)
{
    int got = 0;
    while (got < want) {
        int r = esp_http_client_read(c, (char *)buf + got, want - got);
        if (r <= 0) {
            break;
        }
        got += r;
    }
    return got;
}

/* image header (0xE9) + first segment header + app description with its magic word;
 * the full-flash .bin starts with the bootloader and fails here, which is wanted */
static const esp_app_desc_t *image_desc(const uint8_t *head, int n)
{
    if (n < (int)NU_HEAD_LEN || head[0] != ESP_IMAGE_HEADER_MAGIC) {
        return NULL;
    }
    const esp_app_desc_t *d =
        (const esp_app_desc_t *)(head + sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t));
    return d->magic_word == ESP_APP_DESC_MAGIC_WORD ? d : NULL;
}

/* Compare "2.8.2" style versions (an optional leading 'v', missing parts = 0).
 * Returns -1 / 0 / 1, or 2 when either string does not start with a number. */
static int ver_cmp(const char *a, const char *b)
{
    if (*a == 'v' || *a == 'V') {
        a++;
    }
    if (*b == 'v' || *b == 'V') {
        b++;
    }
    if (*a < '0' || *a > '9' || *b < '0' || *b > '9') {
        return 2;
    }
    for (int i = 0; i < 4; i++) {
        char *ea;
        char *eb;
        long x = strtol(a, &ea, 10);
        long y = strtol(b, &eb, 10);
        if (x != y) {
            return x < y ? -1 : 1;
        }
        a = (*ea == '.') ? ea + 1 : ea;
        b = (*eb == '.') ? eb + 1 : eb;
        if (*a < '0' || *a > '9') {
            a = "0";
        }
        if (*b < '0' || *b > '9') {
            b = "0";
        }
    }
    return 0;
}

/* The notice of the offered release. No file (older release, LAN folder) = no notice. */
static bool fetch_notice(nu_notice_t *out)
{
    esp_http_client_handle_t c = open_url(NULL, true);
    bool ok = false;
    if (c) {
        char *b = heap_caps_malloc(NU_NOTICE_MAX + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (b) {
            int n = read_full(c, (uint8_t *)b, NU_NOTICE_MAX);
            b[n] = 0;
            ok = notice_parse(b, out);
            free(b);
        }
        esp_http_client_close(c);
        esp_http_client_cleanup(c);
    }
    s_err[0] = 0;
    return ok;
}

static void do_check(void)
{
    s_last_check_us = esp_timer_get_time();
    if (!s_url[0]) {
        s_avail = 0;
        s_usb_need = 0;
        s_reach = 0;
        snprintf(s_err, sizeof(s_err), TR("не задан адрес обновления", "no update address set"));
        return;
    }
    if (!wifi_sta_ready()) {
        snprintf(s_err, sizeof(s_err), TR("WiFi не подключён", "WiFi not connected"));
        return;
    }
    s_state = NU_CHECKING;
    s_err[0] = 0;
    int64_t total = 0;
    esp_http_client_handle_t c = open_url(&total, false);
    if (!c) {
        s_usb_need = 0;
        s_reach = 0;
        s_avail = 0;
        s_state = NU_IDLE;
        return;
    }
    uint8_t head[NU_HEAD_LEN];
    int n = read_full(c, head, (int)sizeof(head));
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    const esp_app_desc_t *d = image_desc(head, n);
    if (!d) {
        s_usb_need = 0;
        s_reach = 0;
        s_avail = 0;
        snprintf(s_err, sizeof(s_err), TR("это не файл обновления NecRadio (нужен NecRadio-update.bin)", "not a NecRadio update file (use NecRadio-update.bin)"));
        s_state = NU_IDLE;
        return;
    }
    const esp_app_desc_t *run = esp_app_get_description();
    snprintf(s_ver, sizeof(s_ver), "%.31s", d->version);
    snprintf(s_date, sizeof(s_date), "%.15s", d->date);
    snprintf(s_time, sizeof(s_time), "%.15s", d->time);
    s_reach = 1;
    s_err[0] = 0;
    int was = s_avail;
    int avail = memcmp(d->app_elf_sha256, run->app_elf_sha256, sizeof(run->app_elf_sha256)) != 0;
    /* a different build is offered only if its version is newer: a radio flashed by hand
     * with v2.8 must not keep offering the v2.7 release. Unparsable versions: SHA only. */
    if (avail) {
        char rv[33];
        snprintf(rv, sizeof(rv), "%.32s", d->version);
        int vc = ver_cmp(rv, run->version);
        if (vc != 2 && vc <= 0) {
            avail = 0;
        }
    }
    /* s_avail is what netupd_install() and the page trust: set it after the notice is known */
    int usb = avail && s_usb_new && fetch_notice(s_usb_new) && s_usb_new->level > s_usb_have;
    if (usb && !s_usb_need) {
        ESP_LOGW(TAG, "v%s needs a USB flash (level %d, this radio has %d)", s_ver, s_usb_new->level, s_usb_have);
    }
    s_usb_need = usb;
    s_big = avail && !usb && image_too_big(total);
    s_avail = avail && !usb && !s_big;
    if (s_big) {
        snprintf(s_err, sizeof(s_err), "%s", NU_ERR_TOO_BIG);
        ESP_LOGW(TAG, "v%s is %lld bytes, larger than the OTA slot", s_ver, (long long)total);
    }
    if (s_avail && !was) {
        ESP_LOGI(TAG, "update available: v%s %s %s", s_ver, s_date, s_time);
    }
    s_state = NU_IDLE;
}

/* esp_ota_begin/write/end erase and program flash with the cache off: a task whose stack
 * is in PSRAM must not do that (spi_flash asserts it). The download and TLS stay in the
 * worker (PSRAM stack); only the flash calls go to this small internal-RAM task, so an
 * install needs a 3.5 KB internal block, not 6 KB for the whole HTTPS download. */
#define NU_WR_STACK 3584

typedef enum {
    NW_BEGIN = 0,
    NW_WRITE,
    NW_END,
    NW_SETBOOT,
    NW_ABORT,
    NW_RESTART,
    NW_QUIT,
} nu_wr_op_t;

static SemaphoreHandle_t s_wr_go;
static SemaphoreHandle_t s_wr_done;
static volatile nu_wr_op_t s_wr_op;
static const esp_partition_t *s_wr_dst;
static esp_ota_handle_t s_wr_ota;
static const void *s_wr_buf;
static size_t s_wr_len;
static volatile esp_err_t s_wr_res;

static void writer_task(void *arg)
{
    (void)arg;
    for (;;) {
        xSemaphoreTake(s_wr_go, portMAX_DELAY);
        nu_wr_op_t op = s_wr_op;
        esp_err_t r = ESP_OK;
        switch (op) {
        case NW_BEGIN:
            r = esp_ota_begin(s_wr_dst, OTA_WITH_SEQUENTIAL_WRITES, &s_wr_ota);
            break;
        case NW_WRITE:
            r = esp_ota_write(s_wr_ota, s_wr_buf, s_wr_len);
            break;
        case NW_END:
            r = esp_ota_end(s_wr_ota);
            break;
        case NW_SETBOOT:
            r = esp_ota_set_boot_partition(s_wr_dst);
            break;
        case NW_ABORT:
            r = esp_ota_abort(s_wr_ota);
            break;
        case NW_RESTART:
            esp_restart();
            break;
        case NW_QUIT:
            break;
        }
        s_wr_res = r;
        xSemaphoreGive(s_wr_done);
        if (op == NW_QUIT) {
            vTaskDelete(NULL);
        }
    }
}

static esp_err_t wr_call(nu_wr_op_t op)
{
    s_wr_op = op;
    xSemaphoreGive(s_wr_go);
    xSemaphoreTake(s_wr_done, portMAX_DELAY);
    return s_wr_res;
}

static void do_install(void)
{
    const esp_partition_t *dst = esp_ota_get_next_update_partition(NULL);
    if (!dst) {
        snprintf(s_err, sizeof(s_err), TR("нужны два OTA-раздела", "dual OTA partition required"));
        s_state = NU_IDLE;  /* netupd_install() already showed "downloading" */
        return;
    }
    s_state = NU_DOWNLOADING;
    s_pct = 0;
    s_err[0] = 0;
    player_stop();
    int64_t total = 0;
    esp_http_client_handle_t c = open_url(&total, false);
    if (!c) {
        s_state = NU_IDLE;
        return;
    }
    if (image_too_big(total)) {
        snprintf(s_err, sizeof(s_err), "%s", NU_ERR_TOO_BIG);
        esp_http_client_close(c);
        esp_http_client_cleanup(c);
        s_state = NU_IDLE;
        return;
    }
    const int bufsz = 4096;
    uint8_t *buf = malloc(bufsz);
    int ota_open = 0;
    int64_t done = 0;
    int ok = 0;
    int n = 0;
    esp_err_t e;
    if (!buf) {
        snprintf(s_err, sizeof(s_err), TR("нет памяти (буфер)", "no memory (buffer)"));
        goto out;
    }
    n = read_full(c, buf, bufsz);
    if (!image_desc(buf, n)) {
        snprintf(s_err, sizeof(s_err), TR("это не файл обновления NecRadio", "not a NecRadio update file"));
        goto out;
    }
    s_wr_dst = dst;
    e = wr_call(NW_BEGIN);
    if (e != ESP_OK) {
        snprintf(s_err, sizeof(s_err), TR("начало OTA: %s", "OTA begin: %s"), esp_err_to_name(e));
        goto out;
    }
    ota_open = 1;
    while (n > 0) {
        s_wr_buf = buf;
        s_wr_len = (size_t)n;
        if (wr_call(NW_WRITE) != ESP_OK) {
            snprintf(s_err, sizeof(s_err), TR("ошибка записи OTA", "OTA write failed"));
            goto out;
        }
        done += n;
        if (total > 0) {
            s_pct = (int)(done * 100 / total);
        }
        n = esp_http_client_read(c, (char *)buf, bufsz);
        if (n < 0) {
            snprintf(s_err, sizeof(s_err), TR("загрузка прервана", "download interrupted"));
            goto out;
        }
    }
    if (total > 0 && done != total) {
        snprintf(s_err, sizeof(s_err), TR("загрузка неполная (%lld из %lld)", "download incomplete (%lld of %lld)"), (long long)done,
                 (long long)total);
        goto out;
    }
    ota_open = 0;
    e = wr_call(NW_END);
    if (e != ESP_OK) {
        snprintf(s_err, sizeof(s_err), TR("проверка образа не прошла: %s", "image check failed: %s"), esp_err_to_name(e));
        goto out;
    }
    e = wr_call(NW_SETBOOT);
    if (e != ESP_OK) {
        snprintf(s_err, sizeof(s_err), TR("выбор загрузки: %s", "set boot: %s"), esp_err_to_name(e));
        goto out;
    }
    ok = 1;
out:
    if (ota_open) {
        wr_call(NW_ABORT);
    }
    free(buf);
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    if (!ok) {
        ESP_LOGW(TAG, "install failed: %s", s_err);
        s_state = NU_IDLE;
        return;
    }
    ESP_LOGI(TAG, "installed %lld bytes, rebooting", (long long)done);
    s_pct = 100;
    s_state = NU_DONE;
    vTaskDelay(pdMS_TO_TICKS(2500));  /* the page polls once more and shows "rebooting" */
    wr_call(NW_RESTART);              /* from the internal-stack task; does not return */
}

/* The worker (PSRAM stack) runs the download itself; a small internal-RAM task does
 * the flash writes for it. A check never runs in the middle of an install because the
 * same worker does both. */
static void run_install(void)
{
    if (!s_wr_go) {
        s_wr_go = xSemaphoreCreateBinary();
        s_wr_done = xSemaphoreCreateBinary();
    }
    /* the stream (TLS, HTTP and decoder buffers) holds internal RAM in pieces: stop it
     * first, then give the heap a moment to merge before asking for the stack */
    player_stop();
    BaseType_t ok = pdFAIL;
    if (s_wr_go && s_wr_done) {
        for (int i = 0; i < 15 && ok != pdPASS; i++) {
            vTaskDelay(pdMS_TO_TICKS(200));
            ok = xTaskCreatePinnedToCore(writer_task, "netinst", NU_WR_STACK, NULL, NR_PRIO_UI, NULL, NR_CORE_NET);
        }
    }
    if (ok != pdPASS) {
        unsigned fr = (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
        unsigned lg = (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
        ESP_LOGW(TAG, "install task: no internal RAM (free %u, largest %u)", fr, lg);
        snprintf(s_err, sizeof(s_err), TR("нет памяти (RAM %u, блок %u)", "no memory (RAM %u, block %u)"), fr, lg);
        s_state = NU_IDLE;
        return;
    }
    do_install();  /* reboots on success */
    wr_call(NW_QUIT);
}

static void netupd_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(20000));  /* let WiFi and the stream settle after boot */
    uint32_t bits = NU_BIT_CHECK;
    for (;;) {
        if (bits & NU_BIT_INSTALL) {
            run_install();
        } else if (bits & NU_BIT_CHECK) {
            do_check();
        }
        bits = 0;
        int period = url_is_https() ? NU_PERIOD_NET_MS : NU_PERIOD_LAN_MS;
        xTaskNotifyWait(0, UINT32_MAX, &bits, pdMS_TO_TICKS(period));
        if (bits == 0) {
            bits = NU_BIT_CHECK;  /* timeout: periodic check */
        }
    }
}

void netupd_start(void)
{
    if (s_task) {
        return;
    }
    url_load();
    usb_level_init();
    /* HTTP(S) checks only (TLS buffers are in PSRAM too): 6 KB of internal RAM back */
    if (xTaskCreatePinnedToCoreWithCaps(netupd_task, "netupd", 6144, NULL, NR_PRIO_UI, &s_task, NR_CORE_NET,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        xTaskCreatePinnedToCore(netupd_task, "netupd", 6144, NULL, NR_PRIO_UI, &s_task, NR_CORE_NET);
    }
}

void netupd_check_now(void)
{
    if (s_task) {
        xTaskNotify(s_task, NU_BIT_CHECK, eSetBits);
    }
}

void netupd_set_url(const char *url)
{
    nvs_handle_t h;
    snprintf(s_url, sizeof(s_url), "%s", url ? url : "");
    if (nvs_open(NU_NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, NU_NVS_URL, s_url);
        nvs_commit(h);
        nvs_close(h);
    }
    s_avail = 0;
    s_usb_need = 0;
    s_reach = 0;
    netupd_check_now();
}

bool netupd_install(void)
{
    if (!s_task || !s_avail || s_state == NU_DOWNLOADING || s_state == NU_DONE) {
        return false;
    }
    s_state = NU_DOWNLOADING;  /* visible at once to the next poll */
    s_pct = 0;
    xTaskNotify(s_task, NU_BIT_INSTALL, eSetBits);
    return true;
}

static void json_str(char *out, size_t n, const char *s)
{
    size_t o = 0;
    for (; s && *s && o + 3 < n; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch == '"' || ch == '\\') {
            out[o++] = '\\';
            out[o++] = (char)ch;
        } else if (ch >= 0x20) {
            out[o++] = (char)ch;
        }
    }
    out[o] = 0;
}

void netupd_json(char *out, size_t n)
{
    int64_t now = esp_timer_get_time();
    int stale = url_is_https() ? NU_STALE_NET_MS : NU_STALE_LAN_MS;
    if (s_state == NU_IDLE && s_url[0] && now - s_last_check_us > (int64_t)stale * 1000) {
        s_last_check_us = now;  /* one kick per stale period, however many tabs poll */
        netupd_check_now();
    }
    static const char *const k_state[] = {"idle", "checking", "downloading", "done"};
    const esp_app_desc_t *run = esp_app_get_description();
    char url[320], err[180];
    /* the waiting release first, then "installed over the web, bootloader is still old" */
    const nu_notice_t *u = s_usb_need ? s_usb_new : s_usb_own;
    char msg[720];
    json_str(msg, sizeof(msg), u ? (g_kit.lang_en ? u->en : u->ru) : "");
    json_str(url, sizeof(url), s_url);
    json_str(err, sizeof(err), s_err);
    snprintf(out, n,
             "{\"url\":\"%s\",\"state\":\"%s\",\"pct\":%d,\"avail\":%s,\"reach\":%s,"
             "\"ver\":\"%s\",\"date\":\"%s\",\"time\":\"%s\","
             "\"cur_ver\":\"%.31s\",\"cur_date\":\"%.15s\",\"cur_time\":\"%.15s\",\"err\":\"%s\","
             "\"big\":%s,\"relayout\":%s,\"flasher\":\"" NETUPD_FLASHER_URL "\","
             "\"usb\":\"%s\",\"usb_level\":%d,\"usb_msg\":\"%s\"}",
             url, k_state[s_state], s_pct, s_avail ? "true" : "false", s_reach ? "true" : "false",
             s_ver, s_date, s_time, run->version, run->date, run->time, err, s_big ? "true" : "false",
             netupd_layout_old() ? "true" : "false",
             s_usb_need ? "new" : (u ? "own" : ""), u ? u->level : 0, msg);
}
