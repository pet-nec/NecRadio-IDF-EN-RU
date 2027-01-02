#pragma once

#include "app_features.h"
#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

esp_err_t player_start(void);
void player_play_hello(void);
void player_play_doorbell(void);
void player_play_url(const char *url);
void player_play_dlna(const char *url);
/* DLNA renderer (Music Assistant): play url as SRC_DLNA with title/artist from the
 * control point. Returns the play generation; the stream is ours while player_gen()
 * still equals it. Not resumed at boot. */
uint32_t player_play_renderer(const char *url, const char *title, const char *artist);
/* Yandex Music track (direct MP3 link) as SRC_YANDEX; ya_track_eof() when it has played */
uint32_t player_play_yandex(const char *url, const char *title, const char *artist);
/* Audius track as SRC_AUDIUS; au_track_eof() when it has played */
uint32_t player_play_audius(const char *url, const char *title, const char *artist);
/* Jamendo track as SRC_JAMENDO; ja_track_eof() when it has played */
uint32_t player_play_jamendo(const char *url, const char *title, const char *artist);
uint32_t player_gen(void);
/* HLS: on-air time of the sound heard now, ms since 1970; 0 = the stream does not tell it */
int64_t player_air_ms(void);
/* Song title that did not come with the stream (emg_meta.c); ignored if gen is over. */
void player_air_title(uint32_t gen, const char *artist, const char *title);
/* SD / DLNA pipeline held by player_pause() */
bool player_is_paused(void);
void player_play_index(int idx);
void player_play_alarm(int idx); /* a station for the alarm: also when the radio service is off */
/* nr_svc.h: the user switched a source on / off; one that is off stops playing */
void player_service_changed(play_source_t svc);
void player_play_sd(int idx);
void player_stop(void);
/* Stop SD/USB playback and wait until its file is closed. */
void player_quiesce_storage(void);
bool player_pause(void);
bool player_resume(void);
int player_is_sd(void);
play_source_t player_source(void);
bool player_source_is_on(play_source_t src);
void player_source_power(play_source_t src, bool on);
void player_set_source(play_source_t src);
void player_exclusive_source(play_source_t keep);
void player_source_started(play_source_t src);
void player_source_stopped(play_source_t src);
void player_boot_resume(bool autoplay, play_source_t autoplay_src, int autoplay_station,
                        const char *autoplay_url, bool last_ok, bool last_on,
                        play_source_t last_src, int last_station,
                        const char *last_sd, const char *last_url);
void player_i2s_release(void);
void player_bt_follow(void);
void player_i2s_claim(void);
bool player_bt_on_speaker(void);
void player_bt_audio_info(char *buf, size_t n);
bool player_i2s_set_external(bool external);
/* DevKit + RDA5807FP (FM_I2S_OUT): I2S0 full duplex, FM audio read on FM_I2S_DIN and
 * played through the normal volume / tone path. No-ops on other builds. */
bool player_fm_i2s_start(void);
void player_fm_i2s_stop(void);
bool player_is_playing(void);
int player_volume(void);
void player_set_volume(int percent);
void player_set_tone(int bass, int mid, int treble);
/* loudness (тонкомпенсация): bass/treble lift that follows the volume; NVS key "loud" */
void player_set_loudness(bool on);
bool player_loudness(void);
/* auto volume (AGC): station level riding toward one target; NVS key "agc" */
void player_set_agc(bool on);
bool player_agc(void);
/* balance -10 (left only) .. 0 .. +10 (right only); NVS key "bal" */
void player_set_balance(int bal);
int player_balance(void);
/* soft start: 1.5 s fade-in on a new station / source; NVS key "soft" (default on) */
void player_set_soft_start(bool on);
bool player_soft_start(void);
/* extra output gain 0..1 (sleep timer fade-out); not saved */
void player_set_master_fade(float g);
int player_index(void);
const char *player_last_url(void);
const char *player_title(void);
const char *player_artist(void);
const char *player_codec(void);
/* codec may be NULL to leave it; bps < 0 clears the bitrate, bps >= 8000 stores it. */
void player_note_media(const char *codec, int bps);
/* "MP3 128k" when compact, otherwise "MP3 128 kbps". Empty when nothing is playing. */
void player_media_text(char *buf, size_t n, int compact);
int player_buffer_percent(void);
/* Position of the SD / USB / DLNA track: elapsed ms, length ms (0 unknown), permille of
 * the file played (-1 unknown). false when no such track is the current source. */
bool player_track_pos(int *pos_ms, int *dur_ms, int *permille);
/* usb_play.c: start of a USB file (audio bytes after ID3) and what its decoder used. */
void player_track_usb_begin(int64_t total);
void player_track_usb_note(uint32_t consumed, uint32_t frames, uint32_t rate);
const char *player_debug(void);
void player_vu_take(int *left, int *right);
bool player_play_chime(const char *path);
bool player_play_hour_chime(int hour);
/* time signal volume: 0 = auto (radio volume + 18), 5..100 = fixed; NVS key "chVol" */
void player_set_chime_vol(int pct);
int player_chime_vol(void);
bool player_http_lock_timeout(int ms);
void player_http_unlock(void);
void player_set_stream_url_cb(void (*cb)(const char *url));
void player_out_pcm16(int16_t *pcm, int frames, int ch, uint32_t rate);
void player_usb_session_begin(int idx, const char *path);
void player_usb_session_end(void);
void player_usb_out_release(void);
void player_station_deleted(int idx);  /* a station before idx was removed: shift */  /* USB task stopped from outside: free the output */

/* Register all audio decoders + container parsers once (thread-safe, idempotent). */
void player_codecs_register(void);
/* Decoder output (8/16/24/32-bit, any channel count) -> int16, max 2 channels.
 * Converts in place except 8-bit (uses *scratch). Returns frames, 0 = nothing to play. */
int player_pcm_to16(uint8_t *buf, uint32_t decoded, uint8_t ch, uint8_t bps, int16_t **out, uint8_t *out_ch,
                    int16_t **scratch, uint32_t *scratch_cap);
/* FLAC without a frame size limit in its header: fill it in, or the parser drops big frames. */
void player_flac_fix_header(uint8_t *p, size_t n);
void player_station_moved(int from, int to);  /* list reordered in Manage */
void player_station_edited(int idx);          /* name/URL changed in Manage */
void player_boot_preselect(bool autoplay, play_source_t autoplay_src, int autoplay_station,
                           play_source_t last_src, int last_station, const char *last_url);
