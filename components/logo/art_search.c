#include "art_search.h"

#include "cJSON.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define NORM_MAX 200

/* next UTF-8 character; a broken byte is returned as it is */
static uint32_t u8_next(const char **p)
{
    const uint8_t *s = (const uint8_t *)*p;
    uint32_t c = s[0];
    int more = 0;
    if (c >= 0xC2 && c < 0xE0) {
        c &= 0x1F;
        more = 1;
    } else if (c >= 0xE0 && c < 0xF0) {
        c &= 0x0F;
        more = 2;
    } else if (c >= 0xF0 && c < 0xF5) {
        c &= 0x07;
        more = 3;
    }
    for (int i = 1; i <= more; i++) {
        if ((s[i] & 0xC0) != 0x80) {
            (*p)++;
            return s[0];
        }
        c = (c << 6) | (s[i] & 0x3F);
    }
    *p += 1 + more;
    return c;
}

bool art_has_cyrillic(const char *s)
{
    while (*s) {
        uint32_t c = u8_next(&s);
        if (c >= 0x400 && c < 0x530) {
            return true;
        }
    }
    return false;
}

/* Lower case, no accents, punctuation = space, one space around every word:
 * "S.E.X." -> " s e x ". Words can then be compared with strstr(). */
static void norm(const char *in, char *out, size_t n)
{
    static const char k_latin1[] = "aaaaaaaceeeeiiiidnooooo ouuuuypsaaaaaaaceeeeiiiidnooooo ouuuuypy"; /* U+00C0.. */
    size_t o = 0;
    out[o++] = ' ';
    while (*in && o + 4 < n) {
        uint32_t c = u8_next(&in);
        if (c == '\'' || c == '`' || c == 0x2019 || c == 0x2018 || c == 0xFEFF || (c >= 0x300 && c < 0x370)) {
            continue; /* don't = dont; the invisible BOM; accents sent as separate characters */
        }
        if (c >= 'A' && c <= 'Z') {
            c += 32;
        } else if (c >= 0xC0 && c <= 0xFF) {
            c = (uint8_t)k_latin1[c - 0xC0];
        } else if (c >= 0x410 && c <= 0x42F) {
            c += 32;
        } else if (c >= 0x400 && c <= 0x40F) {
            c += 80;
        }
        if (c == 0x451) {
            c = 0x435; /* yo = ye */
        } else if (c == 0x439) {
            c = 0x438; /* short i = i: some stations lose the mark above it */
        }
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            out[o++] = (char)c;
        } else if (c < 0x100 || (c >= 0x2000 && c < 0x2070)) {
            if (out[o - 1] != ' ') {
                out[o++] = ' ';
            }
        } else if (c < 0x800) {
            out[o++] = (char)(0xC0 | (c >> 6));
            out[o++] = (char)(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out[o++] = (char)(0xE0 | (c >> 12));
            out[o++] = (char)(0x80 | ((c >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (c & 0x3F));
        }
    }
    if (out[o - 1] != ' ') {
        out[o++] = ' ';
    }
    out[o] = 0;
}

/* every word of a is in b, in any order ("antonov yuri" = "yuri antonov"); a = norm() text */
static bool words_all(const char *a, const char *b)
{
    char w[NORM_MAX];
    if (!a[1]) {
        return false; /* nothing left after norm() */
    }
    while (a[1]) {
        const char *e = strchr(a + 1, ' ');
        size_t len = (size_t)(e - a) + 1; /* with both spaces */
        memcpy(w, a, len);
        w[len] = 0;
        if (!strstr(b, w)) {
            return false;
        }
        a = e;
    }
    return true;
}

static bool words_in(const char *a, const char *b)
{
    return words_all(a, b) || words_all(b, a);
}

void art_fix_artist(const char *raw, char *out, size_t n)
{
    char in[NORM_MAX];
    if (strncmp(raw, "\xEF\xBB\xBF", 3) == 0) {
        raw += 3; /* invisible UTF-8 mark before the name */
    }
    art_clean_title(raw, in, sizeof(in)); /* "D. White feat Soulya ID" -> "D. White" */
    const char *c = strchr(in, ',');
    if (c && c > in) {
        const char *first = c + 1;
        while (*first == ' ') {
            first++;
        }
        size_t last_n = (size_t)(c - in);
        /* one word on each side only: "Tyler, The Creator" and "Earth, Wind & Fire" stay */
        if (*first && !strpbrk(first, " ,") && !memchr(in, ' ', last_n) && strlen(first) + last_n + 2 <= n) {
            snprintf(out, n, "%s %.*s", first, (int)last_n, in);
            return;
        }
        /* "SURNAME, NAMESURNAME, NAME": two Russian singers glued together. The first
         * surname and the title are enough to find the song. */
        if (strchr(first, ',') && !memchr(in, ' ', last_n) && art_has_cyrillic(in) && last_n < n) {
            snprintf(out, n, "%.*s", (int)last_n, in);
            return;
        }
    }
    snprintf(out, n, "%s", in);
}

void art_clean_title(const char *in, char *out, size_t n)
{
    static const char *const k_cut[] = {"(", "[", "|", " feat.", " feat ", " ft.", " ft ", " Feat.", " Feat ", " Ft.",
                                        " FEAT.", " FEAT ", " FT."};
    while (*in == ' ') {
        in++;
    }
    size_t len = strlen(in);
    for (size_t i = 0; i < sizeof(k_cut) / sizeof(k_cut[0]); i++) {
        const char *p = strstr(in, k_cut[i]);
        if (p && p > in && (size_t)(p - in) < len) { /* "(I Can't Get No) ..." stays */
            len = (size_t)(p - in);
        }
    }
    while (len && in[len - 1] == ' ') {
        len--;
    }
    if (len >= n) {
        len = n - 1;
        while (len && ((uint8_t)in[len] & 0xC0) == 0x80) {
            len--; /* not in the middle of a character */
        }
    }
    memcpy(out, in, len);
    out[len] = 0;
}

void art_url_add(char *url, size_t n, const char *text)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t o = strlen(url);
    while (*text) {
        const char *p = text;
        (void)u8_next(&text);
        if (o + (size_t)(text - p) * 3 + 1 > n) {
            break;
        }
        for (; p < text; p++) {
            uint8_t c = (uint8_t)*p;
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                c == '.') {
                url[o++] = (char)c;
            } else {
                url[o++] = '%';
                url[o++] = hex[c >> 4];
                url[o++] = hex[c & 15];
            }
        }
    }
    url[o] = 0;
}

