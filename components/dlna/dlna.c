#include "esp_attr.h"
#include "dlna.h"

#include "app_cores.h"
#include "nr_flash.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "player.h"
#include "wifi_sta.h"
#include "nr_lang.h"

#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *TAG = "dlna";

enum {
    DQ_SEARCH = 1,
    DQ_ADD,
    DQ_DEL,
    DQ_ENTER,
    DQ_UP,
    DQ_PLAY,
    DQ_PAGE,
    DQ_CURSOR,
    DQ_ADJ,
    DQ_POWER,
    DQ_EOF,
};

typedef struct {
    int cmd;
    int a;
} dq_t;

typedef struct {
    char name[48];
    char location[192];
    char control[192];
} dlna_srv_t;

typedef struct {
    char id[64];
    char title[52];
    char url[384];
    int folder;
} dlna_item_t;

static QueueHandle_t s_q;
static void (*s_redraw)(void);
static char s_status[48];  /* dlna_init() */
static char s_add_host[160];
static char *s_body;
static int s_body_cap = 48 * 1024;

/* big lists live in PSRAM: internal RAM is needed by WiFi, lwIP and DMA */
EXT_RAM_BSS_ATTR static dlna_srv_t s_srv[DLNA_MAX_SERVERS];
static int s_srv_n;
static int s_srv_i = -1;
EXT_RAM_BSS_ATTR static dlna_item_t s_item[DLNA_MAX_ITEMS];
static int s_item_n;
static int s_item_i;
static int s_scroll;
static int s_on_servers = 1;
static int s_searching;
static int s_busy;
static int s_depth;
static char s_stack[DLNA_MAX_DEPTH][64];
static char s_browse_obj[64] = "0";
static int s_browse_start;
static int s_total_matches;
EXT_RAM_BSS_ATTR static char s_pending[DLNA_MAX_SERVERS][192];
static int s_pend_n;
static int s_fetch_i;
EXT_RAM_BSS_ATTR static char s_saved[DLNA_MAX_SERVERS][192];
static int s_saved_n;
static int s_sock = -1;
static int64_t s_search_until;
static int64_t s_track_started;
static int64_t s_last_adv;
static int s_same_retry;
static int s_switching;

static void ask(void)
{
    if (s_redraw) {
        s_redraw();
    }
}

void dlna_set_redraw(void (*fn)(void))
{
    s_redraw = fn;
}

static void post(int cmd, int a)
{
    if (!s_q) {
        return;
    }
    dq_t m = {.cmd = cmd, .a = a};
    xQueueSend(s_q, &m, 0);
}

static void set_status(const char *s)
{
    strlcpy(s_status, s, sizeof(s_status));
}

static void xml_unescape(char *s)
{
    char *w = s;
    for (char *r = s; *r; r++) {
        if (r[0] == '&') {
            if (!strncmp(r, "&lt;", 4)) {
                *w++ = '<';
                r += 3;
            } else if (!strncmp(r, "&gt;", 4)) {
                *w++ = '>';
                r += 3;
            } else if (!strncmp(r, "&quot;", 6)) {
                *w++ = '"';
                r += 5;
            } else if (!strncmp(r, "&apos;", 6)) {
                *w++ = '\'';
                r += 5;
            } else if (!strncmp(r, "&#39;", 5)) {
                *w++ = '\'';
                r += 4;
            } else if (!strncmp(r, "&#34;", 5)) {
                *w++ = '"';
                r += 4;
            } else if (!strncmp(r, "&amp;", 5)) {
                *w++ = '&';
                r += 4;
            } else {
                *w++ = *r;
            }
        } else {
            *w++ = *r;
        }
    }
    *w = 0;
}

static const char *xml_between(const char *xml, const char *tag, char *out, size_t n)
{
    out[0] = 0;
    char open[40];
    snprintf(open, sizeof(open), "<%s", tag);
    const char *a = strstr(xml, open);
    if (!a) {
        return out;
    }
    a = strchr(a, '>');
    if (!a) {
        return out;
    }
    a++;
    char close[44];
    snprintf(close, sizeof(close), "</%s>", tag);
    const char *b = strstr(a, close);
    if (!b) {
        return out;
    }
    size_t L = (size_t)(b - a);
    if (L >= n) {
        L = n - 1;
    }
    memcpy(out, a, L);
    out[L] = 0;
    xml_unescape(out);
    return out;
}

static void xml_attr(const char *tag, const char *name, char *out, size_t n)
{
    out[0] = 0;
    char k[40];
    snprintf(k, sizeof(k), "%s=\"", name);
    const char *i = strstr(tag, k);
    char q = '"';
    if (!i) {
        snprintf(k, sizeof(k), "%s='", name);
        i = strstr(tag, k);
        q = '\'';
    }
    if (!i) {
        return;
    }
    i += strlen(k);
    const char *j = strchr(i, q);
    if (!j) {
        return;
    }
    size_t L = (size_t)(j - i);
    if (L >= n) {
        L = n - 1;
    }
    memcpy(out, i, L);
    out[L] = 0;
    xml_unescape(out);
}

