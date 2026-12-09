#pragma once
#include "board_select.h"
#include "kit_config.h"
#include <stdint.h>

#ifndef KIT_TOUCH
#if defined(NEC_BOARD_JC3248)
#define KIT_TOUCH 1
#elif defined(T_CS) && (T_CS < 0)
#define KIT_TOUCH 0
#else
#define KIT_TOUCH 1
#endif
#endif

void board_init(void);
const char *board_name(void);
void board_rgb_set(uint8_t r, uint8_t g, uint8_t b);
/* 1 when a fitted button is on the RGB LED pin, so the LED must stay off. */
int board_rgb_yields_to_button(void);