/* same letters, spaces do not count: "gudbai" = "gud bai" */
static bool same_squeezed(const char *a, const char *b)
{
    bool any = false;
    for (;;) {
        while (*a == ' ') {
            a++;
        }
        while (*b == ' ') {
            b++;
        }
        if (*a != *b) {
            return false;
        }
        if (!*a) {
            return any;
        }
        any = true;
        a++;
        b++;
    }
}

int art_match(const char *want_artist, const char *want_title, const char *artist, const char *title)
{
    char a[NORM_MAX], b[NORM_MAX], t[NORM_MAX];
    if (!artist || !title) {
        return 0;
    }
    norm(want_artist, a, sizeof(a));
    norm(artist, b, sizeof(b));
    if (!words_in(a, b)) {
        return 0;
    }
    art_clean_title(want_title, t, sizeof(t));
    norm(t, a, sizeof(a));
    norm(title, b, sizeof(b));
    if (a[1] && strcmp(a, b) == 0) {
        return 3;
    }
    if (same_squeezed(a, b)) {
        return 2;
    }
    /* "Baby Tonight (Devochka noch)": the wanted title is the one in brackets */
    const char *open = strchr(title, '(');
    const char *close = open ? strchr(open, ')') : NULL;
    if (close && (size_t)(close - open) < sizeof(t)) {
        memcpy(t, open + 1, (size_t)(close - open) - 1);
        t[close - open - 1] = 0;
        norm(t, b, sizeof(b));
        if (same_squeezed(a, b)) {
            return 2;
        }
    }
    /* "Song - Radio Edit", "Song (Live)": the wanted title must start the found one */
    art_clean_title(title, t, sizeof(t));
    norm(t, b, sizeof(b));
    if (same_squeezed(a, b)) {
        return 2;
    }
    return a[1] && b[1] && (strncmp(a, b, strlen(a)) == 0 || strncmp(b, a, strlen(b)) == 0) ? 2 : 0;
}

