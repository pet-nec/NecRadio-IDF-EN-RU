#include "esp_attr.h"
#include "radiobrowser.h"

#include "app_cores.h"
#include "app_features.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include <time.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "player.h"
#include "stations.h"
#include "nr_lang.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "rb";

#define RB_MAX      20
#define RB_PAGE     20
#define RB_PICK_MAX 40
#define RB_BODY_CAP 220000

typedef struct {
    char name[96];
    char url[384];
    char logo[256];
} rb_st_t;

/* big lists live in PSRAM: internal RAM is needed by WiFi, lwIP and DMA */
EXT_RAM_BSS_ATTR static rb_st_t s_res[RB_MAX];
static bool s_mark[RB_MAX];
static int s_count;
static int s_cat;
static int s_offset;
static bool s_has_more;
static bool s_busy;
static volatile bool s_need;
static char s_status[80];
static char s_query[96];
static char s_country[48];
static char s_tag[48];

EXT_RAM_BSS_ATTR static rb_st_t s_pick[RB_PICK_MAX];
static int s_pk;

static SemaphoreHandle_t s_mu;

typedef struct {
    const char *name;
    const char *code;
} rb_cc_t;

static const rb_cc_t k_cc[] = {
    {"russia", "RU"},      {"россия", "RU"},
    {"romania", "RO"},     {"румыния", "RO"},
    {"moldova", "MD"},     {"молдова", "MD"},
    {"italy", "IT"},       {"italia", "IT"}, {"италия", "IT"},
    {"germany", "DE"},     {"deutschland", "DE"}, {"германия", "DE"},
    {"france", "FR"},      {"франция", "FR"},
    {"ukraine", "UA"},     {"украина", "UA"},
    {"portugal", "PT"},    {"португалия", "PT"},
    {"spain", "ES"},       {"испания", "ES"},
    {"uk", "GB"},          {"england", "GB"}, {"britain", "GB"}, {"united kingdom", "GB"},
    {"usa", "US"},         {"us", "US"}, {"america", "US"}, {"united states", "US"},
    {"poland", "PL"},      {"польша", "PL"},
    {"netherlands", "NL"}, {"holland", "NL"},
    {"belgium", "BE"},
    {"austria", "AT"},
    {"switzerland", "CH"},
    {"greece", "GR"},
    {"turkey", "TR"},
    {"brazil", "BR"},
    {"canada", "CA"},
    {"australia", "AU"},
    {"japan", "JP"},
    {"china", "CN"},
    {"india", "IN"},
    {"israel", "IL"},
    {"bulgaria", "BG"},
    {"hungary", "HU"},
    {"czech", "CZ"},       {"czechia", "CZ"},
    {"slovakia", "SK"},
    {"sweden", "SE"},
    {"norway", "NO"},
    {"finland", "FI"},
    {"denmark", "DK"},
    {"ireland", "IE"},
};

typedef struct {
    const char *key;
    const char *val;
} rb_cat_t;

static const rb_cat_t k_cats[] = {
    {"", ""},
    {"countrycode", "RU"},
    {"countrycode", "RO"},
    {"countrycode", "MD"},
    {"countrycode", "IT"},
    {"countrycode", "DE"},
    {"countrycode", "FR"},
    {"countrycode", "UA"},
    {"tag", "jazz"},
    {"tag", "rock"},
    {"tag", "pop"},
    {"tag", "news"},
    {"tag", "classical"},
};

/* both languages: TR() is a run-time choice, not usable in a static table */
static const char *k_cat_names_ru[] = {
    "Топ", "Россия", "Румыния", "Молдова", "Италия", "Германия", "Франция",
    "Украина", "Джаз", "Рок", "Поп", "Новости", "Классика",
};
static const char *k_cat_names_en[] = {
    "Top", "Russia", "Romania", "Moldova", "Italy", "Germany", "France",
    "Ukraine", "Jazz", "Rock", "Pop", "News", "Classic",
};
#define k_cat_names (g_kit.lang_en ? k_cat_names_en : k_cat_names_ru)
#define K_CAT_N ((int)(sizeof(k_cat_names_ru) / sizeof(k_cat_names_ru[0])))

