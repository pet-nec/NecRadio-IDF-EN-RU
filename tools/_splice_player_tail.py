from pathlib import Path
p = Path(r"C:\Users\necul\Desktop\NecRadio-IDF\components\player\player.c")
text = p.read_text(encoding="utf-8")
cut = text.find("static void fetch_task(void *arg)")
assert cut > 0
tail = r'''
static void drain_q(void)
{
    hls_buf_t *p;
    while (xQueueReceive(s_play_q, &p, 0) == pdTRUE) {
        if (p) {
            if (p->buf) {
                heap_caps_free(p->buf);
            }
            free(p);
        }
    }
}

static bool q_push(hls_buf_t *seg, uint32_t gen)
{
    if (!seg) {
        return false;
    }
    if (s_abort || gen != s_gen) {
        heap_caps_free(seg->buf);
        free(seg);
        return false;
    }
    if (xQueueSend(s_play_q, &seg, pdMS_TO_TICKS(8000)) != pdTRUE) {
        heap_caps_free(seg->buf);
        free(seg);
        return false;
    }
    return true;
}

static int url_kind(const char *u)
{
    char tmp[512];
    strlcpy(tmp, u, sizeof(tmp));
    for (char *p = tmp; *p; p++) {
        *p = (char)tolower((unsigned char)*p);
    }
    if (strstr(tmp, ".m3u8")) {
        return -1;
    }
    if (strstr(tmp, ".ogg") || strstr(tmp, "flac")) {
        return -2;
    }
    if (strstr(tmp, ".mp3")) {
        return KIND_MP3;
    }
    return KIND_AAC;
}

static void hls_run(const char *master, uint32_t gen)
{
    char media[512] = {0};
    if (!resolve_media_playlist(master, media, sizeof(media))) {
        ESP_LOGE(TAG, "resolve playlist failed");
        return;
    }
    ESP_LOGI(TAG, "media %s", media);

    hls_buf_t pl = {
        .buf = heap_caps_malloc(PLAYLIST_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
        .cap = PLAYLIST_CAP - 1,
        .len = 0,
    };
    if (!pl.buf) {
        return;
    }
    char last[384] = {0};
    bool started = false;

    while (!s_abort && gen == s_gen) {
        if (!wifi_sta_ready()) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        int code = http_get(media, &pl);
        if (code == -2 || s_abort || gen != s_gen) {
            break;
        }
        if (code < 0) {
            vTaskDelay(pdMS_TO_TICKS(1500));
            continue;
        }
        pl.buf[pl.len] = 0;
        char *body = (char *)pl.buf;
        if (!strstr(body, "#EXTM3U")) {
            ESP_LOGW(TAG, "session: %s", body);
            s_cookie[0] = 0;
            if (!resolve_media_playlist(master, media, sizeof(media))) {
                vTaskDelay(pdMS_TO_TICKS(2000));
            }
            continue;
        }

        char segs[MAX_SEGS][384];
        int n = collect_segments(body, segs, MAX_SEGS);
        if (n <= 0) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        int start = 0;
        if (!started) {
            start = n > 1 ? n - 2 : 0;
            started = true;
        } else if (last[0]) {
            start = n;
            for (int i = 0; i < n; i++) {
                if (strcmp(segs[i], last) == 0) {
                    start = i + 1;
                    break;
                }
            }
            if (start >= n) {
                start = n - 1;
                if (strcmp(segs[start], last) == 0) {
                    vTaskDelay(pdMS_TO_TICKS(800));
                    continue;
                }
            }
        }

        for (int i = start; i < n && !s_abort && gen == s_gen; i++) {
            char url[512];
            resolve_relative(media, segs[i], url, sizeof(url));
            hls_buf_t *seg = calloc(1, sizeof(*seg));
            if (!seg) {
                break;
            }
            seg->cap = SEG_CAP;
            seg->kind = KIND_AAC;
            seg->buf = heap_caps_malloc(SEG_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!seg->buf) {
                free(seg);
                break;
            }
            ESP_LOGI(TAG, "GET %s", url);
            int sc = http_get(url, seg);
            if (sc < 0 || seg->len < 32) {
                heap_caps_free(seg->buf);
                free(seg);
                continue;
            }
            strlcpy(last, segs[i], sizeof(last));
            q_push(seg, gen);
        }
        vTaskDelay(pdMS_TO_TICKS(400));
    }
    heap_caps_free(pl.buf);
}

static void icy_run(const char *url, uint32_t gen, int kind)
{
    while (!s_abort && gen == s_gen) {
        if (!wifi_sta_ready()) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        ESP_LOGI(TAG, "stream %s kind=%d", url, kind);
        esp_http_client_config_t cfg = {
            .url = url,
            .timeout_ms = 20000,
            .buffer_size = 4096,
            .buffer_size_tx = 1024,
            .user_agent = HLS_UA,
            .crt_bundle_attach = esp_crt_bundle_attach,
            .keep_alive_enable = true,
        };
        esp_http_client_handle_t c = esp_http_client_init(&cfg);
        if (!c) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        esp_http_client_set_header(c, "Icy-MetaData", "0");
        esp_err_t err = esp_http_client_open(c, 0);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "open %s", esp_err_to_name(err));
            esp_http_client_cleanup(c);
            vTaskDelay(pdMS_TO_TICKS(1500));
            continue;
        }
        int hdr = esp_http_client_fetch_headers(c);
        int code = esp_http_client_get_status_code(c);
        ESP_LOGI(TAG, "HTTP %d hdr=%d", code, hdr);
        if (code < 200 || code >= 400) {
            esp_http_client_close(c);
            esp_http_client_cleanup(c);
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }
        while (!s_abort && gen == s_gen) {
            hls_buf_t *seg = calloc(1, sizeof(*seg));
            if (!seg) {
                break;
            }
            seg->cap = CHUNK_CAP;
            seg->kind = kind;
            seg->buf = heap_caps_malloc(CHUNK_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!seg->buf) {
                free(seg);
                break;
            }
            int r = esp_http_client_read(c, (char *)seg->buf, (int)seg->cap);
            if (r <= 0) {
                heap_caps_free(seg->buf);
                free(seg);
                break;
            }
            seg->len = (size_t)r;
            if (!q_push(seg, gen)) {
                break;
            }
        }
        esp_http_client_close(c);
        esp_http_client_cleanup(c);
        if (!s_abort && gen == s_gen) {
            ESP_LOGW(TAG, "stream ended, retry");
            vTaskDelay(pdMS_TO_TICKS(800));
        }
    }
}

static void fetch_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        char url[512];
        uint32_t gen;
        strlcpy(url, s_url, sizeof(url));
        gen = s_gen;
        s_abort = 0;
        drain_q();
        s_cookie[0] = 0;
        int kind = url_kind(url);
        ESP_LOGI(TAG, "tune %s kind=%d", url, kind);
        if (kind == -2) {
            ESP_LOGW(TAG, "skip ogg/flac (not yet)");
            continue;
        }
        if (kind == -1) {
            hls_run(url, gen);
        } else {
            icy_run(url, gen, kind);
        }
    }
}

void player_play_url(const char *url)
{
    if (!url || !url[0]) {
        return;
    }
    s_abort = 1;
    s_gen++;
    strlcpy(s_url, url, sizeof(s_url));
    if (s_fetch) {
        xTaskNotifyGive(s_fetch);
    }
}

void player_play_index(int idx)
{
    if (!stations_is_stream(idx)) {
        return;
    }
    stations_remember(idx);
    display_now_playing(idx, stations_count(), stations_name(idx));
    ESP_LOGI(TAG, "station %d %s", idx, stations_name(idx));
    player_play_url(stations_url(idx));
}

esp_err_t player_start(void)
{
    s_http_mu = xSemaphoreCreateMutex();
    s_play_q = xQueueCreate(4, sizeof(hls_buf_t *));
    if (!s_http_mu || !s_play_q) {
        return ESP_ERR_NO_MEM;
    }
    xTaskCreatePinnedToCore(play_task, "play", 20480, NULL, 5, NULL, 1);
    xTaskCreatePinnedToCore(fetch_task, "hls", 16384, NULL, 4, &s_fetch, 0);
    return ESP_OK;
}
'''
p.write_text(text[:cut] + tail.lstrip('\n'), encoding="utf-8")
print("spliced", cut)