static const char *jstr(const cJSON *o, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

/* copy the link with its size "from" (the last one in the link) changed to side x side */
static bool sized_url(const char *u, const char *from, int side, char *url, size_t n)
{
    if (!u || strncmp(u, "http", 4) != 0) {
        return false;
    }
    const char *at = NULL;
    for (const char *p = u; (p = strstr(p, from)) != NULL; p++) {
        at = p;
    }
    int w = at ? snprintf(url, n, "%.*s%dx%d%s", (int)(at - u), u, side, side, at + strlen(from))
               : snprintf(url, n, "%s", u);
    return w > 0 && (size_t)w < n;
}

bool art_pick_itunes(const char *json, const char *artist, const char *title, int side, char *url, size_t n)
{
    cJSON *root = cJSON_Parse(json);
    const char *best = NULL;
    int top = 0;
    const cJSON *it;
    cJSON_ArrayForEach(it, cJSON_GetObjectItemCaseSensitive(root, "results")) {
        int m = art_match(artist, title, jstr(it, "artistName"), jstr(it, "trackName"));
        if (m > top && jstr(it, "artworkUrl100")) {
            top = m;
            best = jstr(it, "artworkUrl100");
        }
    }
    bool ok = sized_url(best, "100x100", side, url, n);
    char *tail = ok ? strstr(url, "bb.jpg") : NULL;
    if (tail && !tail[6] && strlen(url) + 4 <= n) {
        strcpy(tail, "bb-60.jpg"); /* JPEG quality: a third fewer bytes, darkened anyway */
    }
    cJSON_Delete(root);
    return ok;
}

bool art_pick_deezer(const char *json, const char *artist, const char *title, int side, char *url, size_t n)
{
    cJSON *root = cJSON_Parse(json);
    const char *best = NULL;
    int top = 0;
    const cJSON *it;
    cJSON_ArrayForEach(it, cJSON_GetObjectItemCaseSensitive(root, "data")) {
        const char *cov = jstr(cJSON_GetObjectItemCaseSensitive(it, "album"), "cover_big");
        int m = art_match(artist, title, jstr(cJSON_GetObjectItemCaseSensitive(it, "artist"), "name"),
                          jstr(it, "title"));
        if (m > top && cov && !strstr(cov, "cover//")) { /* "//" = no picture, a grey stub */
            top = m;
            best = cov;
        }
    }
    bool ok = sized_url(best, "500x500", side, url, n);
    cJSON_Delete(root);
    return ok;
}

bool art_pick_deezer_artist(const char *json, const char *artist, int side, char *url, size_t n)
{
    char a[NORM_MAX], b[NORM_MAX];
    cJSON *root = cJSON_Parse(json);
    bool ok = false;
    const cJSON *it;
    norm(artist, a, sizeof(a));
    cJSON_ArrayForEach(it, cJSON_GetObjectItemCaseSensitive(root, "data")) {
        const char *name = jstr(it, "name");
        const char *pic = jstr(it, "picture_big");
        if (!name || !pic || strstr(pic, "artist//")) {
            continue;
        }
        norm(name, b, sizeof(b));
        if (a[1] && strcmp(a, b) == 0) { /* only the very same name: this is a guess already */
            ok = sized_url(pic, "500x500", side, url, n);
            break;
        }
    }
    cJSON_Delete(root);
    return ok;
}
