#pragma once
/*
 * AGC ("Автоматическая громкость"): rides the level of each station / album toward one
 * target RMS, so switching stations does not need the volume knob. Slow on purpose
 * (seconds), so the music keeps its own dynamics; a block whose peak would clip with
 * the current gain lowers the gain at once (it then recovers slowly).
 *
 * Threads: autovol_set_enabled() from any task (stores a flag). autovol_reset() and
 * autovol_process() belong to the audio writer (player output lock held).
 */
#include <stdbool.h>
#include <stdint.h>

void autovol_set_enabled(bool on);
bool autovol_enabled(void);

/* new station / source: forget the old level, catch up fast for the first seconds */
void autovol_reset(void);

/* Measures this block (int16, ch 1 = mono, 2 = interleaved stereo) and returns the
 * linear gain to apply to it. 1.0 when off. Does not change the samples. */
float autovol_process(const int16_t *pcm, int frames, int ch, uint32_t rate);

/* gain of the last block (1.0 when off): the VU meter shows the level after the AGC */
float autovol_last_gain(void);
