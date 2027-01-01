#include "usb_play.h"

#include "app_cores.h"
#include "esp_audio_simple_dec.h"
#include "esp_audio_simple_dec_default.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "player.h"
#include "sdcard.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

static const char *TAG = "usbplay";

enum { CMD_STOP = -1 };

#define USB_CHUNK 8192

static QueueHandle_t s_q;
static volatile int s_active;
static volatile int s_stop;
static volatile int s_paused;
static TaskHandle_t s_task;
static int16_t *s_scratch;
static uint32_t s_scratch_cap;
static uint64_t s_est_bytes;
static uint64_t s_est_frames;

static const char *usb_kind_name(int dtype)
{
    switch (dtype) {
    case ESP_AUDIO_SIMPLE_DEC_TYPE_MP3:
        return "MP3";
    case ESP_AUDIO_SIMPLE_DEC_TYPE_AAC:
        return "AAC";
    case ESP_AUDIO_SIMPLE_DEC_TYPE_WAV:
        return "WAV";
    case ESP_AUDIO_SIMPLE_DEC_TYPE_FLAC:
        return "FLAC";
    case ESP_AUDIO_SIMPLE_DEC_TYPE_M4A:
        return "M4A";
    case ESP_AUDIO_SIMPLE_DEC_TYPE_OGG:
        return "OGG";
    default:
        return "";
    }
}

static void usb_learn(esp_audio_simple_dec_handle_t dec, uint32_t consumed, uint32_t decoded)
{
    esp_audio_simple_dec_info_t info = {0};
    if (!dec || esp_audio_simple_dec_get_info(dec, &info) != ESP_AUDIO_ERR_OK) {
        return;
    }
    if (decoded && info.sample_rate && info.channel && info.bits_per_sample >= 8) {
        player_track_usb_note(0, decoded / ((uint32_t)info.channel * (info.bits_per_sample / 8)), info.sample_rate);
    }
    int bps = 0;
    if (info.bitrate >= 8000 && info.bitrate <= 1500000) {
        bps = (int)info.bitrate;
        s_est_bytes = 0;
        s_est_frames = 0;
    } else if (decoded && info.sample_rate && info.channel && info.bits_per_sample >= 8) {
        uint32_t bpf = (uint32_t)info.channel * (info.bits_per_sample / 8);
        if (bpf) {
            s_est_bytes += consumed;
            s_est_frames += decoded / bpf;
        }
        if (s_est_frames >= (uint64_t)info.sample_rate * 2) {
            uint64_t br = s_est_bytes * 8ull * info.sample_rate / s_est_frames;
            if (br >= 8000 && br <= 1500000) {
                bps = (int)br;
            }
            s_est_bytes = 0;
            s_est_frames = 0;
        }
    }
    if (bps) {
        player_note_media(NULL, bps);
    }
}

static int kind_from_name(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot) {
        return ESP_AUDIO_SIMPLE_DEC_TYPE_MP3;
    }
    if (!strcasecmp(dot, ".mp3") || !strcasecmp(dot, ".mp2")) {
        return ESP_AUDIO_SIMPLE_DEC_TYPE_MP3;
    }
    if (!strcasecmp(dot, ".aac") || !strcasecmp(dot, ".adts")) {
        return ESP_AUDIO_SIMPLE_DEC_TYPE_AAC;
    }
    if (!strcasecmp(dot, ".wav")) {
        return ESP_AUDIO_SIMPLE_DEC_TYPE_WAV;
    }
    if (!strcasecmp(dot, ".flac")) {
        return ESP_AUDIO_SIMPLE_DEC_TYPE_FLAC;
    }
    if (!strcasecmp(dot, ".m4a") || !strcasecmp(dot, ".mp4")) {
        return ESP_AUDIO_SIMPLE_DEC_TYPE_M4A;
    }
    if (!strcasecmp(dot, ".ogg") || !strcasecmp(dot, ".oga") || !strcasecmp(dot, ".opus")) {
        return ESP_AUDIO_SIMPLE_DEC_TYPE_OGG;
    }
    return ESP_AUDIO_SIMPLE_DEC_TYPE_MP3;
}