static void xml_escape(const char *in, char *out, size_t n)
{
    size_t w = 0;
    for (; *in && w + 6 < n; in++) {
        if (*in == '&') {
            memcpy(out + w, "&amp;", 5);
            w += 5;
        } else if (*in == '<') {
            memcpy(out + w, "&lt;", 4);
            w += 4;
        } else if (*in == '>') {
            memcpy(out + w, "&gt;", 4);
            w += 4;
        } else if (*in == '"') {
            memcpy(out + w, "&quot;", 6);
            w += 6;
        } else {
            out[w++] = *in;
        }
    }
    out[w] = 0;
}

static void url_origin(const char *loc, char *out, size_t n)
{
    const char *scheme = strstr(loc, "://");
    if (!scheme) {
        strlcpy(out, loc, n);
        return;
    }
    const char *path = strchr(scheme + 3, '/');
    if (!path) {
        strlcpy(out, loc, n);
        return;
    }
    size_t L = (size_t)(path - loc);
    if (L >= n) {
        L = n - 1;
    }
    memcpy(out, loc, L);
    out[L] = 0;
}

static void url_join(const char *loc, const char *path, char *out, size_t n)
{
    while (*path == ' ') {
        path++;
    }
    if (!strncmp(path, "http://", 7) || !strncmp(path, "https://", 8)) {
        strlcpy(out, path, n);
        return;
    }
    char origin[192];
    url_origin(loc, origin, sizeof(origin));
    if (path[0] == '/') {
        snprintf(out, n, "%s%s", origin, path);
        return;
    }
    const char *slash = strrchr(loc, '/');
    const char *host = strstr(loc, "://");
    host = host ? host + 3 : loc;
    if (!slash || slash <= host) {
        snprintf(out, n, "%s/%s", origin, path);
        return;
    }
    size_t L = (size_t)(slash - loc + 1);
    if (L >= n) {
        L = n - 1;
    }
    memcpy(out, loc, L);
    out[L] = 0;
    strlcat(out, path, n);
}

static const char *hdr_val(const char *pkt, const char *name)
{
    static char v[192];
    v[0] = 0;
    size_t nl = strlen(name);
    for (const char *p = pkt; *p; p++) {
        if (strncasecmp(p, name, nl) == 0) {
            p += nl;
            while (*p == ' ' || *p == '\t') {
                p++;
            }
            const char *e = p;
            while (*e && *e != '\r' && *e != '\n') {
                e++;
            }
            size_t L = (size_t)(e - p);
            if (L >= sizeof(v)) {
                L = sizeof(v) - 1;
            }
            memcpy(v, p, L);
            v[L] = 0;
            return v;
        }
        const char *nlpos = strchr(p, '\n');
        if (!nlpos) {
            break;
        }
        p = nlpos;
    }
    return v;
}

static int loc_known(const char *loc)
{
    for (int i = 0; i < s_pend_n; i++) {
        if (!strcmp(s_pending[i], loc)) {
            return 1;
        }
    }
    for (int i = 0; i < s_srv_n; i++) {
        if (!strcmp(s_srv[i].location, loc)) {
            return 1;
        }
    }
    return 0;
}

static int http_body(const char *url, const char *post, const char *soapact, int timeout_ms)
{
    if (!s_body) {
        return -1;
    }
    s_body[0] = 0;
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = timeout_ms,
        .buffer_size = 4096,
        .buffer_size_tx = 2048,
        .keep_alive_enable = false,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        return -1;
    }
    if (post) {
        esp_http_client_set_method(c, HTTP_METHOD_POST);
        esp_http_client_set_header(c, "Content-Type", "text/xml; charset=\"utf-8\"");
        if (soapact) {
            esp_http_client_set_header(c, "SOAPACTION", soapact);
        }
        esp_http_client_set_header(c, "Connection", "close");
    }
    int plen = post ? (int)strlen(post) : 0;
    esp_err_t err = esp_http_client_open(c, plen);
    if (err != ESP_OK) {
        esp_http_client_cleanup(c);
        return -1;
    }
    if (post && plen) {
        esp_http_client_write(c, post, plen);
    }
    int hdr = esp_http_client_fetch_headers(c);
    (void)hdr;
    int code = esp_http_client_get_status_code(c);
    int n = 0;
    while (n + 1 < s_body_cap) {
        int r = esp_http_client_read(c, s_body + n, s_body_cap - 1 - n);
        if (r <= 0) {
            break;
        }
        n += r;
    }
    s_body[n] = 0;
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return code;
}

static int parse_device_xml(const char *xml, const char *location, dlna_srv_t *out)
{
    strlcpy(out->location, location, sizeof(out->location));
    xml_between(xml, "friendlyName", out->name, sizeof(out->name));
    if (!out->name[0]) {
        strlcpy(out->name, location, sizeof(out->name));
    }
    const char *p = strstr(xml, "urn:schemas-upnp-org:service:ContentDirectory");
    if (!p) {
        return 0;
    }
    const char *end = strstr(p, "</service>");
    char svc[2048];
    size_t L = end && end > p ? (size_t)(end - p) : strnlen(p, sizeof(svc) - 1);  // no read past the body
    if (L >= sizeof(svc)) {
        L = sizeof(svc) - 1;
    }
    memcpy(svc, p, L);
    svc[L] = 0;
    char ctl[192];
    xml_between(svc, "controlURL", ctl, sizeof(ctl));
    if (!ctl[0]) {
        return 0;
    }
    url_join(location, ctl, out->control, sizeof(out->control));
    return !strncmp(out->control, "http", 4);
}

