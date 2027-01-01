#pragma once

#include "esp_err.h"
#include "board.h"
#include <stdbool.h>
#include <stdint.h>

#define COL_BG          0x4163
#define COL_BG_DARK     0x3102
#define COL_HEADER      0xFD20
#define COL_TEXT        0xFFFF
#define COL_ACCENT      0xFD20
#define COL_MUTED       0x8410
#define COL_SCROLL      0xBDF7
#define COL_BTN_BG      0x2108
#define COL_BTN_FG      0xFFFF
#define COL_BTN_PRESSED 0x07E0
#define COL_BTN_BORDER  0x8410
#define COL_WATER       0x5AEB
#define COL_WATER_ON    0x7C71

#define UI_BASE_W 480
#define UI_BASE_H 320
#define UX(x) ((int)(((long)(x) * (TFT_W) + (UI_BASE_W) / 2) / (UI_BASE_W)))
#define UY(y) ((int)(((long)(y) * (TFT_H) + (UI_BASE_H) / 2) / (UI_BASE_H)))
#define MAIN_SHIFT_UP ((TFT_H < 280) ? 5 : 0)

#define SCROLL_CLIP_X UX(160)
#define SCROLL_CLIP_W UX(160)
#define SCROLL_CLIP_Y UY(78)
#define SCROLL_CLIP_H UY(40)

#define VOL_Y       (UY(218) - MAIN_SHIFT_UP)
#define VOL_BTN_W   UX(56)
#define VOL_BTN_H   UY(36)
#define VOL_MINUS_X UX(12)
/* "+" as far from the right edge as "-" from the left; the bar keeps 8 px to both buttons */
#define VOL_PLUS_X  (TFT_W - VOL_MINUS_X - VOL_BTN_W)
#define VOL_BAR_X   (VOL_MINUS_X + VOL_BTN_W + UX(8))
#define VOL_BAR_W   (VOL_PLUS_X - UX(8) - VOL_BAR_X)
#define VOL_BAR_H   UY(16)

#define BTN_Y       (UY(270) - MAIN_SHIFT_UP)
#define BTN_H       UY(30)
/* PREV PLAY STOP NEXT MENU fill the row: same margin on the right as on the left */
#define BTN_W       ((TFT_W - 2 * BTN_START_X - 4 * BTN_GAP) / 5)
#define BTN_GAP     UX(10)
#define BTN_START_X UX(10)
#define TAB_BTN_X   (BTN_START_X + 4 * (BTN_W + BTN_GAP))
#define TAB_BTN_Y   BTN_Y
#define TAB_BTN_W   (TFT_W - BTN_START_X - TAB_BTN_X)  /* takes the rounding remainder */
#define TAB_BTN_H   BTN_H
#define NAV_BTN_W   BTN_W
#define NAV_BTN_H   BTN_H
#define NAV_BTN_Y   BTN_Y
#define NAV_BACK_X  BTN_START_X
#define SRC_PWR_W   UX(56)
#define SRC_PWR_H   UY(26)
#define SRC_PWR_X   (TFT_W - UX(62))
#define SRC_PWR_Y   7
#define FM_VOL_Y    UY(42)
#define FM_VOL_H    UY(26)

#define LOGO_WIDTH  UX(70)
#define LOGO_HEIGHT UY(48)
#define COVER_SIDE  UY(124)  /* album cover on the Yandex tab */
#define LOGO_X      (TFT_W - LOGO_WIDTH - 6)
#define LOGO_Y      4

#define VU_X_L UX(435)
#define VU_X_R UX(455)
#define VU_W   UX(12)
#define VU_Y   ((TFT_H < 280) ? (UY(75) + 5) : UY(75))
/* 20 px shorter at the bottom: the volume "+" button sits under the bars */
#define VU_H   ((TFT_H < 280) ? (UY(145) - 5 - 20) : (UY(145) - 20))

typedef struct {
    int idx;
    int count;
    int volume;
    int playing;
    const char *name;
    const char *ip;
    const char *time;
    const char *date;
    const char *weekday;
    const char *alarm;
    const uint16_t *logo_pix;
    int ya_logo; /* 1 Yandex Music, 2 Audius, 3 Jamendo plays: its sign instead of the station logo */
    int weather_fetched;
    int weather_code;
    float weather_temp;
    const char *weather_text;
    const char *track;
    const char *codec;
    const char *media; /* "MP3 128k": codec / bitrate in two lines left of the VU; empty hides it */
    int buffer_percent;
    int show_buffer;
    int vu_left;
    int vu_right;
    int wifi_ok;
    int wifi_rssi;
    int browse;
} display_main_info_t;

