#pragma once

/*
 * Core 1 is audio only. Encoder/touch used to sit there with I2S and
 * woke every 4 ms from a PSRAM stack — that is when the stutters started.
 * Web was already on core 0; encoder now follows UI, not the DAC.
 */
#define NR_CORE_AUDIO 1
#define NR_CORE_NET   0
#define NR_CORE_UI    0
#define NR_CORE_WEB   0
#define NR_CORE_INPUT 0

#define NR_PRIO_AUDIO 4
#define NR_PRIO_WEB   3
#define NR_PRIO_INPUT 3
#define NR_PRIO_NET   2
#define NR_PRIO_UI    1