static void load_saved(void)
{
    nvs_handle_t nvs;
    if (nvs_open("dlna", NVS_READONLY, &nvs) != ESP_OK) {
        return;
    }
    int32_t n = 0;
    nvs_get_i32(nvs, "n", &n);
    if (n < 0) {
        n = 0;
    }
    if (n > DLNA_MAX_SERVERS) {
        n = DLNA_MAX_SERVERS;
    }
    int w = 0;
    for (int i = 0; i < n; i++) {
        char key[12];
        snprintf(key, sizeof(key), "l%d", i);
        size_t ln = sizeof(s_saved[w]);
        if (nvs_get_str(nvs, key, s_saved[w], &ln) == ESP_OK && s_saved[w][0]) {
            w++;
        }
    }
    s_saved_n = w;
    nvs_close(nvs);
}

static void store_saved_write(void *unused)
{
    (void)unused;
    nvs_handle_t nvs;
    if (nvs_open("dlna", NVS_READWRITE, &nvs) != ESP_OK) {
        return;
    }
    nvs_set_i32(nvs, "n", s_saved_n);
    for (int i = 0; i < DLNA_MAX_SERVERS; i++) {
        char key[12];
        snprintf(key, sizeof(key), "l%d", i);
        if (i < s_saved_n) {
            nvs_set_str(nvs, key, s_saved[i]);
        } else {
            nvs_erase_key(nvs, key);
        }
    }
    nvs_commit(nvs);
    nvs_close(nvs);
}

/* called from the DLNA task (PSRAM stack): the write goes through nr_flash_call() */
static void store_saved(void)
{
    nr_flash_call(store_saved_write, NULL);
}

static int saved_has(const char *loc)
{
    for (int i = 0; i < s_saved_n; i++) {
        if (!strcmp(s_saved[i], loc)) {
            return 1;
        }
    }
    return 0;
}

static void remember(const char *loc)
{
    if (!loc[0] || saved_has(loc) || s_saved_n >= DLNA_MAX_SERVERS) {
        return;
    }
    strlcpy(s_saved[s_saved_n++], loc, sizeof(s_saved[0]));
    store_saved();
}

static void sock_open(void)
{
    if (s_sock >= 0) {
        return;
    }
    s_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (s_sock < 0) {
        return;
    }
    int yes = 1;
    setsockopt(s_sock, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port = htons(5555);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s_sock, (struct sockaddr *)&a, sizeof(a)) != 0) {
        close(s_sock);
        s_sock = -1;
        return;
    }
    int flags = fcntl(s_sock, F_GETFL, 0);
    fcntl(s_sock, F_SETFL, flags | O_NONBLOCK);
}

static void send_msearch(const char *st)
{
    if (s_sock < 0) {
        return;
    }
    char req[256];
    snprintf(req, sizeof(req),
             "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\n"
             "MAN: \"ssdp:discover\"\r\nMX: 2\r\nST: %s\r\n\r\n",
             st);
    struct sockaddr_in to = {0};
    to.sin_family = AF_INET;
    to.sin_port = htons(1900);
    to.sin_addr.s_addr = inet_addr("239.255.255.250");
    sendto(s_sock, req, (int)strlen(req), 0, (struct sockaddr *)&to, sizeof(to));
}

static void do_search(void)
{
    if (!wifi_sta_ready()) {
        set_status(TR("WiFi отключён", "WiFi offline"));
        ask();
        return;
    }
    s_pend_n = 0;
    s_srv_n = 0;
    s_srv_i = -1;
    s_on_servers = 1;
    s_item_n = 0;
    s_item_i = 0;
    s_scroll = 0;
    s_fetch_i = 0;
    for (int i = 0; i < s_saved_n && s_pend_n < DLNA_MAX_SERVERS; i++) {
        if (s_saved[i][0] && !loc_known(s_saved[i])) {
            strlcpy(s_pending[s_pend_n++], s_saved[i], sizeof(s_pending[0]));
        }
    }
    sock_open();
    send_msearch("urn:schemas-upnp-org:device:MediaServer:1");
    send_msearch("upnp:rootdevice");
    s_searching = 1;
    s_search_until = esp_timer_get_time() + 4000000;
    set_status(TR("Поиск...", "Searching..."));
    ESP_LOGI(TAG, "SSDP search");
    ask();
}