static void lock(void)
{
    // rb_start() is skipped in setup (AP) mode, but the web handlers still call in:
    // taking a NULL mutex asserted and rebooted the device
    if (!s_mu) {
        s_mu = xSemaphoreCreateRecursiveMutex();
    }
    xSemaphoreTakeRecursive(s_mu, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGiveRecursive(s_mu);
}

static void ascii_lower(char *s)
{
    for (; *s; s++) {
        if (*s >= 'A' && *s <= 'Z') {
            *s = (char)(*s - 'A' + 'a');
        }
    }
}

static void trim(char *s)
{
    char *a = s;
    while (*a == ' ' || *a == '\t') {
        a++;
    }
    if (a != s) {
        memmove(s, a, strlen(a) + 1);
    }
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) {
        s[--n] = 0;
    }
}

static void norm_country(char *s, size_t n)
{
    trim(s);
    if (strlen(s) == 2) {
        s[0] = (char)toupper((unsigned char)s[0]);
        s[1] = (char)toupper((unsigned char)s[1]);
        return;
    }
    char low[48];
    strlcpy(low, s, sizeof(low));
    ascii_lower(low);
    for (size_t i = 0; i < sizeof(k_cc) / sizeof(k_cc[0]); i++) {
        if (strcmp(low, k_cc[i].name) == 0 || strcmp(s, k_cc[i].name) == 0) {
            strlcpy(s, k_cc[i].code, n);
            return;
        }
    }
}

static void url_enc(const char *in, char *out, size_t n)
{
    size_t w = 0;
    for (; *in && w + 4 < n; in++) {
        unsigned char c = (unsigned char)*in;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out[w++] = (char)c;
        } else if (c == ' ') {
            out[w++] = '%';
            out[w++] = '2';
            out[w++] = '0';
        } else {
            static const char *hex = "0123456789ABCDEF";
            out[w++] = '%';
            out[w++] = hex[c >> 4];
            out[w++] = hex[c & 15];
        }
    }
    out[w] = 0;
}

static void json_esc(const char *in, char *out, size_t n)
{
    size_t w = 0;
    if (!in) {
        out[0] = 0;
        return;
    }
    for (; *in && w + 2 < n; in++) {
        char c = *in;
        if (c == '"' || c == '\\') {
            if (w + 3 >= n) {
                break;
            }
            out[w++] = '\\';
            out[w++] = c;
        } else if ((unsigned char)c >= 0x20) {
            out[w++] = c;
        }
    }
    out[w] = 0;
}

static bool parse_json_str(const char *p, const char *end, char *out, size_t n, const char **next)
{
    while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) {
        p++;
    }
    if (p >= end || *p != '"') {
        return false;
    }
    p++;
    size_t w = 0;
    while (p < end && *p != '"') {
        char c = *p++;
        if (c == '\\' && p < end) {
            char e = *p++;
            if (e == 'u' && p + 4 <= end) {
                p += 4;
                continue;
            }
            c = e;
        }
        if (w + 1 < n) {
            out[w++] = c;
        }
    }
    out[w] = 0;
    if (p < end && *p == '"') {
        p++;
    }
    if (next) {
        *next = p;
    }
    return true;
}

static bool obj_str(const char *a, const char *b, const char *key, char *out, size_t n)
{
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    size_t plen = strlen(pat);
    const char *p = a;
    while (p + plen < b) {
        if (memcmp(p, pat, plen) == 0) {
            p += plen;
            while (p < b && (*p == ' ' || *p == '\t')) {
                p++;
            }
            if (p < b && *p == ':') {
                p++;
                return parse_json_str(p, b, out, n, NULL);
            }
        }
        p++;
    }
    out[0] = 0;
    return false;
}

static const char *obj_end(const char *p, const char *end)
{
    int depth = 0;
    bool in_str = false;
    bool esc = false;
    for (; p < end; p++) {
        char c = *p;
        if (in_str) {
            if (esc) {
                esc = false;
            } else if (c == '\\') {
                esc = true;
            } else if (c == '"') {
                in_str = false;
            }
            continue;
        }
        if (c == '"') {
            in_str = true;
        } else if (c == '{') {
            depth++;
        } else if (c == '}') {
            depth--;
            if (depth == 0) {
                return p + 1;
            }
        }
    }
    return end;
}

