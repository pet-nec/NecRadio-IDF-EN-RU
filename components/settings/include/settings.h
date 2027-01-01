#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool autoplay;
    int autoplay_st;
    int autoplay_src;
    char autoplay_url[384];
    bool boot_hello;
    bool hour_chime;
    int chime_from;  /* hourly time announcement: first hour (0..23) */
    int chime_to;    /* last hour; from > to wraps over midnight */
    int chime_vol;   /* time signal volume: 0 = auto (radio + 18), 5..100 fixed */
    bool i2s_ext;
    bool touch_ui;
    uint8_t touch_rot; /* touch turned clockwise, in quarters: 0, 1=90, 2=180, 3=270 */
    bool disp_rot180;  /* picture turned 180 degrees */
    bool touch_mx;     /* touch X mirrored, picture stays */
    bool enc_swap;     /* encoder pins A and B swapped, button stays */
    bool screensaver;
    int saver_clock_s;  /* screensaver: seconds of the clock page */
    int saver_wx_s;     /* seconds of the weather page, 0 = never */
    bool saver_cover;   /* song cover from the internet behind the clock (NVS "svCov") */
    bool scroll_wx;
    bool scroll_track;
    bool fm_vu;        /* VU meter while FM plays (off = no 10 Hz redraw, less FM noise) */
    bool fm_rds;       /* RDS reception in FM (off = no station text, no RDS redraws) */
    bool fm_wifi_off;  /* Wi-Fi stopped while FM plays (off = modem power save only) */
    bool clock_sec;    /* clocks show seconds (off = HH:MM everywhere, redraw once a minute) */
    bool last_play_ok;
    bool last_power_on;
    int last_play_src;
    int last_play_st;
    char last_play_sd[160];
    char last_play_url[384];
    int brightness;
    int bass;
    int mid;
    int treble;
    bool loudness;     /* tone compensation at low volume (NVS "loud", default off) */
    bool agc;          /* auto volume: station level riding (NVS "agc", default off) */
    int balance;       /* -10 left only .. +10 right only (NVS "bal") */
    bool soft_start;   /* 1.5 s fade-in on a new station / source (NVS "soft", default on) */
    int sd_mode;       /* SD/USB order: 0 folder loop, 1 repeat track, 2 shuffle, 3 next folder ("sdMode") */
    bool alarm_on;
    int alarm_h;
    int alarm_m;
    int alarm_vol;
    int alarm_st;
    int alarm_days;
    bool alarm_off_on;
    int alarm_off_h;
    int alarm_off_m;
    bool wx_manual;
    float wx_lat;
    float wx_lon;
    char wx_city[64];
    int wx_provider;
    char wx_owm[80];
    char mqtt_broker[80];
    int mqtt_port;
    char mqtt_user[64];
    char mqtt_pass[64];
} settings_t;

void settings_load(void);
void settings_save(void);
/* same, written later from an internal-stack task: use it from the UI task */
void settings_save_async(void);
void settings_save_weather(void);
void settings_save_mqtt(void);
void settings_save_alarm(void);
settings_t *settings_get(void);
