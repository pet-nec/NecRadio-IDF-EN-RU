#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <time.h>

esp_err_t clock_start(void);
bool clock_synced(void);
int clock_second(void);
int clock_minute_of_day(void);
void clock_format_time(char *buf, size_t n);   /* HH:MM:SS, or HH:MM when seconds are off */
void clock_set_show_seconds(bool on);          /* web Clock tab switch (settings clock_sec) */
bool clock_show_seconds(void);
void clock_format_hm(char *buf, size_t n);
void clock_format_date(char *buf, size_t n);
void clock_format_weekday(char *buf, size_t n);
void clock_format_weekday_short(char *buf, size_t n);  /* "пн." .. "вс." / "Mon" .. "Sun" for the main screen */
int clock_wday_bit(void);
int clock_day_minute_key(void);
const char *clock_tz_name(void);
bool clock_get_local(struct tm *ti);
bool clock_set_local(int y, int mo, int d, int hh, int mi, int s);
int clock_source(void); /* 0 time not set, 1 NTP, 2 set by hand */
bool clock_tz_is_manual(void);         /* zone chosen by hand in the web (else IP guess) */
int clock_tz_count(void);              /* zones offered in the web list */
const char *clock_tz_at(int i);
bool clock_set_tz(const char *name);   /* "" / "auto" = by IP; else a name from the list */