static bool parse_body(const uint8_t *buf, int n)
{
    if (n < 8 || buf[0] != '[') {
        ESP_LOGW(TAG, "body not array n=%d mag=0x%02X", n, n > 0 ? buf[0] : 0);
        return false;
    }
    const char *p = (const char *)buf;
    const char *end = p + n;
    s_count = 0;
    memset(s_mark, 0, sizeof(s_mark));
    while (p < end && s_count < RB_MAX) {
        while (p < end && *p != '{') {
            p++;
        }
        if (p >= end) {
            break;
        }
        const char *oe = obj_end(p, end);
        char name[96] = {0}, url[384] = {0}, logo[256] = {0}, ur[384] = {0};
        obj_str(p, oe, "name", name, sizeof(name));
        obj_str(p, oe, "url_resolved", ur, sizeof(ur));
        obj_str(p, oe, "url", url, sizeof(url));
        obj_str(p, oe, "favicon", logo, sizeof(logo));
        trim(name);
        trim(ur);
        trim(url);
        if (strlen(ur) >= 8) {
            strlcpy(url, ur, sizeof(url));
        }
        p = oe;
        if (!name[0] || strlen(url) < 8) {
            continue;
        }
        if (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0) {
            continue;
        }
        strlcpy(s_res[s_count].name, name, sizeof(s_res[s_count].name));
        strlcpy(s_res[s_count].url, url, sizeof(s_res[s_count].url));
        strlcpy(s_res[s_count].logo, logo, sizeof(s_res[s_count].logo));
        s_mark[s_count] = false;
        for (int i = 0; i < s_pk; i++) {
            if (strcmp(s_pick[i].url, url) == 0) {
                s_mark[s_count] = true;
                break;
            }
        }
        s_count++;
    }
    return s_count > 0;
}

typedef struct {
    uint8_t *buf;
    int cap;
    int n;
} rb_acc_t;

static esp_err_t rb_http_event(esp_http_client_event_t *evt)
{
    rb_acc_t *a = evt->user_data;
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

static bool fetch_url(const char *url, const char *host_hdr)
{
    uint8_t *buf = heap_caps_malloc(RB_BODY_CAP + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        strlcpy(s_status, TR("Нет памяти", "Out of memory"), sizeof(s_status));
        return false;
    }
    rb_acc_t acc = {.buf = buf, .cap = RB_BODY_CAP, .n = 0};
    bool tls = strncmp(url, "https://", 8) == 0;
    /* skip_cert_common_name_check also disables SNI; Cloudflare then answers HTTP 421. */
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 6000,  /* a dead mirror must not hang the search: next host instead */
        .buffer_size = 4096,
        .user_agent = "NecRadio/" FW_VERSION,
        .event_handler = rb_http_event,
        .user_data = &acc,
        .method = HTTP_METHOD_GET,
        .disable_auto_redirect = true,
        .keep_alive_enable = false,
        .skip_cert_common_name_check = false,
        .crt_bundle_attach = tls ? esp_crt_bundle_attach : NULL,
        .addr_type = HTTP_ADDR_TYPE_INET,
        .transport_type = tls ? HTTP_TRANSPORT_OVER_SSL : HTTP_TRANSPORT_OVER_TCP,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        free(buf);
        strlcpy(s_status, TR("Ошибка HTTP", "HTTP begin fail"), sizeof(s_status));
        return false;
    }
    esp_http_client_set_header(c, "Accept", "application/json");
    esp_http_client_set_header(c, "Accept-Encoding", "identity");
    esp_http_client_set_header(c, "Connection", "close");
    if (host_hdr) {
        esp_http_client_set_header(c, "Host", host_hdr);
    }
    esp_err_t err = esp_http_client_perform(c);
    int code = esp_http_client_get_status_code(c);
    int n = acc.n;
    buf[n] = 0;
    esp_http_client_cleanup(c);

    ESP_LOGI(TAG, "GET %s -> err=%s code=%d bytes=%d mag=0x%02X", url, esp_err_to_name(err), code, n,
             n > 0 ? buf[0] : 0);
    bool ok = false;
    if (err == ESP_OK && code == 200) {
        lock();
        ok = parse_body(buf, n);
        unlock();
        if (!ok) {
            strlcpy(s_status, TR("Ошибка JSON", "Bad JSON"), sizeof(s_status));
        }
    } else if (err != ESP_OK) {
        snprintf(s_status, sizeof(s_status), "%s", esp_err_to_name(err));
    } else {
        snprintf(s_status, sizeof(s_status), "HTTP %d", code);
    }
    free(buf);
    return ok;
}

