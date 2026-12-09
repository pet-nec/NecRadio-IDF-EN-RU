#pragma once
#include <stdbool.h>

bool encoder_setup_requested(void);
void encoder_start(void);
/* 1 = swap pins A and B, so the knob turns the other way. The button stays. */
void encoder_set_swap(int on);