/* Container by content (a wrong extension is common): -1 = keep the extension's guess. */
static int kind_from_data(const uint8_t *b, size_t n)
{
    if (n >= 4 && !memcmp(b, "fLaC", 4)) {
        return ESP_AUDIO_SIMPLE_DEC_TYPE_FLAC;
    }
    if (n >= 4 && !memcmp(b, "OggS", 4)) {
        return ESP_AUDIO_SIMPLE_DEC_TYPE_OGG;
    }
    if (n >= 12 && !memcmp(b, "RIFF", 4) && !memcmp(b + 8, "WAVE", 4)) {
        return ESP_AUDIO_SIMPLE_DEC_TYPE_WAV;
    }
    if (n >= 8 && !memcmp(b + 4, "ftyp", 4)) {
        return ESP_AUDIO_SIMPLE_DEC_TYPE_M4A;
    }
    return -1;
}

/* Skip all leading ID3v2 tags with fseek. With cover art they are far bigger than one
 * read chunk; the old code skipped only the part inside the first 4 KB and fed the
 * rest of the picture to the decoder (noise at the start / FLAC refused to open). */
static void skip_id3_file(FILE *f)
{
    long pos = 0;
    for (int guard = 0; guard < 4; guard++) {
        uint8_t h[10];
        if (fseek(f, pos, SEEK_SET) != 0 || fread(h, 1, sizeof(h), f) != sizeof(h) || memcmp(h, "ID3", 3) != 0 ||
            ((h[6] | h[7] | h[8] | h[9]) & 0x80)) {
            break;
        }
        long size = ((long)(h[6] & 0x7f) << 21) | ((long)(h[7] & 0x7f) << 14) | ((long)(h[8] & 0x7f) << 7) |
                    (long)(h[9] & 0x7f);
        size += 10;
        if (h[5] & 0x10) {
            size += 10;
        }
        pos += size;
    }
    fseek(f, pos, SEEK_SET);
}

static void emit(esp_audio_simple_dec_handle_t dec, esp_audio_simple_dec_out_t *out)
{
    esp_audio_simple_dec_info_t info = {0};
    if (esp_audio_simple_dec_get_info(dec, &info) != ESP_AUDIO_ERR_OK || !info.sample_rate) {
        return;
    }
    int16_t *pcm16 = NULL;
    uint8_t ch = 0;
    /* 24/32-bit FLAC/WAV, 8-bit WAV and > 2 channels used to be dropped silently */
    int frames = player_pcm_to16(out->buffer, out->decoded_size, info.channel, info.bits_per_sample, &pcm16, &ch,
                                 &s_scratch, &s_scratch_cap);
    if (frames > 0) {
        player_out_pcm16(pcm16, frames, ch, info.sample_rate);
    }
}

