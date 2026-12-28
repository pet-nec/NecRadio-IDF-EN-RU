#pragma once

/* Services the user switched off in the web page (Settings - Services). One bit per
 * service: play_source_t values (app_features.h) and NR_SVC_MQTT. A service that is off
 * has no tab on the screen and in the web page and cannot be started by anything (knob,
 * IR remote, MQTT, autoplay); only the alarm may still play its station. settings.c
 * loads and saves the mask (NVS "svcOff"). */

#include <stdbool.h>
#include <stdint.h>

#define NR_SVC_MQTT 8
#define NR_SVC_N    9

extern volatile uint32_t g_nr_svc_off;

static inline bool nr_svc_on(int svc)
{
    return svc < 0 || svc >= NR_SVC_N || !(g_nr_svc_off & (1u << svc));
}
