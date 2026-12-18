#include "agc.h"

#include <math.h>

#define AGC_TARGET_DB (-16.0f)   /* RMS re full scale (~ -14 LUFS on typical music) */
#define AGC_MAX_UP_DB 10.0f      /* quiet stations: at most +10 dB */
#define AGC_MAX_DOWN_DB 12.0f    /* loud stations: at most -12 dB */
#define AGC_GATE_DB (-50.0f)     /* quieter blocks (pauses, fades) do not move the level */
#define AGC_TAU_S 4.0f           /* level averaging */
#define AGC_TAU_FAST_S 0.6f      /* the first seconds after a reset */
#define AGC_FAST_S 3.0f
#define AGC_RISE_DB_S 1.5f       /* gain goes up slowly ... */
#define AGC_FALL_DB_S 6.0f       /* ... and down faster */
#define AGC_FAST_DB_S 24.0f      /* both, while catching up after a reset */
#define AGC_PEAK_MAX 32000.0f    /* a block peak times the gain stays under this */

static volatile int s_on;

/* audio writer only */
static int s_have;          /* s_ms holds a measured level */
static float s_ms;          /* averaged mean square, full scale = 1.0 */
static float s_gain_db;     /* current gain */
static float s_fast_left;   /* seconds of fast mode left */
static float s_last = 1.0f;

void autovol_set_enabled(bool on)
{
    s_on = on ? 1 : 0;
}

bool autovol_enabled(void)
{
    return s_on != 0;
}

void autovol_reset(void)
{
    s_have = 0;
    s_ms = 0.0f;
    s_gain_db = 0.0f;
    s_fast_left = AGC_FAST_S;
}

float autovol_last_gain(void)
{
    return s_on ? s_last : 1.0f;
}

float autovol_process(const int16_t *pcm, int frames, int ch, uint32_t rate)
{
    if (!s_on || !pcm || frames <= 0) {
        s_last = 1.0f;
        return 1.0f;
    }
    if (!rate) {
        rate = 44100;
    }
    /* block mean square (both channels together) and peak */
    int n = frames * (ch >= 2 ? 2 : 1);
    uint64_t sq = 0;
    int peak = 0;
    for (int i = 0; i < n; i++) {
        int32_t v = pcm[i];
        sq += (uint32_t)(v * v);
        if (v < 0) {
            v = -v;
        }
        if (v > peak) {
            peak = v;
        }
    }
    float ms = (float)sq / (float)n / (32768.0f * 32768.0f);
    float dt = (float)frames / (float)rate;
    int fast = s_fast_left > 0.0f;
    if (fast) {
        s_fast_left -= dt;
    }
    float ms_db = ms > 1e-12f ? 10.0f * log10f(ms) : -120.0f;
    if (ms_db > AGC_GATE_DB) {
        if (!s_have) {
            s_ms = ms;
            s_have = 1;
        } else {
            float tau = fast ? AGC_TAU_FAST_S : AGC_TAU_S;
            float a = 1.0f - expf(-dt / tau);
            s_ms += (ms - s_ms) * a;
        }
    }
    if (s_have) {
        float lvl_db = 10.0f * log10f(s_ms > 1e-12f ? s_ms : 1e-12f);
        float want = AGC_TARGET_DB - lvl_db;
        if (want > AGC_MAX_UP_DB) {
            want = AGC_MAX_UP_DB;
        }
        if (want < -AGC_MAX_DOWN_DB) {
            want = -AGC_MAX_DOWN_DB;
        }
        float up = (fast ? AGC_FAST_DB_S : AGC_RISE_DB_S) * dt;
        float down = (fast ? AGC_FAST_DB_S : AGC_FALL_DB_S) * dt;
        if (want > s_gain_db + up) {
            s_gain_db += up;
        } else if (want < s_gain_db - down) {
            s_gain_db -= down;
        } else {
            s_gain_db = want;
        }
    }
    float g = powf(10.0f, s_gain_db / 20.0f);
    if (peak > 0 && (float)peak * g > AGC_PEAK_MAX) {
        /* this block would clip: lower now, the normal rise brings it back */
        g = AGC_PEAK_MAX / (float)peak;
        s_gain_db = 20.0f * log10f(g);
    }
    s_last = g;
    return g;
}