static void build_path(char *q, size_t n)
{
    snprintf(q, n,
             "/json/stations/search?limit=%d&offset=%d&hidebroken=true&order=clickcount&reverse=true",
             RB_PAGE, s_offset);
    char enc[160];
    if (s_country[0] || s_tag[0]) {
        if (strlen(s_country) == 2) {
            url_enc(s_country, enc, sizeof(enc));
            strlcat(q, "&countrycode=", n);
            strlcat(q, enc, n);
        } else if (s_country[0]) {
            url_enc(s_country, enc, sizeof(enc));
            strlcat(q, "&country=", n);
            strlcat(q, enc, n);
        }
        if (s_tag[0]) {
            url_enc(s_tag, enc, sizeof(enc));
            strlcat(q, "&tag=", n);
            strlcat(q, enc, n);
        }
    } else if (s_query[0]) {
        url_enc(s_query, enc, sizeof(enc));
        strlcat(q, "&name=", n);
        strlcat(q, enc, n);
    } else {
        int cat = s_cat;
        int ncat = (int)(sizeof(k_cats) / sizeof(k_cats[0]));
        if (cat < 0) {
            cat = 0;
        }
        if (cat >= ncat) {
            cat = ncat - 1;
        }
        if (k_cats[cat].key[0]) {
            url_enc(k_cats[cat].val, enc, sizeof(enc));
            strlcat(q, "&", n);
            strlcat(q, k_cats[cat].key, n);
            strlcat(q, "=", n);
            strlcat(q, enc, n);
        }
    }
}

static void do_fetch(void)
{
    lock();
    s_busy = true;
    strlcpy(s_status, TR("Поиск...", "Searching..."), sizeof(s_status));
    char path[384];
    build_path(path, sizeof(path));
    int offset = s_offset;
    unlock();

    lock();
    s_need = false;
    s_count = 0;
    memset(s_mark, 0, sizeof(s_mark));
    unlock();

    /* Several mirrors: one slow or down host made every search wait 12 s and then say
     * "No results". Start with the host that answered last time. */
    static const char *const k_hosts[] = {
        "de2.api.radio-browser.info", "de1.api.radio-browser.info", "api.radiodb.fr",
        "all.api.radio-browser.info",
    };
    /* Plain-HTTP fallback (radio-browser.info serves the API on port 80 too). HTTPS fails
     * where TLS to these hosts is filtered (seen from Russia: de1/de2/all are one Hetzner
     * server, radiodb.fr is OVH) and on a radio whose clock is not set (certificate dates
     * cannot be checked) - the search then just said "No results". */
    static const char *const k_http_hosts[] = {
        "all.api.radio-browser.info", "de1.api.radio-browser.info", "de2.api.radio-browser.info",
    };
    static int s_host_ok;
    static int s_http_ok;
    const int nh = (int)(sizeof(k_hosts) / sizeof(k_hosts[0]));
    const int nhh = (int)(sizeof(k_http_hosts) / sizeof(k_http_hosts[0]));
    char url[480];
    bool ok = false;
    bool locked = player_http_lock_timeout(80);
    time_t now = time(NULL);
    bool clock_ok = now > (time_t)1700000000;
    /* clock not set, or HTTPS already failed on every host last time: HTTP first */
    bool http_first = !clock_ok || s_http_ok;
    for (int pass = 0; pass < 2 && !ok && !s_need; pass++) {
        bool use_http = (pass == 0) ? http_first : !http_first;
        int n = use_http ? nhh : nh;
        for (int k = 0; k < n && !ok; k++) {
            if (use_http) {
                snprintf(url, sizeof(url), "http://%s%s", k_http_hosts[k], path);
            } else {
                int h = (s_host_ok + k) % nh;
                snprintf(url, sizeof(url), "https://%s%s", k_hosts[h], path);
            }
            ok = fetch_url(url, NULL);
            if (ok) {
                if (use_http) {
                    s_http_ok = 1;
                } else {
                    s_host_ok = (s_host_ok + k) % nh;
                    s_http_ok = 0;
                }
            } else if (s_need) {
                break;  /* a newer request is waiting: serve that one */
            }
        }
        if (!ok && !use_http) {
            ESP_LOGW(TAG, "all HTTPS mirrors failed (clock %s), trying plain HTTP",
                     clock_ok ? "ok" : "NOT set");
        }
    }
    if (locked) {
        player_http_unlock();
    }

    lock();
    s_has_more = ok && (s_count == RB_PAGE);
    if (ok) {
        snprintf(s_status, sizeof(s_status), "%d-%d%s", offset + 1, offset + s_count,
                 s_has_more ? TR("  ещё", "  more") : TR("  конец", "  end"));
    } else if (strcmp(s_status, TR("Поиск...", "Searching...")) == 0 || strcmp(s_status, TR("Загрузка...", "Loading...")) == 0) {
        strlcpy(s_status, TR("Ничего не найдено", "No results"), sizeof(s_status));
        if (s_offset > 0) {
            s_offset -= RB_PAGE;
            if (s_offset < 0) {
                s_offset = 0;
            }
            s_has_more = false;
        }
    }
    s_busy = false;
    unlock();
}