typedef struct {
    int count;
    int current;
    int offset;
    int pwr_on;
    bool (*is_stream)(int idx);
    const char *(*name)(int idx);
} display_list_info_t;

esp_err_t display_init(void);
void display_set_brightness(int percent);
void display_sleep_backlight(void);
void display_wake_backlight(void);
void display_fill(uint16_t rgb565);
void display_fill_bg(void);
void display_fill_rect(int x, int y, int w, int h, uint16_t rgb565);
void display_blit(int x, int y, int w, int h, const uint16_t *pix);
void display_fill_round_rect(int x, int y, int w, int h, int r, uint16_t rgb565);
/* translucent "glass" panel over what is already drawn; alpha 0..256 */
void display_draw_glass(int x, int y, int w, int h, int r, uint16_t tint, int alpha);
void display_draw_round_rect(int x, int y, int w, int h, int r, uint16_t rgb565);
void display_draw_str(int x, int y, int scale, uint16_t rgb565, const char *s);
void display_draw_logisoso(int x, int y_baseline, uint16_t color, const char *s);
void display_draw_logisoso42(int x, int y_baseline, uint16_t color, const char *s);
void display_draw_script(int x, int y_baseline, uint16_t color, const char *s);
void display_draw_script_pct(int x, int y_baseline, uint16_t color, const char *s, int pct);
int display_script_width_pct(const char *s, int pct);
int display_logisoso_width(const char *s);
void display_draw_logisoso_pct(int x, int y_baseline, uint16_t color, const char *s, int pct);
int display_logisoso_width_pct(const char *s, int pct);
int display_logisoso_center_x(const char *s, int canvas_w);
int display_logisoso_height(void);
int display_logisoso_ascent(void);
int display_logisoso42_width(const char *s);
int display_logisoso42_height(void);
void display_flush(void);
/* log how long the full frames took since the last call (flush + waiting for the CPU) */
void display_perf_log(void);
int display_is_flushing(void);
int display_bus_try(void);
void display_bus_give(void);
void display_boot_screen(const char *msg);
/* full-screen "reflash once over USB" notice for radios on the old 3 MB layout */
void display_relayout_notice(const char *url);

typedef struct {
    int present;
    int fm_on;
    int browse;
    int volume;
    int pick;  /* 0 FM, 1 BT, 2 SD-USB */
    int hide;  /* bit 0 FM, bit 1 BT, bit 2 SD-USB: tile not drawn (module not in the kit) */
    const char *freq;
    const char *rds;
    const char *ap_status;  /* "AP ok ..." or why the setup AP did not start */
} display_setup_ap_info_t;

void display_draw_setup_ap(const display_setup_ap_info_t *info);
int display_setup_tile_hit(int x, int y);  /* -1 none, 0..2 tile, 3 settings */
/* hold the frame buffer for a screen drawn from outside (ticker off) */
void display_lock(void);
void display_unlock(void);
void display_draw_utf8(int x, int y_baseline, uint16_t color, const char *s);
void display_draw_utf8_ex(int x, int y_baseline, uint16_t color, const char *s, int scale);
int display_utf8_width(const char *s);
int display_utf8_width_ex(const char *s, int scale);
void display_draw_utf8_pct(int x, int y_baseline, uint16_t color, const char *s, int pct);
int display_utf8_width_pct(const char *s, int pct);
/* faux-bold unifont: strokes bold + 1 px thick, spacing px extra between letters */
void display_draw_utf8_bold(int x, int y_baseline, uint16_t color, const char *s, int bold, int spacing);
int display_utf8_width_bold(const char *s, int bold, int spacing);
/* drop an incomplete multi-byte character at the end (after strlcpy/snprintf cut it) */
void display_utf8_trim_tail(char *s);
int display_utf8_chars(const char *s);
void display_set_touch_ui(int enabled);
int display_touch_ui(void);
/* 1 = picture turned 180 degrees. Takes effect on the next flush. */
void display_set_rot180(int on);
int display_rot180(void);
void display_set_ap_layout(int on);
void display_set_ap_car(int sel, int on, int edit);
void display_set_ap_vu(int left, int right, int playing);
void display_set_ap_vol(int vol);
/* 0 miss, 1 HOME, 2 MENU, 3 minus, 4 plus, 5 bar (*bar_pct 0..100) */
int display_ap_ctrl_hit(int x, int y, int *bar_pct);
void display_draw_button(int x, int y, int w, int h, const char *label, int pressed, int text_size);
void display_now_playing(int idx, int count, const char *name);
void display_draw_main(const display_main_info_t *info);
/* screen point inside the weather icon / temperature of the main screen (touch button) */
bool display_main_weather_hit(int x, int y);
/* screen point on the NecRadio title of the main screen */
bool display_main_title_hit(int x, int y);
void display_draw_list(const display_list_info_t *info);
int display_list_rows(void);              /* stations per page (5, or 4 on 320x240) */
int display_list_arrow_hit(int x, int y); /* -1 = <<, 1 = >>, 0 = none */