static void poll_ssdp(void)
{
    if (s_sock < 0 || !s_searching) {
        return;
    }
    char buf[768];
    struct sockaddr_in from;
    socklen_t fl = sizeof(from);
    int n = recvfrom(s_sock, buf, sizeof(buf) - 1, 0, (struct sockaddr *)&from, &fl);
    if (n > 0) {
        buf[n] = 0;
        // hdr_val() returns ONE static buffer: copy each value, otherwise loc/st both
        // ended up holding the USN and no server was ever found by the LAN scan
        char loc[192], st[192], usn[192];
        strlcpy(loc, hdr_val(buf, "location:"), sizeof(loc));
        strlcpy(st, hdr_val(buf, "st:"), sizeof(st));
        strlcpy(usn, hdr_val(buf, "usn:"), sizeof(usn));
        char all[400];
        snprintf(all, sizeof(all), "%s%s", st, usn);
        for (char *p = all; *p; p++) {
            *p = (char)tolower((unsigned char)*p);
        }
        int media = strstr(all, "mediaserver") || strstr(all, "rootdevice") || strstr(all, "ssdp:all");
        if (!strncmp(loc, "http", 4) && media && !loc_known(loc) && s_pend_n < DLNA_MAX_SERVERS) {
            strlcpy(s_pending[s_pend_n++], loc, sizeof(s_pending[0]));
            ESP_LOGI(TAG, "LOCATION %s", loc);
        }
    }
    if (esp_timer_get_time() > s_search_until) {
        s_searching = 0;
        s_fetch_i = 0;
        if (s_pend_n == 0) {
            set_status(TR("Нет MiniDLNA в сети", "No MiniDLNA on LAN"));
            ask();
        }
    }
}

static void sync_scroll(void)
{
    int n = s_on_servers ? s_srv_n : s_item_n;
    if (n <= 0) {
        s_scroll = 0;
        return;
    }
    if (s_item_i < 0) {
        s_item_i = 0;
    }
    if (s_item_i >= n) {
        s_item_i = n - 1;
    }
    s_scroll = (s_item_i / 5) * 5;
}

static int audio_score(const char *tag, const char *url)
{
    char low[256];
    strlcpy(low, tag, sizeof(low));
    for (char *p = low; *p; p++) {
        *p = (char)tolower((unsigned char)*p);
    }
    char u[384];
    strlcpy(u, url, sizeof(u));
    for (char *p = u; *p; p++) {
        *p = (char)tolower((unsigned char)*p);
    }
    char *q = strchr(u, '?');
    if (q) {
        *q = 0;
    }
    if (strstr(low, "image/") || strstr(low, "video/")) {
        return -1;
    }
    int s = 0;
    size_t ul = strlen(u);
#define ENDS(ext) (ul >= strlen(ext) && !strcmp(u + ul - strlen(ext), ext))
    if (strstr(low, "audio/mpeg") || ENDS(".mp3")) {
        s = 50;
    } else if (strstr(low, "audio/mp4") || ENDS(".m4a")) {
        s = 40;
    } else if (strstr(low, "audio/aac") || ENDS(".aac")) {
        s = 35;
    } else if (strstr(low, "audio/flac") || ENDS(".flac")) {
        s = 30;
    } else if (strstr(low, "audio/ogg") || ENDS(".ogg") || ENDS(".opus")) {
        s = 25;
    } else if (strstr(low, "audio/")) {
        s = 15;
    } else if (ENDS(".mp3") || ENDS(".wav") || ENDS(".m4a") || ENDS(".flac") || ENDS(".ogg") ||
               ENDS(".opus") || ENDS(".aac") || strstr(u, "/mediaitems/") || strstr(u, "/res/")) {
        s = 10;
    } else {
        return -1;
    }
#undef ENDS
    if (strstr(low, "dlna.org_ci=1")) {
        s -= 12;
    }
    if (strstr(low, "dlna.org_ci=0")) {
        s += 6;
    }
    return s;
}

static void parse_didl(const char *didl, int append)
{
    if (!append) {
        s_item_n = 0;
        if (s_depth > 0) {
            strlcpy(s_item[0].id, "..", sizeof(s_item[0].id));
            strlcpy(s_item[0].title, "..", sizeof(s_item[0].title));
            s_item[0].url[0] = 0;
            s_item[0].folder = 1;
            s_item_n = 1;
        }
    }
    const char *pos = didl;
    while (s_item_n < DLNA_MAX_ITEMS) {
        const char *c = strstr(pos, "<container");
        const char *it = strstr(pos, "<item");
        if (!c && !it) {
            break;
        }
        int folder = (c && (!it || c < it));
        const char *start = folder ? c : it;
        const char *endtag = folder ? "</container>" : "</item>";
        const char *end = strstr(start, endtag);
        if (!end) {
            break;
        }
        pos = end + strlen(endtag);  // "</item>" is 7 chars: +8 skipped past the NUL
        size_t bl = (size_t)(end - start);
        if (bl > 4000) {
            bl = 4000;
        }
        char block[4004];
        memcpy(block, start, bl);
        block[bl] = 0;
        char *gt = strchr(block, '>');
        char head[256] = {0};
        if (gt) {
            size_t hl = (size_t)(gt - block);
            if (hl >= sizeof(head)) {
                hl = sizeof(head) - 1;
            }
            memcpy(head, block, hl);
            head[hl] = 0;
        }
        dlna_item_t item = {0};
        xml_attr(head, "id", item.id, sizeof(item.id));
        item.folder = folder;
        xml_between(block, "dc:title", item.title, sizeof(item.title));
        if (!item.title[0]) {
            xml_between(block, "title", item.title, sizeof(item.title));
        }
        if (!item.title[0]) {
            strlcpy(item.title, item.id, sizeof(item.title));
        }
        if (!folder) {
            int best = -1;
            const char *r = strstr(block, "<res");
            while (r) {
                const char *rgt = strchr(r, '>');
                if (!rgt) {
                    break;
                }
                const char *rend = strstr(rgt, "</res>");
                if (!rend) {
                    break;
                }
                char resTag[256];
                size_t tl = (size_t)(rgt + 1 - r);
                if (tl >= sizeof(resTag)) {
                    tl = sizeof(resTag) - 1;
                }
                memcpy(resTag, r, tl);
                resTag[tl] = 0;
                char url[384];
                size_t ul = (size_t)(rend - (rgt + 1));
                if (ul >= sizeof(url)) {
                    ul = sizeof(url) - 1;
                }
                memcpy(url, rgt + 1, ul);
                url[ul] = 0;
                xml_unescape(url);
                int sc = (!strncmp(url, "http", 4)) ? audio_score(resTag, url) : -1;
                if (sc > best) {
                    best = sc;
                    strlcpy(item.url, url, sizeof(item.url));
                }
                r = strstr(rend, "<res");
            }
            if (!item.url[0]) {
                continue;
            }
        }
        if (!item.id[0]) {
            continue;
        }
        if (append) {
            int dup = 0;
            for (int i = 0; i < s_item_n; i++) {
                if (!strcmp(s_item[i].id, item.id)) {
                    dup = 1;
                    break;
                }
            }
            if (dup) {
                continue;
            }
        }
        s_item[s_item_n++] = item;
    }
    if (s_item_i >= s_item_n) {
        s_item_i = 0;
    }
    sync_scroll();
}

