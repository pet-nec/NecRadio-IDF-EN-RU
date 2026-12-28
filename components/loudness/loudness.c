#include "loudness.h"

#include <math.h>
#include <string.h>

#include "dsps_biquad.h"
#include "dsps_biquad_gen.h"
#include "esp_attr.h"
#include "esp_log.h"

static const char *TAG = "loudness";

#define LD_CHUNK 128          /* stereo pairs per float chunk */
/* Corners are chosen for small speakers. The old 85 Hz / 9.5 kHz shelves boosted
 * only where these speakers give almost nothing (at 30 % UI: +0.6 dB at 150 Hz,
 * +0.9 dB at 8 kHz), so on/off sounded the same. With 180 Hz / 6 kHz at 30 % UI:
 * +4.7 dB at 150 Hz, +2.8 dB at 200 Hz, +3.7 dB at 8 kHz; 1 kHz stays at 0 dB. */
#define LD_BASS_HZ 180.0f
#define LD_TREBLE_HZ 6000.0f
#define LD_Q 0.707f
#define LD_BASS_MAX_DB 12.0f  /* low shelf at the lowest volume */
#define LD_TREBLE_MAX_DB 8.0f /* high shelf at the lowest volume */
#define LD_ATTEN_FULL_DB 30.0f /* attenuation that gives the full boost (~3 % UI) */

static volatile int s_on;     /* written by UI/web, read by the audio writer */

/* audio writer only (under the player output lock) */
static uint32_t s_rate;
static int s_step = -1;       /* bass boost in 0.5 dB steps the coefficients were made for */
static int s_last_pct = -1;
static int s_pct_step;
static int s_running;         /* 0: state must be cleared before the next block */
static float s_coef_lo[5];
static float s_coef_hi[5];
static float s_w_lo[2][2];    /* [channel][delay] - separate L and R */
static float s_w_hi[2][2];
/* scratch in internal RAM (static: the FM I2S task has only 3 KB of stack) */
static float s_buf[2][LD_CHUNK] __attribute__((aligned(16)));

void loudness_set_enabled(bool on)
{
    s_on = on ? 1 : 0;
}

bool loudness_enabled(void)
{
    return s_on != 0;
}

/* UI volume -> bass boost, in 0.5 dB steps (0..24).
 * Volume is linear (q15 = pct * 32767 / 100), so the attenuation is -20*log10(pct/100).
 * The sqrt curve rises fast near the top: 70 % -> 4 dB, 50 % -> 5.5 dB, 30 % -> 7 dB,
 * 10 % -> 10 dB, 3 % and less -> 12 dB. Treble gets 2/3 of it (max 8 dB). */
static int pct_to_step(int pct)
{
    if (pct >= 100) {
        return 0;
    }
    float t = 1.0f;
    if (pct > 0) {
        float atten = -20.0f * log10f((float)pct / 100.0f);
        t = atten / LD_ATTEN_FULL_DB;
        if (t > 1.0f) {
            t = 1.0f;
        }
        t = sqrtf(t);
    }
    return (int)lrintf(t * LD_BASS_MAX_DB * 2.0f);
}

static int step_of(int pct)
{
    if (pct != s_last_pct) {
        s_last_pct = pct;
        s_pct_step = pct_to_step(pct);
    }
    return s_pct_step;
}

bool loudness_engaged(int vol_pct)
{
    /* pure function of its input + flag: safe from any task */
    return s_on && pct_to_step(vol_pct) > 0;
}

float loudness_boost_db(int vol_pct)
{
    /* the low shelf is the larger one (treble is 2/3 of it) */
    return s_on ? (float)pct_to_step(vol_pct) * 0.5f : 0.0f;
}

static float norm_freq(float hz, uint32_t rate)
{
    float f = hz / (float)rate;
    if (f > 0.45f) {  /* 22.05 kHz and lower: keep the high shelf below Nyquist */
        f = 0.45f;
    }
    return f;
}

static void make_coefs(int step, uint32_t rate)
{
    float bass = (float)step * 0.5f;
    float treble = bass * (LD_TREBLE_MAX_DB / LD_BASS_MAX_DB);
    dsps_biquad_gen_lowShelf_f32(s_coef_lo, norm_freq(LD_BASS_HZ, rate), bass, LD_Q);
    dsps_biquad_gen_highShelf_f32(s_coef_hi, norm_freq(LD_TREBLE_HZ, rate), treble, LD_Q);
    ESP_LOGD(TAG, "%lu Hz: bass +%.1f dB, treble +%.1f dB", (unsigned long)rate, bass, treble);
}

void loudness_process(int16_t *lr, int frames, uint32_t rate, int vol_pct, float gain0, float gain,
                      int ramp)
{
    if (!lr || frames <= 0) {
        return;
    }
    if (!rate) {
        rate = 44100;
    }
    int step = step_of(vol_pct);
    if (!s_on || step <= 0) {
        s_running = 0;
        return;  /* bypass (caller normally does not get here, see loudness_engaged) */
    }
    if (rate != s_rate || !s_running) {
        /* new rate or coming out of bypass: fresh coefficients, empty delay lines */
        s_rate = rate;
        s_step = step;
        make_coefs(step, rate);
        memset(s_w_lo, 0, sizeof(s_w_lo));
        memset(s_w_hi, 0, sizeof(s_w_hi));
        s_running = 1;
    } else if (step != s_step) {
        /* volume moved: new shelf gains, keep the state (no click) */
        s_step = step;
        make_coefs(step, rate);
    }

    /* Volume first, then the boost. `gain` already holds the headroom (the caller
     * limits it with loudness_boost_db() together with the tone control). */
    float g = gain * (1.0f / 32768.0f);
    if (g < 0.0f) {
        g = 0.0f;
    }
    /* the first `ramp` frames go from gain0 to gain: a gain step at the block edge clicks */
    float g0 = gain0 * (1.0f / 32768.0f);
    if (g0 < 0.0f) {
        g0 = 0.0f;
    }
    if (ramp > frames) {
        ramp = frames;
    }
    float dg = ramp > 0 ? (g - g0) / (float)ramp : 0.0f;
    int pos = 0;

    while (frames > 0) {
        int n = frames > LD_CHUNK ? LD_CHUNK : frames;
        for (int i = 0; i < n; i++, pos++) {
            float gi = pos < ramp ? g0 + dg * (float)pos : g;
            s_buf[0][i] = (float)lr[2 * i] * gi;
            s_buf[1][i] = (float)lr[2 * i + 1] * gi;
        }
        for (int c = 0; c < 2; c++) {
            dsps_biquad_f32(s_buf[c], s_buf[c], n, s_coef_lo, s_w_lo[c]);
            dsps_biquad_f32(s_buf[c], s_buf[c], n, s_coef_hi, s_w_hi[c]);
        }
        for (int i = 0; i < n; i++) {
            for (int c = 0; c < 2; c++) {
                float x = s_buf[c][i] * 32768.0f;
                if (x > 32767.0f) {  /* hard clamp, then round */
                    x = 32767.0f;
                } else if (x < -32768.0f) {
                    x = -32768.0f;
                }
                lr[2 * i + c] = (int16_t)lrintf(x);
            }
        }
        lr += 2 * n;
        frames -= n;
    }
}
