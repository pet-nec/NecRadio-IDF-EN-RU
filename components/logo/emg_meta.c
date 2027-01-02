/* Song titles and covers for the European Media Group stations. Their HLS streams carry no
 * titles at all; the stations' own web players take them from this server over a WebSocket.
 * It is not a documented service: if it goes away, the radio simply plays without titles. */
#include "emg_meta.h"

#include "app_cores.h"
#include "emg_parse.h"
#include "logo.h"
#include "player.h"
#include "wifi_sta.h"

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_transport.h"
#include "esp_transport_ssl.h"
#include "esp_transport_ws.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "emg";

#define EMG_HOST "meta.hostingradio.ru"
#define EMG_PATH "/emg/ws?format=native"
#define MSG_CAP  (24 * 1024)  /* an answer with the lyrics in it is 2..6 KB */
#define PEND_N   4            /* songs already announced, not heard yet */
#define GONE_MS  20000        /* "no song" shorter than this is a jingle: keep the title */
#define SILENT_MS (12 * 60 * 1000) /* nothing from the server for so long: connect again */

typedef struct {
    esp_transport_handle_t ssl;
    esp_transport_handle_t ws;
    char *msg;
    int got;       /* bytes of the message so far (also those that did not fit) */
    int frame_got; /* bytes of the current frame */
    TickType_t last_rx;
} conn_t;

/* too big for the stack together with TLS; only the task uses them */
typedef struct {
    conn_t c;
    emg_song_t in;
    emg_song_t cur;
    emg_song_t pend[PEND_N];
    TickType_t pend_rx[PEND_N];
    int pend_n;
    bool have_cur;
    uint32_t cur_gen; /* player generation the title was given to */
    char code[40];
} emg_t;

static void conn_close(conn_t *c)
{
    if (c->ws) {
        esp_transport_close(c->ws);
        esp_transport_destroy(c->ws);
    }
    if (c->ssl) {
        esp_transport_destroy(c->ssl);
    }
    free(c->msg);
    memset(c, 0, sizeof(*c));
}