/* Returns how many input bytes were NOT taken (to keep for the next call). */
static size_t feed(esp_audio_simple_dec_handle_t dec, uint8_t *data, size_t len, uint8_t **pcm, uint32_t *pcm_cap,
                   int eos)
{
    static uint8_t dummy;
    esp_audio_simple_dec_raw_t raw = {
        .buffer = (data && len) ? data : &dummy,
        .len = (uint32_t)len,
        .eos = eos ? true : false,
        .consumed = 0,
    };
    int errs = 0;
    int idle = 0;
    while (!s_stop && (raw.len > 0 || raw.eos)) {
        esp_audio_simple_dec_out_t out = {.buffer = *pcm, .len = *pcm_cap};
        raw.consumed = 0;
        esp_audio_err_t er = esp_audio_simple_dec_process(dec, &raw, &out);
        if (er == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
            uint32_t need = out.needed_size > *pcm_cap ? out.needed_size : (*pcm_cap * 2);
            uint8_t *nbuf = heap_caps_realloc(*pcm, need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!nbuf) {
                break;
            }
            *pcm = nbuf;
            *pcm_cap = need;
            continue;
        }
        if (raw.consumed > raw.len) {
            raw.consumed = raw.len;
        }
        if (raw.consumed) {
            player_track_usb_note(raw.consumed, 0, 0);
        }
        if (out.decoded_size > 0) {
            usb_learn(dec, raw.consumed, out.decoded_size);
            emit(dec, &out);
        }
        if (er == ESP_AUDIO_ERR_DATA_LACK || er == ESP_AUDIO_ERR_CONTINUE) {
            /* "need more input" is not a broken frame: never skip bytes for it */
            er = ESP_AUDIO_ERR_OK;
        }
        if (er != ESP_AUDIO_ERR_OK) {
            /* broken frame: skip what the decoder dropped, or one byte to resync */
            if (++errs > 4096 || raw.len == 0) {
                break;
            }
            uint32_t step = raw.consumed ? raw.consumed : 1;
            raw.buffer += step;
            raw.len -= step;
            continue;
        }
        errs = 0;
        if (raw.consumed) {
            raw.buffer += raw.consumed;
            raw.len -= raw.consumed;
            idle = 0;
            continue;
        }
        if (out.decoded_size) {
            idle = 0;  /* cached frame out, call again */
            continue;
        }
        if (raw.len == 0 || ++idle > 2) {
            break;
        }
    }
    return (eos || s_stop) ? 0 : raw.len;
}

static int play_one(int idx, uint8_t **pcm, uint32_t *pcm_cap)
{
    const char *path = sd_file_path(idx);
    if (!path || strncmp(path, "/usb", 4) != 0) {
        return -1;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        ESP_LOGE(TAG, "open %s failed", path);
        return -1;
    }
    player_codecs_register();
    player_usb_session_begin(idx, path);
    ESP_LOGI(TAG, "play %d %s", idx, path);

    uint8_t *chunk = heap_caps_malloc(USB_CHUNK, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!chunk) {
        fclose(f);
        return -1;
    }
    skip_id3_file(f);
    {
        struct stat fst;
        long audio0 = ftell(f);
        player_track_usb_begin((fstat(fileno(f), &fst) == 0 && audio0 >= 0) ? (int64_t)fst.st_size - audio0 : 0);
    }
    s_est_bytes = 0;
    s_est_frames = 0;
    size_t have = fread(chunk, 1, USB_CHUNK, f);
    int dtype = kind_from_data(chunk, have);
    if (dtype < 0) {
        dtype = kind_from_name(path);
    }
    player_note_media(usb_kind_name(dtype), -1);
    if (dtype == ESP_AUDIO_SIMPLE_DEC_TYPE_FLAC) {
        player_flac_fix_header(chunk, have);
    }
    esp_audio_simple_dec_cfg_t cfg = {.dec_type = dtype};
    esp_aac_dec_cfg_t aac_cfg = ESP_AAC_DEC_CONFIG_DEFAULT();
    if (dtype == ESP_AUDIO_SIMPLE_DEC_TYPE_AAC) {
        aac_cfg.aac_plus_enable = true;
        cfg.dec_cfg = &aac_cfg;
        cfg.cfg_size = sizeof(aac_cfg);
    }
    esp_audio_simple_dec_handle_t dec = NULL;
    esp_audio_err_t er = esp_audio_simple_dec_open(&cfg, &dec);
    if (er != ESP_AUDIO_ERR_OK) {
        ESP_LOGE(TAG, "dec open type 0x%x fail %d", (unsigned)dtype, (int)er);
        heap_caps_free(chunk);
        fclose(f);
        return -1;
    }

    while (!s_stop && have > 0 && !sd_upload_busy()) {
        while (s_paused && !s_stop) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        if (s_stop) {
            break;
        }
        /* the decoder may leave bytes untaken: keep them at the buffer start, do not
         * overwrite them with the next read (the old code dropped them) */
        size_t left = feed(dec, chunk, have, pcm, pcm_cap, 0);
        if (left >= have) {
            left = 0;  /* no progress at all: drop to avoid a dead loop */
        }
        if (left) {
            memmove(chunk, chunk + (have - left), left);
        }
        size_t n = fread(chunk + left, 1, USB_CHUNK - left, f);
        have = left + n;
        if (n == 0) {
            if (left) {
                (void)feed(dec, chunk, left, pcm, pcm_cap, 1);
            }
            have = 0;
            break;
        }
    }
    if (!s_stop) {
        feed(dec, NULL, 0, pcm, pcm_cap, 1);
    }
    heap_caps_free(chunk);
    esp_audio_simple_dec_close(dec);
    fclose(f);
    return s_stop ? -2 : 0;
}

