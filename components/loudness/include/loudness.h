#pragma once
/*
 * Loudness (тонкомпенсация): at low volume the ear loses bass and treble (equal-loudness
 * contours), so this stage lifts a low shelf (180 Hz, up to +12 dB) and a high shelf
 * (6 kHz, up to +8 dB). At 100 % UI volume the boost is 0 dB and the stage is bypassed.
 *
 * Threads: loudness_set_enabled() may be called from any task (UI, web). It only stores a
 * flag. Coefficients, filter state and scratch buffers belong to the audio writer: every
 * caller of loudness_process() must hold the player output lock (one writer at a time).
 */
#include <stdbool.h>
#include <stdint.h>

void loudness_set_enabled(bool on);
bool loudness_enabled(void);

/* true when enabled and vol_pct (0..100, UI volume) gives a non-zero boost */
bool loudness_engaged(int vol_pct);

/* largest boost (dB) the stage adds at vol_pct, 0 when off: the caller keeps this much headroom */
float loudness_boost_db(int vol_pct);

/* In-place, interleaved stereo int16 (L,R,...), `frames` pairs.
 * gain: linear factor (0..1) applied in float BEFORE the filters: the volume, already
 * limited to 10^(-loudness_boost_db()/20) by the caller (no headroom logic in here).
 * gain0/ramp: the first `ramp` frames go linearly from gain0 to gain (gain of the last
 * block -> this one), so a volume/AGC change does not step at the block edge (click).
 * ramp 0 = gain for the whole block.
 * rate: current I2S sample rate (coefficients are recomputed when it changes).
 * Output is hard-clamped to -32768..32767. */
void loudness_process(int16_t *lr, int frames, uint32_t rate, int vol_pct, float gain0, float gain,
                      int ramp);
