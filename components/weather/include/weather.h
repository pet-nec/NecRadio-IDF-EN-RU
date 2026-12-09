#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>

#define WEATHER_DAYS 7

typedef enum {
    WEATHER_OPENMETEO = 0,
    WEATHER_ICON = 1,
    WEATHER_GFS = 2,
    WEATHER_WTTR = 3,
    WEATHER_7TIMER = 4,
    WEATHER_OPENWEATHER = 5,
} weather_provider_t;

typedef struct {
    bool fetched;
    bool fetching;
    float temp;
    float feels;
    int humidity;
    float wind;
    int wind_deg; /* -1 unknown, else 0..359, where the wind comes from */
    int code;
    char city[64];
    char desc[80];
    char text[320];
    char advice[320];
    int day_n;
    int day_code[WEATHER_DAYS];
    float day_tmax[WEATHER_DAYS];
    float day_tmin[WEATHER_DAYS];
    float day_precip[WEATHER_DAYS];
    int day_pop[WEATHER_DAYS];
    float day_wind[WEATHER_DAYS];
} weather_data_t;

esp_err_t weather_start(void);
void weather_configure(bool manual, float lat, float lon, const char *city,
                       int provider, const char *owm_key);
bool weather_set_auto_location(float lat, float lon, const char *city);
void weather_get_config(bool *manual, float *lat, float *lon, char *city, size_t city_n,
                        int *provider, char *owm_key, size_t key_n);
void weather_request_fetch(void);
void weather_set_ticker_enabled(bool enabled);
bool weather_ticker_enabled(void);
bool weather_snapshot(weather_data_t *out);
const char *weather_text(void);
const char *weather_wmo_text(int code);