static void rb_task(void *arg)
{
    (void)arg;
    while (1) {
        if (s_need && !s_busy) {
            do_fetch();
        }
        vTaskDelay(pdMS_TO_TICKS(120));
    }
}

void rb_request(const char *query)
{
    lock();
    strlcpy(s_query, query ? query : "", sizeof(s_query));
    trim(s_query);
    s_country[0] = 0;
    s_tag[0] = 0;
    s_offset = 0;
    s_pk = 0;
    s_need = true;
    strlcpy(s_status, TR("Поиск...", "Searching..."), sizeof(s_status));
    unlock();
}

void rb_request_filter(const char *country, const char *tag)
{
    lock();
    s_query[0] = 0;
    strlcpy(s_country, country ? country : "", sizeof(s_country));
    strlcpy(s_tag, tag ? tag : "", sizeof(s_tag));
    trim(s_tag);
    ascii_lower(s_tag);
    norm_country(s_country, sizeof(s_country));
    s_offset = 0;
    s_pk = 0;
    s_need = true;
    strlcpy(s_status, TR("Поиск...", "Searching..."), sizeof(s_status));
    unlock();
}

void rb_request_cat(int cat)
{
    lock();
    s_query[0] = 0;
    s_country[0] = 0;
    s_tag[0] = 0;
    if (cat < 0) {
        cat = 0;
    }
    if (cat > 12) {
        cat = 12;
    }
    s_cat = cat;
    s_offset = 0;
    s_pk = 0;
    s_need = true;
    strlcpy(s_status, TR("Поиск...", "Searching..."), sizeof(s_status));
    unlock();
}

void rb_page(int dir)
{
    lock();
    if (s_busy || s_need) {
        unlock();
        return;
    }
    if (dir > 0) {
        if (!s_has_more) {
            unlock();
            return;
        }
        s_offset += RB_PAGE;
    } else {
        if (s_offset <= 0) {
            unlock();
            return;
        }
        s_offset -= RB_PAGE;
        if (s_offset < 0) {
            s_offset = 0;
        }
    }
    s_need = true;
    strlcpy(s_status, TR("Загрузка...", "Loading..."), sizeof(s_status));
    unlock();
}

void rb_toggle_mark(int idx)
{
    lock();
    if (idx < 0 || idx >= s_count) {
        unlock();
        return;
    }
    if (s_mark[idx]) {
        s_mark[idx] = false;
        for (int p = 0; p < s_pk; p++) {
            if (strcmp(s_pick[p].url, s_res[idx].url) == 0) {
                for (int j = p; j < s_pk - 1; j++) {
                    s_pick[j] = s_pick[j + 1];
                }
                s_pk--;
                break;
            }
        }
        unlock();
        return;
    }
    if (s_pk >= RB_PICK_MAX) {
        strlcpy(s_status, TR("Не больше 40", "Max 40 selected"), sizeof(s_status));
        unlock();
        return;
    }
    s_mark[idx] = true;
    s_pick[s_pk] = s_res[idx];
    s_pk++;
    unlock();
}