static int soap_int(const char *xml, const char *tag)
{
    char needle[40];
    snprintf(needle, sizeof(needle), "<%s>", tag);
    const char *a = strstr(xml, needle);
    if (!a) {
        snprintf(needle, sizeof(needle), ":%s>", tag);
        a = strstr(xml, needle);
        if (!a) {
            return 0;
        }
    }
    a = strchr(a, '>');
    if (!a) {
        return 0;
    }
    return atoi(a + 1);
}

static int browse_at(const char *object_id, int start, int append)
{
    if (s_srv_i < 0 || s_srv_i >= s_srv_n || s_busy) {
        return 0;
    }
    s_busy = 1;
    set_status(TR("Загрузка...", "Loading..."));
    ask();
    int want = DLNA_MAX_ITEMS - 4;
    if (want < 20) {
        want = 20;
    }
    char oid[96];
    xml_escape(object_id, oid, sizeof(oid));
    char soap[900];
    snprintf(soap, sizeof(soap),
             "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
             "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
             "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">"
             "<s:Body>"
             "<u:Browse xmlns:u=\"urn:schemas-upnp-org:service:ContentDirectory:1\">"
             "<ObjectID>%s</ObjectID>"
             "<BrowseFlag>BrowseDirectChildren</BrowseFlag>"
             "<Filter>*</Filter>"
             "<StartingIndex>%d</StartingIndex>"
             "<RequestedCount>%d</RequestedCount>"
             "<SortCriteria></SortCriteria>"
             "</u:Browse></s:Body></s:Envelope>",
             oid, start, want);
    int code = http_body(s_srv[s_srv_i].control, soap,
                         "\"urn:schemas-upnp-org:service:ContentDirectory:1#Browse\"", 8000);
    const char *rs = strstr(s_body, "Result>");
    const char *re = rs ? strstr(rs, "</") : NULL;
    if (code != 200 || !rs || !re) {
        ESP_LOGW(TAG, "browse HTTP %d", code);
        snprintf(s_status, sizeof(s_status), TR("Ошибка HTTP %d", "Browse HTTP %d"), code);
        s_busy = 0;
        ask();
        return 0;
    }
    const char *gt = strchr(rs, '>');
    if (!gt || gt >= re) {
        s_busy = 0;
        return 0;
    }
    size_t L = (size_t)(re - (gt + 1));
    char *didl = heap_caps_malloc(L + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!didl) {
        s_busy = 0;
        return 0;
    }
    memcpy(didl, gt + 1, L);
    didl[L] = 0;
    xml_unescape(didl);
    if (!strncmp(didl, "<![CDATA[", 9)) {
        char *c1 = strstr(didl, "]]>");
        if (c1) {
            *c1 = 0;
            memmove(didl, didl + 9, strlen(didl + 9) + 1);
        }
    }
    int before = s_item_n;
    parse_didl(didl, append);
    heap_caps_free(didl);
    int returned = soap_int(s_body, "NumberReturned");
    int total = soap_int(s_body, "TotalMatches");
    if (total > 0) {
        s_total_matches = total;
    }
    if (returned <= 0) {
        returned = s_item_n - before;
    }
    strlcpy(s_browse_obj, object_id, sizeof(s_browse_obj));
    s_browse_start = start;
    strlcpy(s_status, s_srv[s_srv_i].name, sizeof(s_status));
    ESP_LOGI(TAG, "items %d/%d", s_item_n, s_total_matches);
    s_busy = 0;
    ask();
    return returned > 0;
}

static void select_server(int idx)
{
    if (idx < 0 || idx >= s_srv_n) {
        return;
    }
    s_srv_i = idx;
    s_on_servers = 0;
    s_depth = 1;
    strlcpy(s_stack[0], "0", sizeof(s_stack[0]));
    s_item_i = 0;
    s_scroll = 0;
    s_browse_start = 0;
    s_total_matches = 0;
    browse_at("0", 0, 0);
}

