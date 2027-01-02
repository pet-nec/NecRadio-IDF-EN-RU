#include "emg_parse.h"

#include "air_time.h"
#include "cJSON.h"

#include <stdlib.h>
#include <string.h>

/* https://hls-01-regions.emgsound.ru/12_msk/playlist.m3u8: 12 = Retro FM, any city.
 * The numbers are the ones in the players of retrofm.ru and dorognoe.ru. */
static const struct {
    int id;
    const char *code;
} k_ids[] = {
    {1, "retrofm-70"},        {2, "retrofm-80"},         {3, "retrofm-90"},         {5, "retrofm-sanremo"},
    {7, "dorognoe-keks"},     {8, "radio7-love"},        {9, "europaplus-fresh"},   {10, "radio7-happiness"},
    {11, "europaplus"},       {12, "retrofm"},           {13, "radio7"},            {15, "dorognoe"},
    {18, "dorognoe-rock"},    {19, "dorognoe-nostalgia"}, {20, "retrofm-vecherinka"}, {21, "europaplus-top40"},
    {22, "europaplus-party"}, {23, "europaplus-light"},  {27, "europaplus-new"},    {28, "europaplus-urban"},
    {50, "dorognoe-dancerus"},
};

bool emg_code(const char *url, char *code, size_t n)
{
    const char *host = url ? strstr(url, "://") : NULL;
    const char *path = host ? strchr(host + 3, '/') : NULL;
    if (!path) {
        return false;
    }
    host += 3;
    size_t hn = strcspn(host, ":/");
    path++;
    size_t pn = strcspn(path, "/?");
    static const char k_host[] = ".emgsound.ru";
    const size_t kn = sizeof(k_host) - 1;
    if (hn > kn && strncmp(host + hn - kn, k_host, kn) == 0) {
        if (*path >= '0' && *path <= '9') {
            int id = atoi(path);
            for (size_t i = 0; i < sizeof(k_ids) / sizeof(k_ids[0]); i++) {
                if (k_ids[i].id == id) {
                    return strlcpy(code, k_ids[i].code, n) < n;
                }
            }
            return false;
        }
        /* /radio7-michael/, /europaplus-rock/: the name itself */
        if (!pn || pn >= n || strspn(path, "abcdefghijklmnopqrstuvwxyz0123456789-") < pn) {
            return false;
        }
        memcpy(code, path, pn);
        code[pn] = 0;
        return true;
    }
    if (hn == 15 && strncmp(host, "hls.studio21.ru", hn) == 0) {
        return strlcpy(code, "studio21", n) < n;
    }
    if (hn == 15 && strncmp(host, "hls.newradio.ru", hn) == 0) {
        return strlcpy(code, "novoeradio", n) < n;
    }
    return false;
}

static void copy_str(const cJSON *o, const char *key, char *out, size_t n)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    const char *s = cJSON_IsString(v) ? v->valuestring : "";
    while (*s == ' ') {
        s++;
    }
    size_t len = strlen(s);
    if (len >= n) {
        len = n - 1;
        while (len && ((uint8_t)s[len] & 0xC0) == 0x80) {
            len--; /* not in the middle of a character */
        }
    }
    memcpy(out, s, len);
    while (len && out[len - 1] == ' ') {
        len--;
    }
    out[len] = 0;
}

bool emg_parse(const char *json, const char *code, emg_song_t *out)
{
    memset(out, 0, sizeof(*out));
    cJSON *root = cJSON_Parse(json);
    const cJSON *st = cJSON_GetObjectItemCaseSensitive(root, code);
    const cJSON *cur = cJSON_GetObjectItemCaseSensitive(st, "current");
    bool ok = cJSON_IsObject(st); /* {"error": ...} has no such key */
    if (ok) {
        char t[40];
        copy_str(cur, "title", out->title, sizeof(out->title));
        if (out->title[0]) {
            copy_str(cur, "artist", out->artist, sizeof(out->artist));
            copy_str(cur, "coverImageUrl600", out->cover, sizeof(out->cover));
            if (strlen(out->cover) + 1 >= sizeof(out->cover)) {
                out->cover[0] = 0; /* cut: useless */
            }
            copy_str(cur, "startTime", t, sizeof(t));
        } else {
            copy_str(st, "generatedTime", t, sizeof(t));
        }
        out->at_ms = air_time_ms(t);
    }
    cJSON_Delete(root);
    return ok;
}