int rb_add_marked(void)
{
    int added = 0, skipped = 0;
    bool full = false;

    for (;;) {
        rb_st_t one;
        lock();
        if (s_pk <= 0) {
            unlock();
            break;
        }
        one = s_pick[0];
        for (int j = 0; j < s_pk - 1; j++) {
            s_pick[j] = s_pick[j + 1];
        }
        s_pk--;
        unlock();

        bool have = false;
        for (int k = 0; k < stations_count(); k++) {
            if (strcmp(stations_url(k), one.url) == 0) {
                have = true;
                break;
            }
        }
        if (have) {
            skipped++;
            continue;
        }
        if (!stations_add_nosave(one.name, one.url, one.logo)) {
            full = true;
            break;
        }
        added++;
    }

    if (added > 0) {
        stations_save();
    }

    lock();
    s_pk = 0;
    memset(s_mark, 0, sizeof(s_mark));
    if (full) {
        snprintf(s_status, sizeof(s_status), TR("Добавлено %d, список полон", "Added %d, list full"), added);
    } else if (skipped) {
        snprintf(s_status, sizeof(s_status), TR("Добавлено %d, уже были %d", "Added %d, had %d"), added, skipped);
    } else {
        snprintf(s_status, sizeof(s_status), TR("Добавлено %d", "Added %d"), added);
    }
    unlock();
    return added;
}

int rb_result_count(void) { lock(); int v = s_count; unlock(); return v; }
const char *rb_result_name(int idx)
{
    static char name[96];
    lock();
    strlcpy(name, (idx >= 0 && idx < s_count) ? s_res[idx].name : "", sizeof(name));
    unlock();
    return name;
}
bool rb_result_marked(int idx) { lock(); bool v = idx >= 0 && idx < s_count && s_mark[idx]; unlock(); return v; }
int rb_category(void) { lock(); int v = s_cat; unlock(); return v; }
const char *rb_category_name(int cat)
{
    int n = K_CAT_N;
    return (cat >= 0 && cat < n) ? k_cat_names[cat] : TR("Топ", "Top");
}
int rb_category_count(void) { return K_CAT_N; }
int rb_offset(void) { lock(); int v = s_offset; unlock(); return v; }
bool rb_has_more(void) { lock(); bool v = s_has_more; unlock(); return v; }
bool rb_busy(void) { lock(); bool v = s_busy || s_need; unlock(); return v; }
const char *rb_status(void)
{
    static char status[80];
    lock(); strlcpy(status, s_status, sizeof(status)); unlock();
    return status;
}
int rb_marked_count(void) { lock(); int v = s_pk; unlock(); return v; }

char *rb_clock_json(const char *alarm_prefix)
{
    lock();
    size_t cap = 1024 + (size_t)s_count * 220;
    char *j = malloc(cap);
    if (!j) {
        unlock();
        return NULL;
    }
    char st_esc[96];
    json_esc(s_status, st_esc, sizeof(st_esc));
    size_t w = 0;
    w += (size_t)snprintf(j + w, cap - w,
                          "%s\"rbStatus\":\"%s\",\"rbBusy\":%s,\"rbCat\":%d,\"rbOffset\":%d,"
                          "\"rbHasMore\":%s,\"rbPick\":%d,\"results\":[",
                          alarm_prefix ? alarm_prefix : "{", st_esc, s_busy ? "true" : "false", s_cat,
                          s_offset, s_has_more ? "true" : "false", s_pk);
    for (int i = 0; i < s_count && w + 200 < cap; i++) {
        char ne[120];
        json_esc(s_res[i].name, ne, sizeof(ne));
        w += (size_t)snprintf(j + w, cap - w, "%s{\"name\":\"%s\",\"url\":\"\",\"picked\":%s}",
                              i ? "," : "", ne, s_mark[i] ? "true" : "false");
    }
    snprintf(j + w, cap - w, "]}");
    unlock();
    return j;
}

esp_err_t rb_start(void)
{
    if (!s_mu) {
        s_mu = xSemaphoreCreateRecursiveMutex();
    }
    strlcpy(s_status, TR("Выберите страну / жанр", "Pick country / tag"), sizeof(s_status));
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(
        rb_task, "rb", 12288, NULL, NR_PRIO_UI, NULL, NR_CORE_NET,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        ESP_LOGW(TAG, "rb task not started");
    }
    return ESP_OK;
}