static void fetch_next_desc(void)
{
    if (s_fetch_i >= s_pend_n) {
        s_searching = 0;
        if (s_srv_n == 0) {
            set_status(TR("Нет MiniDLNA в сети", "No MiniDLNA on LAN"));
        } else {
            snprintf(s_status, sizeof(s_status), TR("Серверов: %d", "%d server(s)"), s_srv_n);
            if (s_srv_n == 1 && !player_is_playing()) {
                select_server(0);
                return;
            }
        }
        ask();
        return;
    }
    if (player_is_playing() && player_source() == SRC_DLNA) {
        return;
    }
    char loc[192];
    strlcpy(loc, s_pending[s_fetch_i++], sizeof(loc));
    ESP_LOGI(TAG, "GET %s", loc);
    int code = http_body(loc, NULL, NULL, 4000);
    if (code == 200 && s_srv_n < DLNA_MAX_SERVERS) {
        dlna_srv_t s;
        if (parse_device_xml(s_body, loc, &s)) {
            s_srv[s_srv_n++] = s;
            ESP_LOGI(TAG, "%s ctl=%s", s.name, s.control);
        }
    }
    if (s_fetch_i >= s_pend_n) {
        s_searching = 0;
        if (s_srv_n == 0) {
            set_status(TR("Нет MiniDLNA в сети", "No MiniDLNA on LAN"));
        } else {
            snprintf(s_status, sizeof(s_status), TR("Серверов: %d", "%d server(s)"), s_srv_n);
            if (s_srv_n == 1 && !player_is_playing()) {
                select_server(0);
                return;
            }
        }
    } else {
        snprintf(s_status, sizeof(s_status), TR("Серверов: %d", "Servers %d"), s_srv_n);
    }
    ask();
}

static void do_add(void)
{
    if (!wifi_sta_ready()) {
        set_status(TR("WiFi отключён", "WiFi offline"));
        ask();
        return;
    }
    char u[192];
    strlcpy(u, s_add_host, sizeof(u));
    if (!strncmp(u, "https://", 8)) {
        char tmp[200];
        snprintf(tmp, sizeof(tmp), "http://%.180s", u + 8);
        strlcpy(u, tmp, sizeof(u));
    }
    if (strncmp(u, "http://", 7) != 0) {
        char tmp[200];
        snprintf(tmp, sizeof(tmp), "http://%.180s", u);
        strlcpy(u, tmp, sizeof(u));
    }
    while (strlen(u) > 8 && u[strlen(u) - 1] == '/') {
        u[strlen(u) - 1] = 0;
    }
    if (strlen(u) < 10) {
        set_status(TR("Неверный адрес", "Bad address"));
        ask();
        return;
    }
    s_busy = 1;
    set_status(TR("Добавление...", "Adding..."));
    ask();
    const char *scheme = strstr(u, "://");
    const char *path = scheme ? strchr(scheme + 3, '/') : NULL;
    char origin[192];
    if (path) {
        size_t L = (size_t)(path - u);
        memcpy(origin, u, L);
        origin[L] = 0;
    } else {
        strlcpy(origin, u, sizeof(origin));
    }
    const char *hostport = origin + 7;
    int has_port = strchr(hostport, ':') != NULL;
    int has_path = path && path[1];
    char cand[8][220];
    int nc = 0;
    if (has_path) {
        strlcpy(cand[nc++], u, sizeof(cand[0]));
    }
    snprintf(cand[nc++], sizeof(cand[0]), "%.180s/rootDesc.xml", origin);
    if (!has_port) {
        snprintf(cand[nc++], sizeof(cand[0]), "%.180s:8200/rootDesc.xml", origin);
        snprintf(cand[nc++], sizeof(cand[0]), "%.180s:8200/description.xml", origin);
    }
    snprintf(cand[nc++], sizeof(cand[0]), "%.180s/description.xml", origin);
    snprintf(cand[nc++], sizeof(cand[0]), "%.180s/DeviceDescription.xml", origin);
    dlna_srv_t s;
    int ok = 0;
    for (int i = 0; i < nc; i++) {
        ESP_LOGI(TAG, "add try %s", cand[i]);
        if (http_body(cand[i], NULL, NULL, 4000) == 200 && parse_device_xml(s_body, cand[i], &s)) {
            ok = 1;
            remember(cand[i]);
            break;
        }
    }
    s_busy = 0;
    if (!ok) {
        set_status(TR("Ошибка добавления", "Add failed"));
        ask();
        return;
    }
    int idx = -1;
    for (int i = 0; i < s_srv_n; i++) {
        if (!strcmp(s_srv[i].location, s.location) || !strcmp(s_srv[i].control, s.control)) {
            idx = i;
        }
    }
    if (idx < 0 && s_srv_n < DLNA_MAX_SERVERS) {
        idx = s_srv_n;
        s_srv[s_srv_n++] = s;
    } else if (idx >= 0) {
        s_srv[idx] = s;
    }
    strlcpy(s_status, s.name, sizeof(s_status));
    if (idx >= 0 && !player_is_playing()) {
        select_server(idx);
    } else {
        s_on_servers = 1;
        ask();
    }
}