static bool conn_open(conn_t *c, const char *code)
{
    memset(c, 0, sizeof(*c));
    c->msg = heap_caps_malloc(MSG_CAP + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    c->ssl = esp_transport_ssl_init();
    c->ws = c->ssl ? esp_transport_ws_init(c->ssl) : NULL;
    if (!c->msg || !c->ws) {
        conn_close(c);
        return false;
    }
    esp_transport_ssl_crt_bundle_attach(c->ssl, esp_crt_bundle_attach);
    esp_transport_ws_set_path(c->ws, EMG_PATH);
    char ask[160];
    int n = snprintf(ask, sizeof(ask), "{\"fetch\":{\"current\":[\"%s\"]},\"subscribe\":{\"current\":[\"%s\"]}}",
                     code, code);
    /* at the UI priority the TLS handshake can take longer than the server waits */
    vTaskPrioritySet(NULL, NR_PRIO_NET);
    bool ok = esp_transport_connect(c->ws, EMG_HOST, 443, 8000) >= 0 &&
              esp_transport_ws_send_raw(c->ws, WS_TRANSPORT_OPCODES_TEXT | WS_TRANSPORT_OPCODES_FIN, ask, n, 5000) > 0;
    vTaskPrioritySet(NULL, NR_PRIO_UI);
    if (!ok) {
        conn_close(c);
        return false;
    }
    c->last_rx = xTaskGetTickCount();
    return true;
}

/* 1 = a whole message is in c->msg, 0 = not yet, -1 = the connection is gone */
static int conn_read(conn_t *c, int wait_ms)
{
    char drop[128];
    int room = MSG_CAP - c->got;
    int r = room > 0 ? esp_transport_read(c->ws, c->msg + c->got, room, wait_ms)
                     : esp_transport_read(c->ws, drop, sizeof(drop), wait_ms);
    if (r < 0) {
        return -1;
    }
    if (r == 0) { /* nothing came, or a ping that the transport has answered itself */
        return xTaskGetTickCount() - c->last_rx > pdMS_TO_TICKS(SILENT_MS) ? -1 : 0;
    }
    c->last_rx = xTaskGetTickCount();
    c->got += r;
    c->frame_got += r;
    if (c->frame_got < esp_transport_ws_get_read_payload_len(c->ws)) {
        return 0;
    }
    c->frame_got = 0;
    if (!esp_transport_ws_get_fin_flag(c->ws)) {
        return 0;
    }
    bool whole = c->got <= MSG_CAP && room > 0;
    c->msg[whole ? c->got : 0] = 0;
    c->got = 0;
    return whole ? 1 : 0;
}

static void song_add(emg_t *m)
{
    emg_song_t *s = &m->in;
    if (!s->title[0]) {
        s->at_ms += GONE_MS;
    } else if (m->pend_n && !m->pend[m->pend_n - 1].title[0] && s->at_ms < m->pend[m->pend_n - 1].at_ms) {
        m->pend_n--; /* it was only a jingle */
    }
    const emg_song_t *last = m->pend_n ? &m->pend[m->pend_n - 1] : m->have_cur ? &m->cur : NULL;
    if (last && strcmp(last->title, s->title) == 0 && strcmp(last->artist, s->artist) == 0) {
        return; /* the server repeats itself */
    }
    if (m->pend_n == PEND_N) {
        memmove(&m->pend[0], &m->pend[1], sizeof(m->pend[0]) * (PEND_N - 1));
        memmove(&m->pend_rx[0], &m->pend_rx[1], sizeof(m->pend_rx[0]) * (PEND_N - 1));
        m->pend_n--;
    }
    m->pend[m->pend_n] = *s;
    m->pend_rx[m->pend_n] = xTaskGetTickCount();
    m->pend_n++;
}

/* give the player the song that is heard now */
static void song_show(emg_t *m, uint32_t gen)
{
    int64_t air = player_air_ms();
    int due = 0;
    for (int i = 0; i < m->pend_n; i++) {
        uint32_t waited = pdTICKS_TO_MS(xTaskGetTickCount() - m->pend_rx[i]);
        /* without dates in the stream: an HLS player is some 15 s behind */
        if (air && m->pend[i].at_ms ? air >= m->pend[i].at_ms : waited > 15000) {
            due = i + 1;
        }
    }
    if (due) {
        m->cur = m->pend[due - 1];
        m->have_cur = true;
        m->pend_n -= due;
        memmove(&m->pend[0], &m->pend[due], sizeof(m->pend[0]) * (size_t)m->pend_n);
        memmove(&m->pend_rx[0], &m->pend_rx[due], sizeof(m->pend_rx[0]) * (size_t)m->pend_n);
    }
    if (m->have_cur && (due || m->cur_gen != gen)) {
        m->cur_gen = gen; /* the time signal and a restart wipe the title: give it again */
        logo_art_song_cover(gen, m->cur.cover); /* before the title: that starts the search */
        player_air_title(gen, m->cur.artist, m->cur.title);
    }
}

static void emg_task(void *arg)
{
    emg_t *m = arg;
    TickType_t seen = 0;    /* when the station was last seen playing */
    TickType_t next_try = 0;
    int fails = 0;
    for (;;) {
        char url[256];
        char code[sizeof(m->code)] = {0};
        uint32_t gen = player_gen();
        TickType_t now = xTaskGetTickCount();
        bool playing = player_source() == SRC_STREAM && player_is_playing();
        if (playing) {
            strlcpy(url, player_last_url(), sizeof(url));
            if (!emg_code(url, code, sizeof(code))) {
                code[0] = 0;
            }
        }
        bool same = playing && code[0] && strcmp(code, m->code) == 0;
        if (same) {
            seen = now;
        } else if (m->code[0] && (playing || now - seen > pdMS_TO_TICKS(5000))) {
            conn_close(&m->c); /* another station, or stopped (not just the time signal) */
            m->code[0] = 0;
            m->pend_n = 0;
            m->have_cur = false;
        }
        if (!same) {
            if (code[0] && !m->code[0]) {
                strlcpy(m->code, code, sizeof(m->code));
                seen = now;
                fails = 0;
                next_try = now + pdMS_TO_TICKS(3000); /* the stream first */
            }
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        if (!m->c.ws) {
            if ((int32_t)(now - next_try) >= 0 && wifi_sta_ready() &&
                heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >= 14000 &&
                heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) >= 4096) {
                bool ok = conn_open(&m->c, m->code);
                ESP_LOGI(TAG, "%s: %s int=%u min=%u", m->code, ok ? "connected" : "no connection",
                         (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                         (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
                if (!ok) {
                    fails = fails < 6 ? fails + 1 : 6;
                    next_try = xTaskGetTickCount() + pdMS_TO_TICKS(5000u << fails); /* 10 s .. 5 min */
                }
            } else {
                vTaskDelay(pdMS_TO_TICKS(250));
            }
        } else {
            int r = conn_read(&m->c, 250);
            if (r < 0) {
                ESP_LOGW(TAG, "connection lost");
                conn_close(&m->c);
                fails = fails < 6 ? fails + 1 : 6;
                next_try = xTaskGetTickCount() + pdMS_TO_TICKS(2500u << fails);
            } else if (r > 0) {
                if (emg_parse(m->c.msg, m->code, &m->in)) {
                    fails = 0;
                    song_add(m);
                } else {
                    ESP_LOGW(TAG, "answer: %.120s", m->c.msg);
                }
            }
        }
        song_show(m, gen);
    }
}

void emg_meta_start(void)
{
    emg_t *m = heap_caps_calloc(1, sizeof(emg_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!m || xTaskCreatePinnedToCoreWithCaps(emg_task, "emg", 10240, m, NR_PRIO_UI, NULL, NR_CORE_NET,
                                              MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        ESP_LOGW(TAG, "not started");
        free(m);
    }
}