typedef struct {
    int pwr_on;
    int bt_on;
    int connected;
    const char *status;
    const char *phone;
    const char *track;
} display_bt_info_t;

void display_draw_bt(const display_bt_info_t *info);

/* Yandex Music tab (Music Assistant via Home Assistant plays on the DLNA renderer) */
typedef struct {
    int pwr_on;
    int playing;        /* PAUSE on the play button */
    int progress;       /* permille, -1 hides the bar */
    const char *status;
    const char *artist;
    const char *title;
    const uint16_t *cover; /* COVER_SIDE x COVER_SIDE RGB565, NULL = placeholder */
    int cover_side;
    int volume;            /* 0..100 */
    int service;           /* 0 Yandex, 1 Audius, 2 Jamendo (same screen, own header and sign) */
    const char *wave_label; /* Audius / Jamendo: genre / list on the big button */
    int focus;             /* YA_BTN_* under the encoder cursor, 0 = none */
    int list_btn;          /* LIST button next to the wave button */
} display_ya_info_t;

/* buttons of that screen, also the result of display_ya_hit() */
enum {
    YA_BTN_WAVE = 1,
    YA_BTN_PREV,
    YA_BTN_PLAY,
    YA_BTN_STOP,
    YA_BTN_NEXT,
    YA_BTN_VOL_DOWN,
    YA_BTN_VOL_UP,
    YA_BTN_VOL_BAR,
    YA_BTN_LIST,
    /* not from display_ya_hit(): common to all tabs */
    YA_BTN_PWR,
    YA_BTN_HOME,
    YA_BTN_MENU,
};

void display_draw_ya(const display_ya_info_t *info);
/* 0 none, else YA_BTN_WAVE .. YA_BTN_LIST */
int display_ya_hit(int x, int y);

/* track list of the Yandex tab, YA_LIST_ROWS on a page */
#define YA_LIST_ROWS 5
typedef struct {
    int pwr_on;
    int count;
    int current; /* the track that plays, -1 = none */
    int cursor;  /* also picks the page */
    void (*row)(int idx, char *out, size_t n);
} display_ya_list_t;

enum { YA_LIST_ROW1 = 1, YA_LIST_PGUP = YA_LIST_ROW1 + YA_LIST_ROWS, YA_LIST_BACK, YA_LIST_PGDN };

void display_draw_ya_list(const display_ya_list_t *info);
/* 0 none, YA_LIST_ROW1 + row on the page, or a button */
int display_ya_list_hit(int x, int y);

typedef struct {
    int pwr_on;
    int present;
    int fm_on;
    int scanning;
    int scan_count;
    int stereo;
    int rssi;
    int volume;
    int fav_index;
    int fav_count;
    const char *freq;
    const char *rds;
    const char *fav_name;
    int browse;
    int wifi_off;  /* setting: Wi-Fi stopped while FM plays */
} display_fm_info_t;

void display_draw_fm(const display_fm_info_t *info);

typedef struct {
    int pwr_on;
    int searching;
    int on_servers;
    int count;
    int current;
    int offset;
    const char *status;
    const char *(*name)(int idx);
    bool (*folder)(int idx);
    bool (*playing)(int idx);
} display_dlna_info_t;

void display_draw_dlna(const display_dlna_info_t *info);