static void do_del(int idx)
{
    if (idx < 0 || idx >= s_saved_n) {
        return;
    }
    for (int i = idx; i < s_saved_n - 1; i++) {
        memcpy(s_saved[i], s_saved[i + 1], sizeof(s_saved[0]));
    }
    s_saved_n--;
    store_saved();
    ask();
}

static void do_play(int idx)
{
    if (idx < 0 || idx >= s_item_n || s_item[idx].folder || !s_item[idx].url[0]) {
        return;
    }
    s_switching = 1;
    s_item_i = idx;
    char url[384];
    strlcpy(url, s_item[idx].url, sizeof(url));
    if (!strncmp(url, "https://", 8)) {
        memmove(url + 4, url + 5, strlen(url + 5) + 1);
        memcpy(url, "http", 4);
    }
    ESP_LOGI(TAG, "play %s", url);
    player_play_dlna(url);
    s_track_started = esp_timer_get_time();
    s_same_retry = 0;
    s_switching = 0;
    ask();
}

static int has_more(void)
{
    int playable = 0;
    for (int i = 0; i < s_item_n; i++) {
        if (!s_item[i].folder && s_item[i].url[0]) {
            playable++;
        }
    }
    return s_total_matches > 0 && playable < s_total_matches;
}

static int load_more(void)
{
    if (s_busy) {
        return 0;
    }
    int folders = 0;
    for (int i = 0; i < s_item_n; i++) {
        if (s_item[i].folder) {
            folders++;
        }
    }
    int start = s_item_n - folders;
    if (s_total_matches > 0 && start >= s_total_matches) {
        return 0;
    }
    int old = s_item_n;
    if (!browse_at(s_browse_obj, start, 1)) {
        return 0;
    }
    return s_item_n > old;
}

static void play_adj(int dir)
{
    if (s_item_n <= 0) {
        return;
    }
    int i = s_item_i;
    for (int n = 0; n < DLNA_MAX_ITEMS + 8; n++) {
        int next = i + dir;
        if (next >= s_item_n) {
            if (dir > 0 && has_more() && load_more() && next < s_item_n) {
                /* grew */
            } else if (dir > 0 && !has_more()) {
                player_stop();
                ask();
                return;
            } else {
                next = 0;
            }
        }
        if (next < 0) {
            next = s_item_n - 1;
        }
        i = next;
        if (i >= 0 && i < s_item_n && !s_item[i].folder && s_item[i].url[0]) {
            do_play(i);
            return;
        }
    }
}

static void do_up(void);

static void do_enter(int idx)
{
    if (s_on_servers) {
        if (s_srv_n <= 0) {
            do_search();
        } else {
            select_server(idx);
        }
        return;
    }
    if (idx < 0 || idx >= s_item_n) {
        return;
    }
    if (!strcmp(s_item[idx].id, "..")) {
        do_up();
        return;
    }
    if (s_item[idx].folder) {
        if (s_depth >= DLNA_MAX_DEPTH) {
            return;
        }
        strlcpy(s_stack[s_depth++], s_item[idx].id, sizeof(s_stack[0]));
        s_item_i = 0;
        s_browse_start = 0;
        s_total_matches = 0;
        browse_at(s_item[idx].id, 0, 0);
        return;
    }
    do_play(idx);
}

static void do_up(void)
{
    if (s_on_servers) {
        return;
    }
    if (s_depth <= 1) {
        s_on_servers = 1;
        s_srv_i = -1;
        s_item_n = 0;
        s_item_i = 0;
        s_scroll = 0;
        snprintf(s_status, sizeof(s_status), TR("Серверов: %d", "%d server(s)"), s_srv_n);
        ask();
        return;
    }
    s_depth--;
    s_item_i = 0;
    s_browse_start = 0;
    s_total_matches = 0;
    browse_at(s_stack[s_depth - 1], 0, 0);
}

static void do_cursor(int step)
{
    int n = s_on_servers ? s_srv_n : s_item_n;
    if (n <= 0 || step == 0) {
        return;
    }
    s_item_i += step;
    if (s_item_i < 0) {
        s_item_i = n - 1;
    }
    if (s_item_i >= n) {
        s_item_i = 0;
    }
    s_scroll = (s_item_i / 5) * 5;
    ask();
}

static void do_page(int dir)
{
    int n = s_on_servers ? s_srv_n : s_item_n;
    if (n <= 5) {
        return;
    }
    s_scroll += dir * 5;
    if (s_scroll >= n) {
        s_scroll = 0;
    }
    if (s_scroll < 0) {
        s_scroll = ((n - 1) / 5) * 5;
    }
    s_item_i = s_scroll;
    ask();
}

static void do_power(int on)
{
    if (!on) {
        if (player_source() == SRC_DLNA) {
            player_stop();
        }
        ask();
        return;
    }
    if (s_item_i >= 0 && s_item_i < s_item_n && !s_item[s_item_i].folder && s_item[s_item_i].url[0]) {
        do_play(s_item_i);
        return;
    }
    if (s_srv_n == 0) {
        do_search();
    }
    player_exclusive_source(SRC_DLNA);
    player_set_source(SRC_DLNA);
    ask();
}