static int next_idx(int idx)
{
    int j = sd_auto_next(idx);  /* play order: loop / repeat / shuffle / next folder */
    if (j < 0 || !sd_file_is_usb(j) || sd_file_is_dir(j)) {
        return -1;
    }
    if (j == idx && sd_play_mode() != SD_MODE_REPEAT) {
        return -1;  /* the only track and no repeat: stop */
    }
    return j;
}

static void usb_play_task(void *arg)
{
    (void)arg;
    player_codecs_register();
    uint32_t pcm_cap = 8192;
    uint8_t *pcm = heap_caps_malloc(pcm_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    int cmd;
    for (;;) {
        if (xQueueReceive(s_q, &cmd, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (cmd < 0) {
            s_active = 0;
            continue;
        }
        s_stop = 0;
        s_active = 1;
        int idx = cmd;
        while (!s_stop) {
            int st = play_one(idx, &pcm, &pcm_cap);
            if (st < 0 || s_stop) {
                break;
            }
            int nxt = next_idx(idx);
            if (nxt < 0) {
                break;
            }
            ESP_LOGI(TAG, "next %d", nxt);
            sd_set_playing(nxt);  /* the list shows the track that plays */
            vTaskDelay(pdMS_TO_TICKS(400));
            idx = nxt;
        }
        s_active = 0;
        if (!s_stop) {
            player_usb_session_end();
        } else {
            // stopped from outside (station change / stop): release the output routing too,
            // otherwise pcm_write() kept dropping all radio/SD audio (s_usb_out stayed 1)
            player_usb_out_release();
        }
    }
}

esp_err_t usb_play_init(void)
{
    if (s_q) {
        return ESP_OK;
    }
    s_q = xQueueCreate(4, sizeof(int));
    if (!s_q) {
        return ESP_ERR_NO_MEM;
    }
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(
        usb_play_task, "usbplay", 20480, NULL, NR_PRIO_NET, &s_task, NR_CORE_NET,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        ok = xTaskCreatePinnedToCore(usb_play_task, "usbplay", 12288, NULL, NR_PRIO_NET, &s_task,
                                     NR_CORE_NET);
    }
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void usb_play_start(int idx)
{
    if (!s_q || idx < 0) {
        return;
    }
    s_paused = 0;
    s_stop = 1;  // the task clears it when it takes the new index from the queue
    int stop = CMD_STOP;
    xQueueSend(s_q, &stop, 0);
    xQueueSend(s_q, &idx, 0);
}

void usb_play_stop(void)
{
    s_paused = 0;
    s_stop = 1;
    if (!s_q) {
        return;
    }
    if (s_task && xTaskGetCurrentTaskHandle() == s_task) {
        return;
    }
    int stop = CMD_STOP;
    xQueueSend(s_q, &stop, 0);
    for (int i = 0; i < 50 && s_active; i++) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void usb_play_pause(bool on)
{
    s_paused = on ? 1 : 0;
}

bool usb_play_active(void)
{
    return s_active != 0;
}

bool usb_play_paused(void)
{
    return s_paused != 0;
}