typedef struct {
    int pwr_on;
    int fetched;
    int fetching;
    float temp;
    float feels;
    int humidity;
    float wind;
    int wind_deg; /* -1 unknown, else 0..359, where the wind comes from */
    int code;
    int night; /* 1 = night clip (before 07:00 and from 21:00) */
    const char *city;
    const char *desc;
    const char *advice;
    int day_n;
    const int *day_code;
    const float *day_tmax;
    const float *day_tmin;
    int buttons;
} display_weather_info_t;

void display_draw_weather(const display_weather_info_t *info);
/* Header MJPEG from /sd/weather. begin() returns the clip bottom, or 0. */
int display_weather_clip_begin(int fetched, int code, float temp_c, float wind_kmh, int night);
void display_weather_clip_paint(void);
/* Shows the next strip frame in order. Does not cover the rest of the page. */
int display_weather_clip_tick(void);
void display_weather_clip_stop(void);
void display_flush_rect(int x, int y, int w, int h);

typedef struct {
    int count, current, offset, pwr_on;
    const char *heading;
    const char *empty1;
    const char *empty2;
    const char *(*name)(int idx);
} display_sd_info_t;

typedef struct {
    int enabled, hour, minute, volume, station, days;
    int off_enabled, off_hour, off_minute;
    int field, day_cursor;
    int edit;  /* 1 = turning changes the focused value (thick accent frame) */
    const char *station_name;
    const char *now;
} display_clock_info_t;

typedef struct {
    int count, selected, category, category_count, offset;
    int busy, has_more, marked;
    const char *category_name;
    const char *status;
    const char *(*name)(int idx);
    bool (*is_marked)(int idx);
    int field;  /* encoder focus: 0 category, 1 SEARCH, 2 list, 3 <<, 4 ADD, 5 >> */
    int edit;   /* 1 = turning edits the focused field (category / list cursor) */
} display_search_info_t;

void display_draw_sd(const display_sd_info_t *info);
void display_draw_clock(const display_clock_info_t *info);
/* encoder focus on the bottom HOME (1) / MENU (2) buttons, 0 = none; drawn by the next screen */
void display_set_nav_focus(int focus);
void display_draw_search(const display_search_info_t *info);
void display_draw_menu(const char *const *labels, int count, int selected);
/* lit >= 0: that cell is drawn tinted ("switch on"); a label may hold one '\n' (2 lines) */
/* lit: bit mask of the cells shown "on" (green) */
void display_draw_menu_ex(const char *const *labels, int count, int selected, int lit);
/* Tabs screen icons (components/display/tab_icons.h, made by tools/tab_icons) */
typedef enum {
    DISP_ICON_NONE = -1,
    DISP_ICON_PLAYER = 0,
    DISP_ICON_RADIO,
    DISP_ICON_SD,
    DISP_ICON_DLNA,
    DISP_ICON_FM,
    DISP_ICON_BT,
    DISP_ICON_YANDEX,
    DISP_ICON_AUDIUS,
    DISP_ICON_JAMENDO,
    DISP_ICON_CLOCK,
    DISP_ICON_WEATHER,
    DISP_ICON_SEARCH,
    DISP_ICON_N
} display_icon_t;
/* icons[i] >= 0: cell i shows that icon with its label under it; when the cell is too low
 * for both, the icon alone and the selected label goes to the header. icons may be NULL. */
void display_draw_menu_icons(const char *const *labels, const signed char *icons, int count, int selected,
                             int lit);
void display_menu_cell(int index, int count, int *x, int *y, int *w, int *h);
/* bg: full-screen picture (song cover), NULL = wallpaper */
void display_draw_saver_clock(const uint16_t *bg, const char *time, const char *weekday, const char *date);
void display_refresh_time(const char *time, const char *date, const char *weekday,
                          const char *ip, int show_buffer, int buffer_percent, const char *media);
void display_refresh_track(const char *track);
void display_refresh_vu(int left, int right, int playing, const char *track);
void display_set_vu_off(int off); /* 1 = VU bars not drawn (FM, web setting fmVu) */
/* main screen: frosted-glass track progress drawn over the SD-USB / DLNA / BT heading
 * (heading height x 100 px, scaled on narrower screens); permille 0..1000, -1 hides */
void display_set_track_progress(int permille);
int display_width(void);
int display_height(void);