static void do_eof(void)
{
    if (s_switching || player_source() != SRC_DLNA) {
        return;
    }
    int64_t now = esp_timer_get_time();
    if (now - s_last_adv < 2500000) {
        return;
    }
    int64_t played = now - s_track_started;
    if (played < 5000000 && s_same_retry < 1) {
        s_same_retry++;
        s_last_adv = now;
        if (s_item_i >= 0 && s_item_i < s_item_n) {
            do_play(s_item_i);
        }
        return;
    }
    s_same_retry = 0;
    s_last_adv = now;
    play_adj(1);
}

static void handle(dq_t m)
{
    switch (m.cmd) {
    case DQ_SEARCH:
        do_search();
        break;
    case DQ_ADD:
        do_add();
        break;
    case DQ_DEL:
        do_del(m.a);
        break;
    case DQ_ENTER:
        do_enter(m.a);
        break;
    case DQ_UP:
        do_up();
        break;
    case DQ_PLAY:
        do_play(m.a);
        break;
    case DQ_PAGE:
        do_page(m.a);
        break;
    case DQ_CURSOR:
        do_cursor(m.a);
        break;
    case DQ_ADJ:
        play_adj(m.a);
        break;
    case DQ_POWER:
        do_power(m.a);
        break;
    case DQ_EOF:
        do_eof();
        break;
    default:
        break;
    }
}

static void dlna_task(void *arg)
{
    (void)arg;
    for (;;) {
        dq_t m;
        while (xQueueReceive(s_q, &m, 0) == pdTRUE) {
            handle(m);
        }
        poll_ssdp();
        if (!s_searching && s_pend_n > 0 && s_fetch_i < s_pend_n) {
            fetch_next_desc();
        }
        vTaskDelay(pdMS_TO_TICKS(40));
    }
}

void dlna_start_search(void)
{
    post(DQ_SEARCH, 0);
}
void dlna_add_manual(const char *host)
{
    if (host) {
        strlcpy(s_add_host, host, sizeof(s_add_host));
    }
    post(DQ_ADD, 0);
}
void dlna_delete_saved(int idx)
{
    post(DQ_DEL, idx);
}
void dlna_enter(int idx)
{
    post(DQ_ENTER, idx);
}
void dlna_go_up(void)
{
    post(DQ_UP, 0);
}
void dlna_play(int idx)
{
    post(DQ_PLAY, idx);
}
void dlna_page(int dir)
{
    post(DQ_PAGE, dir);
}
void dlna_cursor(int step)
{
    post(DQ_CURSOR, step);
}
void dlna_play_adjacent(int dir)
{
    if (dlna_renderer_owns()) {
        return; /* the control point (Music Assistant...) has the queue */
    }
    post(DQ_ADJ, dir);
}
void dlna_power(bool on)
{
    post(DQ_POWER, on ? 1 : 0);
}
void dlna_handle_eof(void)
{
    if (dlna_renderer_owns()) {
        return; /* the control point sees STOPPED and goes on itself */
    }
    post(DQ_EOF, 0);
}

bool dlna_searching(void)
{
    return s_searching;
}
bool dlna_busy(void)
{
    return s_busy;
}
bool dlna_on_servers(void)
{
    return s_on_servers;
}
int dlna_server_count(void)
{
    return s_srv_n;
}
int dlna_server_index(void)
{
    return s_srv_i;
}
int dlna_item_count(void)
{
    return s_item_n;
}
int dlna_item_index(void)
{
    return s_item_i;
}
int dlna_scroll(void)
{
    return s_scroll;
}
int dlna_list_count(void)
{
    return s_on_servers ? s_srv_n : s_item_n;
}
int dlna_saved_count(void)
{
    return s_saved_n;
}
const char *dlna_status(void)
{
    return s_status;
}
const char *dlna_saved_url(int idx)
{
    if (idx < 0 || idx >= s_saved_n) {
        return "";
    }
    return s_saved[idx];
}
const char *dlna_row_name(int idx)
{
    if (s_on_servers) {
        if (idx < 0 || idx >= s_srv_n) {
            return "";
        }
        return s_srv[idx].name;
    }
    if (idx < 0 || idx >= s_item_n) {
        return "";
    }
    return s_item[idx].title;
}
bool dlna_row_folder(int idx)
{
    if (s_on_servers) {
        return true;
    }
    if (idx < 0 || idx >= s_item_n) {
        return false;
    }
    return s_item[idx].folder;
}
bool dlna_row_playing(int idx)
{
    return player_source() == SRC_DLNA && player_is_playing() && idx == s_item_i && !s_on_servers &&
           !s_item[idx].folder;
}

esp_err_t dlna_init(void)
{
    strlcpy(s_status, TR("Поиск в сети или IP", "Scan LAN or add IP"), sizeof(s_status));
    s_q = xQueueCreate(8, sizeof(dq_t));
    s_body = heap_caps_malloc((size_t)s_body_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    load_saved();
    set_status(s_saved_n ? TR("Сохранённые серверы", "Saved DLNA server(s)") : TR("Поиск в сети или IP", "Scan LAN or add IP"));
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(
        dlna_task, "dlna", 16384, NULL, NR_PRIO_NET, NULL, NR_CORE_NET,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "task failed");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
