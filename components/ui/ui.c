#include "ui.h"

#include "app_cores.h"
#include "app_features.h"
#include "btlink.h"
#include "clock.h"
#include "display.h"
#include "dlna.h"
#include "nr_svc.h"
#include "yamusic.h"
#include "audius.h"
#include "jamendo.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "fm.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "logo.h"
#include "player.h"
#include "radiobrowser.h"
#include "sdcard.h"
#include "settings.h"
#include "stations.h"
#include "weather.h"
#include "wifi_sta.h"
#include "nr_lang.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "ui";

void ui_media_label(char *buf, size_t n, int compact)
{
    if (!buf || !n) {
        return;
    }
    buf[0] = 0;
    if (player_source() == SRC_BT) {
        bt_media_text(buf, n, compact);
        return;
    }
    player_media_text(buf, n, compact);
}

typedef enum {
    UI_MAIN = 0,
    UI_LIST,
    UI_SD,
    UI_DLNA,
    UI_FM,
    UI_BT,
    UI_YA,
    UI_AU,
    UI_JA,
    UI_CLOCK,
    UI_WEATHER,
    UI_SEARCH,
    UI_MENU
} ui_mode_t;

static const ui_mode_t k_all_tabs[] = {
    UI_MAIN, UI_LIST, UI_SD, UI_DLNA, UI_FM, UI_BT, UI_YA, UI_AU, UI_JA, UI_CLOCK, UI_WEATHER, UI_SEARCH
};
/* both languages: TR() is a run-time choice, not usable in a static table */
static const char *k_tab_lab_ru[] = {
    "ПЛЕЕР", "NecRadio", "SD-USB", "DLNA", "FM", "BT", "ЯНДЕКС", "AUDIUS", "JAMENDO", "ЧАСЫ", "ПОГОДА", "ПОИСК"
};
static const char *k_tab_lab_en[] = {
    "PLAYER", "NecRadio", "SD-USB", "DLNA", "FM", "BT", "YANDEX", "AUDIUS", "JAMENDO", "CLOCK", "WX", "FIND"
};
enum { TAB_ALL_N = sizeof(k_all_tabs) / sizeof(k_all_tabs[0]) };

/* Tabs of modules not chosen in the flasher (FM, BT, SD-USB) are left out: the list is
 * built from g_kit, so a universal update image follows the kit stored in NVS. Services
 * switched off in the web page are left out too: ui_services_tick() has it built again. */
static ui_mode_t s_tabs[TAB_ALL_N];
static const char *s_tab_lab[TAB_ALL_N];
static int s_tab_cnt;

static int mode_avail(ui_mode_t m)
{
    switch (m) {
    case UI_LIST:
    case UI_SEARCH: return nr_svc_on(SRC_STREAM);
    case UI_FM: return KIT_FM && nr_svc_on(SRC_FM);
    case UI_BT: return KIT_BT && nr_svc_on(SRC_BT);
    case UI_SD: return KIT_SD_USB && nr_svc_on(SRC_SD);
    case UI_DLNA: return nr_svc_on(SRC_DLNA);
    case UI_YA: return nr_svc_on(SRC_YANDEX);
    case UI_AU: return nr_svc_on(SRC_AUDIUS);
    case UI_JA: return nr_svc_on(SRC_JAMENDO);
    default: return 1;
    }
}

static int tab_count(void)
{
    if (s_tab_cnt == 0) {
        const char **lab = g_kit.lang_en ? k_tab_lab_en : k_tab_lab_ru;
        for (int i = 0; i < TAB_ALL_N; i++) {
            if (mode_avail(k_all_tabs[i])) {
                s_tabs[s_tab_cnt] = k_all_tabs[i];
                s_tab_lab[s_tab_cnt] = lab[i];
                s_tab_cnt++;
            }
        }
    }
    return s_tab_cnt;
}
#define TAB_N tab_count()
#define k_tabs s_tabs
#define k_tab_lab s_tab_lab

/* offline (setup AP) picker tiles: 0 FM, 1 BT, 2 SD-USB, 3 Settings */
static int pick_avail(int i)
{
    switch (i) {
    case 0: return mode_avail(UI_FM);
    case 1: return mode_avail(UI_BT);
    case 2: return mode_avail(UI_SD);
    default: return 1;
    }
}

static int pick_step(int i, int dir)
{
    for (int k = 0; k < 4; k++) {
        i = (i + (dir > 0 ? 1 : 3)) % 4;
        if (pick_avail(i)) {
            break;
        }
    }
    return i;
}

static ui_mode_t s_mode = UI_MAIN;
static ui_mode_t s_before_menu = UI_MAIN;
static int s_menu_sel;
static int s_list_off;
static int s_list_sel;
static int s_sd_off;
static int s_sd_sel;
static int s_nav_focus;
static int s_clock_field;
static int s_day_cursor;
static int s_search_field;  /* 0 category, 1 SEARCH, 2 list, 3 <<, 4 ADD, 5 >>, 6 HOME, 7 MENU */
static int s_search_edit;   /* 1 = turning edits the focused field */
static int s_search_cat;    /* category being picked while editing */
static int s_rb_sel;
#define SF_N 8
#define SF_HOME 6

/* Alarm tab fields, same order as NecRadio Universal: every weekday is its own field,
 * HOME / MENU at the bottom are reachable with the knob too. */
enum {
    CF_ON = 0, CF_START_H, CF_START_M, CF_STOP, CF_STOP_H, CF_STOP_M,
    CF_DAY0, CF_DAY6 = CF_DAY0 + 6,
    CF_STATION, CF_VOL, CF_TEST, CF_HOME, CF_MENU
};
static int s_fm_focus;
static volatile int s_need_draw;
static volatile int s_touch_hold;
static QueueHandle_t s_ev;
static volatile int s_saver_enabled = 1;
static volatile int s_saver;
static int s_saver_page;
static TickType_t s_saver_at;

/* how long each screensaver page stays (web Settings); weather 0 s = clock only */
static TickType_t saver_page_ticks(int page)
{
    settings_t *s = settings_get();
    if (page) {
        return pdMS_TO_TICKS((s->saver_wx_s > 0 ? s->saver_wx_s : 1) * 1000);
    }
    if (s->saver_wx_s <= 0) {
        return portMAX_DELAY / 2;  /* never leave the clock page */
    }
    return pdMS_TO_TICKS((s->saver_clock_s > 0 ? s->saver_clock_s : 60) * 1000);
}
static TickType_t s_last_action;
static int s_last_alarm_key = -1;
static int s_last_chime_key = -1;
static int s_chime_miss_key = -1;
static int s_enc_aux;  /* 1 station browse, 2 FM tuning, 3 BT tracks, ENC_AUX_BTN */
#define ENC_AUX_BTN    4      /* Yandex / Audius / Jamendo: the knob moves a cursor over the buttons */
#define ENC_AUX_BTN_MS 10000  /* untouched this long: back to volume */
static int s_svc_sel;         /* index in k_svc_btn */
static int s_ya_list;         /* Yandex tab: the track list is open instead of the player */
static int s_ya_sel;          /* its cursor */
static int s_ya_cur;          /* the track that played when it was drawn last */
static TickType_t s_enc_aux_at;
static int s_clock_edit;
static int s_setup_ap;
static int s_setup_pick;  /* 0 FM, 1 BT, 2 SD-USB on the offline picker */
static int s_wf;          /* settings tile: WF_* (0 off, menu, network list, keyboard, ...) */
static int s_ap_mode;     /* 0 volume, 1 carousel, 2 edit button */
static int s_ap_i;

enum { UI_EV_TAP = 1, UI_EV_SWIPE = 2, UI_EV_ENC_TURN = 3, UI_EV_ENC_CLICKS = 4, UI_EV_ENC_LONG = 5,
       UI_EV_REMOTE = 6, UI_EV_IR_CMD = 7, UI_EV_WEB_ACT = 8 };
static char s_ir_cmd[28];

typedef struct {
    int t;
    int a;
    int b;
} ui_ev_t;

static void enter_mode(ui_mode_t m);
static int next_stream(int idx, int dir);
static void main_skip(int dir);
static void main_pp(void);
static void main_stop(void);
static void main_to_radio(void);
static void main_stop(void);
static void enc_fm_pp(void);
static void enc_bt_pp(void);
static void page_sd(int dir);
static void sd_enc_turn(int step);
static void go_home(void);

static void ui_ev_ensure(void)
{
    if (!s_ev) {
        s_ev = xQueueCreate(16, sizeof(ui_ev_t));
    }
}

void ui_post_tap(int x, int y)
{
    ui_ev_ensure();
    if (!s_ev) {
        return;
    }
    ui_ev_t e = {.t = UI_EV_TAP, .a = x, .b = y};
    xQueueSend(s_ev, &e, 0);
}

void ui_post_swipe(int dir)
{
    if (!s_ev) {
        return;
    }
    ui_ev_t e = {.t = UI_EV_SWIPE, .a = dir, .b = 0};
    xQueueSend(s_ev, &e, 0);
}

void ui_touch_hold(int down)
{
    s_touch_hold = down ? 1 : 0;
}

void ui_set_screensaver(int enabled)
{
    s_saver_enabled = enabled ? 1 : 0;
    if (!s_saver_enabled) {
        s_saver = 0;
    }
}

void ui_note_action(void)
{
    s_last_action = xTaskGetTickCount();
    display_wake_backlight();  // no-op unless the alarm STOP dimmed it
    if (s_saver) {
        s_saver = 0;
        s_saver_page = 0;
        s_need_draw = 1;
    }
}

void ui_web_activity(void)
{
    ui_ev_ensure();
    if (!s_ev) {
        return;
    }
    ui_ev_t e = {.t = UI_EV_WEB_ACT, .a = 0, .b = 0};
    xQueueSend(s_ev, &e, 0);
}

bool ui_screensaver_on(void)
{
    return s_saver != 0;
}

/* touch calibration draws its own screen: the UI task must not draw meanwhile */
static volatile int s_ui_paused;
void ui_pause(bool on)
{
    s_ui_paused = on ? 1 : 0;
    if (!on) {
        s_need_draw = 1;
    }
}

bool ui_touch_enabled(void)
{
    return settings_get()->touch_ui;
}

static int tab_index(ui_mode_t m)
{
    for (int i = 0; i < TAB_N; i++) {
        if (k_tabs[i] == m) {
            return i;
        }
    }
    return 0;
}

static void reset_nav(void)
{
    s_nav_focus = 0;
    s_fm_focus = 0;
}

static void list_show_sel(void)
{
    int skipped = 0;
    for (int i = 0; i < stations_count(); i++) {
        if (!stations_is_stream(i)) {
            continue;
        }
        if (i == s_list_sel) {
            int rows = display_list_rows();
            s_list_off = (skipped / rows) * rows;
            return;
        }
        skipped++;
    }
}

static void sync_list(void)
{
    s_list_sel = stations_current();
    if (stations_count() > 0 && !stations_is_stream(s_list_sel)) {
        s_list_sel = next_stream(s_list_sel, 1);
    }
    list_show_sel();
}

static void sync_sd(void)
{
    int cur = sd_playing_index();
    if (cur < 0) {
        cur = s_sd_sel;
    }
    if (cur < 0) {
        cur = 0;
    }
    s_sd_sel = cur;
    s_sd_off = (cur / 5) * 5;
}

static void enter_mode(ui_mode_t m)
{
    if (!mode_avail(m)) {
        m = UI_MAIN;  /* module not in this kit (IR "tab:fm", web, ...) */
    }
    s_mode = m;
    s_enc_aux = 0;
    s_ya_list = 0;
    s_clock_edit = 0;
    reset_nav();
    if (m == UI_LIST) {
        sync_list();
    }
    if (m == UI_SD) {
        sync_sd();
    }
    if (m == UI_DLNA && dlna_list_count() == 0 && !dlna_searching()) {
        dlna_start_search();
    }
    if (m == UI_CLOCK) {
        s_clock_field = 0;
    }
    if (m == UI_WEATHER) {
        weather_request_fetch();
    }
    if (m == UI_SEARCH) {
        s_search_field = 0;
        s_search_edit = 0;
    }
    s_need_draw = 1;
}

void ui_enter_bt(void) { enter_mode(UI_BT); }
void ui_enter_ya(void) { enter_mode(UI_YA); }
void ui_enter_au(void) { enter_mode(UI_AU); }
void ui_enter_ja(void) { enter_mode(UI_JA); }
void ui_enter_fm(void) { enter_mode(UI_FM); }
void ui_enter_dlna(void) { enter_mode(UI_DLNA); }
void ui_enter_weather(void) { enter_mode(UI_WEATHER); }

static void open_menu(void)
{
    if (s_mode == UI_MENU) {
        enter_mode(s_before_menu);
        return;
    }
    s_before_menu = s_mode;
    s_menu_sel = 0;
    s_mode = UI_MENU;
    reset_nav();
    s_need_draw = 1;
}

static int setup_picker(void)
{
    return s_setup_ap && s_mode != UI_FM && s_mode != UI_BT && s_mode != UI_SD;
}

static void setup_open_pick(void)
{
    static const ui_mode_t k_pick[] = { UI_FM, UI_BT, UI_SD };
    int i = s_setup_pick;
    s_wf = 0;
    if (i < 0) {
        i = 0;
    }
    if (i > 2) {
        i = 2;
    }
    if (!pick_avail(i)) {
        return;  /* tile hidden: module not in this kit */
    }
    enter_mode(k_pick[i]);
    s_ap_mode = 0;
    s_ap_i = 0;
    if (i == 0) {
        if (fm_present() && !fm_is_on()) {
            fm_start();
        }
    } else if (i == 1) {
        if (!bt_is_on()) {
            bt_link_start();
        }
    } else {
        player_source_power(SRC_SD, true);
    }
}

static int ap_btn_n(void)
{
    if (setup_picker()) {
        return 4;  /* FM, BT, SD-USB, Settings */
    }
    if (s_mode == UI_FM) {
        return 10;
    }
    if (s_mode == UI_BT) {
        return 7;
    }
    if (s_mode == UI_SD) {
        return 5;
    }
    return 0;
}

static int ap_btn_adj(int i)
{
    if (s_mode == UI_FM) {
        return i == 1 || i == 3 || i == 7 || i == 8;
    }
    if (s_mode == UI_SD) {
        return i == 1;
    }
    return 0;
}

static void ap_btn_turn(int i, int step)
{
    if (s_mode == UI_FM) {
        if (i == 1 || i == 3) {
            if (!fm_is_on() && fm_present()) {
                fm_start();
            }
            fm_tune_by(step > 0 ? 10 : -10);
        } else if (i == 7) {
            fm_fav_step(step > 0 ? 1 : -1);
        } else if (i == 8) {
            fm_fav_step(step > 0 ? 1 : -1);
        }
        return;
    }
    if (s_mode == UI_SD && i == 1) {
        sd_enc_turn(step);
    }
}

static void sd_activate(int i);

static void ap_btn_click(int i)
{
    if (s_mode == UI_FM) {
        if (i == 0) {
            fm_seek(-1);
        } else if (i == 1) {
            if (!fm_is_on() && fm_present()) {
                fm_start();
            }
            fm_tune_by(-10);
        } else if (i == 2) {
            enc_fm_pp();
        } else if (i == 3) {
            if (!fm_is_on() && fm_present()) {
                fm_start();
            }
            fm_tune_by(10);
        } else if (i == 4) {
            fm_seek(1);
        } else if (i == 5) {
            fm_scan_start();
        } else if (i == 6) {
            fm_fav_add();
        } else if (i == 7) {
            fm_fav_step(-1);
        } else if (i == 8) {
            fm_fav_step(1);
        } else if (i == 9) {
            go_home();
        }
        return;
    }
    if (s_mode == UI_BT) {
        if (i == 0) {
            if (bt_is_on()) {
                bt_link_stop();
            } else {
                bt_link_start();
            }
        } else if (i >= 1 && i <= 5) {
            const char *cmd[] = {"PREV", "PLAY", "PAUSE", "STOP", "NEXT"};
            if (!bt_is_on()) {
                bt_link_start();
            }
            bt_avrcp(cmd[i - 1]);
        } else if (i == 6) {
            go_home();
        }
        return;
    }
    if (s_mode == UI_SD) {
        if (i == 0) {
            player_source_power(SRC_SD, !player_source_is_on(SRC_SD));
        } else if (i == 1 && sd_file_count() > 0) {
            int play = s_sd_sel;
            if (play < 0) {
                play = 0;
            }
            sd_activate(play);
        } else if (i == 2) {
            page_sd(-1);
        } else if (i == 3) {
            page_sd(1);
        } else if (i == 4) {
            go_home();
        }
    }
}

static void ap_tab_pp(void)
{
    if (s_mode == UI_FM) {
        enc_fm_pp();
    } else if (s_mode == UI_BT) {
        enc_bt_pp();
    } else if (s_mode == UI_SD) {
        if (player_is_playing() && player_source() == SRC_SD) {
            if (!player_pause()) {
                player_stop();
            }
        } else if (sd_file_count() > 0) {
            int i = s_sd_sel;
            if (i < 0) {
                i = 0;
            }
            sd_activate(i);
        }
    }
}

static void ap_apply_draw(void)
{
    display_set_nav_focus(0);
    if (s_mode == UI_SD) {
        display_set_ap_car(-1, 0, 0);
    } else {
        display_set_ap_car(setup_picker() ? s_setup_pick : s_ap_i, s_ap_mode >= 1, s_ap_mode == 2);
    }
    display_set_ap_vol(player_volume());
    int vl = 0, vr = 0;
    player_vu_take(&vl, &vr);
    display_set_ap_vu(vl, vr, player_is_playing() || fm_is_on());
}

static void go_home(void)
{
    if (s_setup_ap) {
        s_mode = UI_MAIN;
        s_enc_aux = 0;
        s_ap_mode = 0;
        reset_nav();
        s_need_draw = 1;
        return;
    }
    enter_mode(UI_MAIN);
}

static void go_next_tab(void)
{
    int i = (tab_index(s_mode) + 1) % TAB_N;
    enter_mode(k_tabs[i]);
}

static void go_prev_tab(void)
{
    int i = (tab_index(s_mode) + TAB_N - 1) % TAB_N;
    enter_mode(k_tabs[i]);
}

static int stream_total(void)
{
    int n = 0;
    for (int i = 0; i < stations_count(); i++) {
        if (stations_is_stream(i)) {
            n++;
        }
    }
    return n;
}

static void page_list(int dir)
{
    int total = stream_total();
    int rows = display_list_rows();
    s_list_off += dir * rows;
    if (s_list_off < 0) {
        s_list_off = 0;
    }
    int max_off = ((total + rows - 1) / rows - 1) * rows;
    if (max_off < 0) {
        max_off = 0;
    }
    if (s_list_off > max_off) {
        s_list_off = max_off;
    }
}

static void page_sd(int dir)
{
    int n = sd_file_count();
    s_sd_off += dir * 5;
    if (s_sd_off < 0) {
        s_sd_off = 0;
    }
    int max_off = ((n + 4) / 5 - 1) * 5;
    if (max_off < 0) {
        max_off = 0;
    }
    if (s_sd_off > max_off) {
        s_sd_off = max_off;
    }
}

static int next_stream(int idx, int dir)
{
    int n = stations_count();
    if (n <= 0) {
        return 0;
    }
    for (int i = 0; i < n; i++) {
        idx += dir;
        if (idx < 0) {
            idx = n - 1;
        }
        if (idx >= n) {
            idx = 0;
        }
        if (stations_is_stream(idx)) {
            return idx;
        }
    }
    return 0;
}

static int ui_sleep_left_min(void);

static void alarm_badge(char *buf, size_t n)
{
    settings_t *s = settings_get();
    buf[0] = 0;
    if (s->alarm_on) {
        if (s->alarm_off_on) {
            snprintf(buf, n, "A %02d:%02d-%02d:%02d", s->alarm_h, s->alarm_m, s->alarm_off_h, s->alarm_off_m);
        } else {
            snprintf(buf, n, "A %02d:%02d", s->alarm_h, s->alarm_m);
        }
    }
    int sm = ui_sleep_left_min();
    if (sm > 0) {  /* sleep timer: minutes left */
        size_t l = strlen(buf);
        if (l) {
            snprintf(buf + l, n - l, " Z%d", sm);
        } else {
            snprintf(buf, n, TR("Сон %d мин", "Sleep %d min"), sm);
        }
    }
}

/* ---- alarm: the volume rises gently (from a fifth of the set level, 15 s) ---- */
#define ALARM_RAMP_MS 15000
static int s_ramp_from;
static int s_ramp_to = -1;  /* -1 = no rise running */
static int s_ramp_last;
static TickType_t s_ramp_t0;

static void alarm_ramp_start(int target)
{
    int from = target / 5;
    if (from < 1) {
        from = 1;
    }
    player_set_volume(from);
    s_ramp_from = from;
    s_ramp_to = target;
    s_ramp_last = player_volume();
    s_ramp_t0 = xTaskGetTickCount();
}

static void alarm_ramp_tick(void)
{
    if (s_ramp_to < 0) {
        return;
    }
    if (player_volume() != s_ramp_last) {
        s_ramp_to = -1;  /* the user turned the knob: theirs from now on */
        return;
    }
    uint32_t el = (uint32_t)((xTaskGetTickCount() - s_ramp_t0) * portTICK_PERIOD_MS);
    int v = s_ramp_to;
    if (el < ALARM_RAMP_MS) {
        v = s_ramp_from + (int)((int64_t)(s_ramp_to - s_ramp_from) * el / ALARM_RAMP_MS);
    }
    if (v != s_ramp_last) {
        player_set_volume(v);
        s_ramp_last = player_volume();
    }
    if (el >= ALARM_RAMP_MS) {
        s_ramp_to = -1;
    }
}

/* the sound off and the screen dark: alarm STOP time and the sleep timer */
static void audio_off_now(void)
{
    if (player_is_playing()) {
        player_stop();
    }
    if (fm_is_on()) {
        fm_stop();
    }
    display_sleep_backlight();
}

/* ---- sleep timer: off after N minutes, the last 30 s fade out ---- */
#define SLEEP_FADE_MS 30000
static const int k_sleep_min[] = {0, 15, 30, 60, 90, 120};
#define SLEEP_STEPS ((int)(sizeof(k_sleep_min) / sizeof(k_sleep_min[0])))
static volatile TickType_t s_sleep_end;  /* 0 = off */
static volatile int s_sleep_step;        /* index into k_sleep_min the user picked */
static int s_sleep_shown = -1;           /* minutes left on screen */
static int s_sleep_faded;                /* the fade has touched the output */

static void sleep_fade_reset(void)
{
    if (s_sleep_faded) {
        player_set_master_fade(1.0f);
        if (fm_is_on()) {
            fm_set_volume(player_volume());
        }
        s_sleep_faded = 0;
    }
}

int ui_sleep_left_s(void)
{
    TickType_t end = s_sleep_end;
    if (!end) {
        return 0;
    }
    int32_t left = (int32_t)(end - xTaskGetTickCount());
    if (left <= 0) {
        return 0;
    }
    return (int)(((int64_t)left * portTICK_PERIOD_MS + 999) / 1000);
}

static int ui_sleep_left_min(void)
{
    return (ui_sleep_left_s() + 59) / 60;
}

void ui_sleep_set(int minutes)
{
    if (minutes <= 0) {
        s_sleep_end = 0;
        s_sleep_step = 0;
        sleep_fade_reset();
    } else {
        if (minutes > 720) {
            minutes = 720;
        }
        TickType_t end = xTaskGetTickCount() + pdMS_TO_TICKS((uint32_t)minutes * 60000u);
        s_sleep_end = end ? end : 1;
        sleep_fade_reset();
        int step = 0;
        for (int i = 0; i < SLEEP_STEPS; i++) {
            if (k_sleep_min[i] <= minutes) {
                step = i;
            }
        }
        s_sleep_step = step;
    }
    s_sleep_shown = -1;
    ESP_LOGI(TAG, "sleep timer %d min", minutes > 0 ? minutes : 0);
    ui_redraw();
}

/* the menu cell: off -> 15 -> 30 -> 60 -> 90 -> 120 -> off */
static void sleep_cycle(void)
{
    int step = s_sleep_end ? (s_sleep_step + 1) % SLEEP_STEPS : 1;
    ui_sleep_set(k_sleep_min[step]);
}

static void ui_sleep_tick(void)
{
    if (!s_sleep_end) {
        return;
    }
    int32_t left = (int32_t)(s_sleep_end - xTaskGetTickCount()) * (int32_t)portTICK_PERIOD_MS;
    if (left <= 0) {
        ESP_LOGI(TAG, "sleep timer: off");
        s_sleep_end = 0;
        s_sleep_step = 0;
        audio_off_now();
        sleep_fade_reset();
        s_sleep_shown = -1;
        s_need_draw = 1;
        return;
    }
    if (left < SLEEP_FADE_MS) {
        float f = (float)left / (float)SLEEP_FADE_MS;
        f *= f;
        player_set_master_fade(f);
        if (fm_is_on()) {
            fm_set_volume((int)((float)player_volume() * f));
        }
        s_sleep_faded = 1;
    }
    int m = (left + 59999) / 60000;
    if (m != s_sleep_shown) {
        s_sleep_shown = m;
        if (s_mode == UI_MAIN || s_mode == UI_MENU) {
            s_need_draw = 1;
        }
    }
}

static void alarm_fire(void)
{
    settings_t *s = settings_get();
    s_saver = 0;
    s_last_action = xTaskGetTickCount();  // else the screensaver returned in the same loop
    enter_mode(UI_MAIN);
    display_wake_backlight();
    alarm_ramp_start(s->alarm_vol);
    int st = s->alarm_st;
    if (st < 0 || st >= stations_count() || !stations_is_stream(st)) {
        st = stations_boot_index();
    }
    player_play_alarm(st);
}

static void ui_chime_tick(void)
{
    settings_t *s = settings_get();
    if (!s->hour_chime || !clock_synced()) {
        return;
    }
    int key = clock_day_minute_key();
    if (key < 0) {
        return;
    }
    int minute = key % 60;
    int hour = (key / 60) % 24;
    int from = s->chime_from;
    int to = s->chime_to;
    bool in_range = (from <= to) ? (hour >= from && hour <= to)  /* e.g. 7..21 */
                                 : (hour >= from || hour <= to); /* e.g. 22..6 over midnight */
    if (minute > 2 || !in_range) {
        return;
    }
    int hour_key = key / 60;
    if (hour_key == s_last_chime_key || hour_key == s_chime_miss_key) {
        return;  // played, or already known to be missing this hour
    }
    if (!player_play_hour_chime(hour)) {
        if (s_chime_miss_key != hour_key) {
            ESP_LOGI(TAG, "hourly chime: no file for %02d:00", hour);
            s_chime_miss_key = hour_key;
        }
        return;
    }
    s_last_chime_key = hour_key;
}

void ui_alarm_tick(void)
{
    settings_t *s = settings_get();
    if (!s->alarm_on || !clock_synced()) {
        return;
    }
    int key = clock_day_minute_key();
    if (key < 0 || key == s_last_alarm_key) {
        return;
    }
    int minute = key % 1440;  // same sample as key (a 2nd time() call could be a minute later)
    int on_hit = (minute == s->alarm_h * 60 + s->alarm_m);
    int off_hit = s->alarm_off_on && (minute == s->alarm_off_h * 60 + s->alarm_off_m);
    int bit = clock_wday_bit();
    if (on_hit && s->alarm_days != 0 && bit >= 0 && (s->alarm_days & (1 << bit)) == 0) {
        on_hit = 0;  // the day mask applies to the start only; STOP may be after midnight
    }
    if (!on_hit && !off_hit) {
        return;
    }
    s_last_alarm_key = key;
    if (on_hit) {
        alarm_fire();
    } else {
        audio_off_now();
    }
    if (s->alarm_days == 0 && (!on_hit || !s->alarm_off_on)) {
        s->alarm_on = false;
        settings_save_alarm();
    }
}

static const char *main_headline(void)
{
    switch (player_source()) {
    case SRC_BT:
        return "Bluetooth";
    case SRC_FM:
        return "FM";
    case SRC_SD:
        if (s_enc_aux == 1 && s_sd_sel >= 0) {
            return sd_file_title(s_sd_sel);
        }
        return "SD-USB";
    case SRC_DLNA:
        if (s_enc_aux == 1) {
            return dlna_row_name(dlna_item_index());
        }
        return "DLNA";
    case SRC_YANDEX:
        return TR("Яндекс Музыка", "Yandex Music");
    case SRC_AUDIUS:
        return "Audius";
    case SRC_JAMENDO:
        return "Jamendo";
    default:
        return stations_name(stations_current());
    }
}

/* FM plays and the web setting "VU meter in FM mode" is off */
static int ui_fm_vu_off(void)
{
    return !settings_get()->fm_vu && player_source() == SRC_FM && fm_is_on();
}

static void main_track_raw(char *buf, size_t n)
{
    buf[0] = 0;
    if (!settings_get()->scroll_track || n == 0) {
        return;
    }
    switch (player_source()) {
    case SRC_BT:
        if (bt_artist()[0] && bt_title()[0]) {
            snprintf(buf, n, "%s - %s", bt_artist(), bt_title());
        } else if (bt_title()[0]) {
            strlcpy(buf, bt_title(), n);
        }
        break;
    case SRC_FM: {
        char freq[16];
        fm_freq_text(freq, sizeof(freq));
        const char *rds = fm_rds();
        if (rds && rds[0]) {
            snprintf(buf, n, "%s  %s", freq, rds);
        } else {
            strlcpy(buf, freq, n);
        }
        break;
    }
    case SRC_SD: {
        int sd = sd_playing_index();
        if (sd >= 0) {
            strlcpy(buf, sd_file_title(sd), n);
        }
        break;
    }
    case SRC_DLNA: {
        const char *title = player_title();
        const char *artist = player_artist();
        if (artist && artist[0] && title && title[0]) {
            snprintf(buf, n, "%s - %s", artist, title);
        } else if (title && title[0]) {
            strlcpy(buf, title, n);
        } else {
            strlcpy(buf, dlna_row_name(dlna_item_index()), n);
        }
        break;
    }
    default: {
        const char *title = player_title();
        const char *artist = player_artist();
        if (artist && artist[0] && title && title[0]) {
            snprintf(buf, n, "%s - %s", artist, title);
        } else if (title && title[0]) {
            strlcpy(buf, title, n);
        }
        break;
    }
    }
}

/* main screen progress bar under the SD-USB / DLNA / BT heading: permille, -1 hides
 * it (internet radio, FM, or the heading shows a browse pick instead of the source) */
static int main_track_progress(void)
{
    if (s_enc_aux == 1) {
        return -1;
    }
    switch (player_source()) {
    case SRC_BT: {
        int pos = 0, dur = 0;
        bt_track_pos(&pos, &dur);
        return dur > 0 ? (int)((int64_t)pos * 1000 / dur) : 0;
    }
    case SRC_SD:
    case SRC_DLNA:
    case SRC_YANDEX:
    case SRC_AUDIUS:
    case SRC_JAMENDO: {
        int pos = 0, dur = 0, pm = -1;
        if (!player_track_pos(&pos, &dur, &pm)) {
            return 0;
        }
        if (dur > 0) {
            return (int)((int64_t)pos * 1000 / dur);
        }
        return pm > 0 ? pm : 0;
    }
    default:
        return -1;
    }
}

static void main_track(char *buf, size_t n)
{
    main_track_raw(buf, n);
    if (n) {
        display_utf8_trim_tail(buf);  // snprintf/strlcpy into the fixed buffer may cut a char
    }
}

static void draw_main(void)
{
    char ip[24] = {0};
    char tbuf[16];
    char dbuf[16];
    char wday[24];
    char alarm[28];
    char track[160] = {0};
    wifi_sta_ip(ip, sizeof(ip));
    clock_format_hm(tbuf, sizeof(tbuf));
    clock_format_date(dbuf, sizeof(dbuf));
    clock_format_weekday_short(wday, sizeof(wday));
    alarm_badge(alarm, sizeof(alarm));
    int idx = stations_current();
    weather_data_t wx = {0};
    weather_snapshot(&wx);
    static int last_logo_idx = -1;
    if (idx != last_logo_idx) {
        last_logo_idx = idx;
        logo_request();
    }
    main_track(track, sizeof(track));
    char media[32];
    ui_media_label(media, sizeof(media), 1);
    display_main_info_t info = {
        .idx = idx,
        .count = stations_count(),
        .volume = player_volume(),
        .playing = player_is_playing(),
        .name = main_headline(),
        .ip = ip,
        .time = tbuf,
        .date = dbuf,
        .weekday = wday,
        .alarm = alarm,
        /* station logo only for internet radio: not over FM / BT / SD-USB / DLNA */
        .logo_pix = (player_source() == SRC_STREAM && !fm_is_on() && !bt_playing()) ? logo_pixels() : NULL,
        .ya_logo = player_source() == SRC_YANDEX ? 1 : player_source() == SRC_AUDIUS ? 2 : player_source() == SRC_JAMENDO ? 3 : 0,
        .weather_fetched = wx.fetched,
        .weather_code = wx.code,
        .weather_temp = wx.temp,
        .weather_text = weather_ticker_enabled() ? wx.text : "",
        .track = track,
        .codec = player_codec(),
        .media = media,
        .buffer_percent = player_buffer_percent(),
        .show_buffer = player_is_playing() && player_source() != SRC_FM && player_source() != SRC_BT,
        .wifi_ok = ip[0] != 0,
        .wifi_rssi = wifi_sta_rssi(),
        .browse = (s_enc_aux == 1),
    };
    player_vu_take(&info.vu_left, &info.vu_right);
    display_set_track_progress(main_track_progress());
    display_draw_main(&info);
}

static void draw_list(void)
{
    display_list_info_t info = {
        .count = stations_count(),
        .current = s_list_sel,
        .offset = s_list_off,
        .pwr_on = player_source_is_on(SRC_STREAM) ? 1 : 0,
        .is_stream = stations_is_stream,
        .name = stations_name,
    };
    display_draw_list(&info);
}

static void draw_sd(void)
{
    if (s_setup_ap) {
        ap_apply_draw();
    }
    display_sd_info_t info = {
        .count = sd_file_count(),
        .current = s_sd_sel,
        .offset = s_sd_off,
        .pwr_on = player_source_is_on(SRC_SD) ? 1 : 0,
        .heading = sd_browse_title(),
        .empty1 = TR("Папок нет", "No folders"),
        .empty2 = TR("Корень карты пуст", "Card root is empty"),
        .name = sd_file_title,
    };
    display_draw_sd(&info);
}

static void draw_bt(void)
{
    if (s_setup_ap) {
        ap_apply_draw();
    }
    char track[160] = {0};
    if (bt_artist()[0] && bt_title()[0]) {
        snprintf(track, sizeof(track), "%s - %s", bt_artist(), bt_title());
    } else if (bt_title()[0]) {
        strlcpy(track, bt_title(), sizeof(track));
    }
    display_bt_info_t info = {
        .pwr_on = bt_is_on() ? 1 : 0,
        .bt_on = bt_is_on() ? 1 : 0,
        .connected = bt_connected() ? 1 : 0,
        .status = bt_status_text(),
        .phone = bt_phone(),
        .track = track,
    };
    display_draw_bt(&info);
}

/* the cursor's way over the buttons, top to bottom as drawn */
static const uint8_t k_svc_btn[] = {YA_BTN_PWR,  YA_BTN_PREV, YA_BTN_PLAY, YA_BTN_STOP,
                                    YA_BTN_NEXT, YA_BTN_HOME, YA_BTN_WAVE, YA_BTN_LIST, YA_BTN_MENU};
#define SVC_BTN_N    ((int)sizeof(k_svc_btn))
#define SVC_SEL_PLAY 2

static int svc_focus(void)
{
    return s_enc_aux == ENC_AUX_BTN ? k_svc_btn[s_svc_sel] : 0;
}

static bool ya_list_open(void)
{
    return s_ya_list && s_mode == UI_YA && !s_setup_ap;
}

static void ya_list_move(int step, bool wrap)
{
    int n = ya_list_count();
    if (n <= 0) {
        s_ya_sel = 0;
        return;
    }
    s_ya_sel += step;
    if (s_ya_sel < 0) {
        s_ya_sel = wrap ? n - 1 : 0;
    } else if (s_ya_sel >= n) {
        s_ya_sel = wrap ? 0 : n - 1;
    }
}

static void ya_list_page(int dir)
{
    int first = (s_ya_sel / YA_LIST_ROWS + dir) * YA_LIST_ROWS;
    if (first >= 0 && first < ya_list_count()) {
        s_ya_sel = first;
    }
}

static void ya_list_show(void)
{
    s_enc_aux = 0;
    s_ya_list = 1;
    s_ya_cur = ya_list_index();
    s_ya_sel = s_ya_cur;
    ya_list_move(0, false);
}

static void ya_list_play(int idx)
{
    if (idx >= 0 && idx < ya_list_count()) {
        ya_play_at(idx);
        s_ya_list = 0; /* back to the player */
    }
}

static void draw_ya_list(void)
{
    int cur = ya_list_index();
    if (cur != s_ya_cur) { /* the next track: the cursor goes along unless it was moved away */
        if (s_ya_sel == s_ya_cur) {
            s_ya_sel = cur;
        }
        s_ya_cur = cur;
    }
    ya_list_move(0, false);
    display_ya_list_t info = {
        .pwr_on = player_source() == SRC_YANDEX && (player_is_playing() || player_is_paused()),
        .count = ya_list_count(),
        .current = cur,
        .cursor = s_ya_sel,
        .row = ya_list_row,
    };
    display_draw_ya_list(&info);
}

static void draw_ya(void)
{
    if (ya_list_open()) {
        draw_ya_list();
        return;
    }
    int pos = 0, dur = 0, pm = -1;
    int progress = -1;
    if (player_source() == SRC_YANDEX && player_track_pos(&pos, &dur, &pm)) {
        progress = dur > 0 ? (int)((int64_t)pos * 1000 / dur) : (pm >= 0 ? pm : -1);
    }
    display_ya_info_t info = {
        .pwr_on = player_source() == SRC_YANDEX && (player_is_playing() || player_is_paused()),
        .playing = ya_playing(),
        .progress = progress,
        .status = ya_status_text(),
        .artist = player_source() == SRC_YANDEX ? player_artist() : "",
        .title = player_source() == SRC_YANDEX ? player_title() : "",
        .cover = logo_cover_pixels(),
        .cover_side = logo_cover_side(),
        .volume = player_volume(),
        .focus = svc_focus(),
        .list_btn = !s_setup_ap,
    };
    display_draw_ya(&info);
}

static void draw_au(void)
{
    int pos = 0, dur = 0, pm = -1;
    int progress = -1;
    const bool mine = player_source() == SRC_AUDIUS;
    if (mine && player_track_pos(&pos, &dur, &pm)) {
        progress = dur > 0 ? (int)((int64_t)pos * 1000 / dur) : (pm >= 0 ? pm : -1);
    }
    display_ya_info_t info = {
        .pwr_on = mine && (player_is_playing() || player_is_paused()),
        .playing = au_playing(),
        .progress = progress,
        .status = au_status_text(),
        .artist = mine ? player_artist() : "",
        .title = mine ? player_title() : "",
        .cover = mine ? logo_cover_pixels() : NULL,
        .cover_side = logo_cover_side(),
        .volume = player_volume(),
        .focus = svc_focus(),
        .service = 1,
        .wave_label = au_mode_label(),
    };
    display_draw_ya(&info);
}

static void draw_ja(void)
{
    int pos = 0, dur = 0, pm = -1;
    int progress = -1;
    const bool mine = player_source() == SRC_JAMENDO;
    if (mine && player_track_pos(&pos, &dur, &pm)) {
        progress = dur > 0 ? (int)((int64_t)pos * 1000 / dur) : (pm >= 0 ? pm : -1);
    }
    display_ya_info_t info = {
        .pwr_on = mine && (player_is_playing() || player_is_paused()),
        .playing = ja_playing(),
        .progress = progress,
        .status = ja_status_text(),
        .artist = mine ? player_artist() : "",
        .title = mine ? player_title() : "",
        .cover = mine ? logo_cover_pixels() : NULL,
        .cover_side = logo_cover_side(),
        .volume = player_volume(),
        .focus = svc_focus(),
        .service = 2,
        .wave_label = ja_mode_label(),
    };
    display_draw_ya(&info);
}

static void draw_fm(void)
{
    if (s_setup_ap) {
        ap_apply_draw();
    }
    char freq[16];
    fm_freq_text(freq, sizeof(freq));
    const char *fav = "";
    if (fm_fav_count() > 0) {
        fav = fm_fav_name(fm_fav_index());
    }
    display_fm_info_t info = {
        .pwr_on = fm_is_on() ? 1 : 0,
        .present = fm_present() ? 1 : 0,
        .fm_on = fm_is_on() ? 1 : 0,
        .scanning = fm_scanning() ? 1 : 0,
        .scan_count = fm_scan_count(),
        .stereo = fm_stereo() ? 1 : 0,
        .rssi = fm_rssi(),
        .volume = player_volume(),
        .fav_index = fm_fav_index(),
        .fav_count = fm_fav_count(),
        .freq = freq,
        .rds = fm_rds(),
        .fav_name = fav,
        .browse = (s_enc_aux == 2),
        .wifi_off = fm_wifi_off_enabled() ? 1 : 0,
    };
    display_draw_fm(&info);
}

static void draw_dlna(void)
{
    display_dlna_info_t info = {
        .pwr_on = player_source_is_on(SRC_DLNA) ? 1 : 0,
        .searching = dlna_searching() ? 1 : 0,
        .on_servers = dlna_on_servers() ? 1 : 0,
        .count = dlna_list_count(),
        .current = dlna_item_index(),
        .offset = dlna_scroll(),
        .status = dlna_status(),
        .name = dlna_row_name,
        .folder = dlna_row_folder,
        .playing = dlna_row_playing,
    };
    display_draw_dlna(&info);
}

/* Ask for the matching clip even when the weather tab is closed, so it
 * decodes in the background from boot instead of when the tab is opened. */
static void weather_clip_arm(void)
{
    weather_data_t wx = {0};
    struct tm ti;
    int night = 0;

    if (!weather_snapshot(&wx) || !wx.fetched) {
        return;
    }
    if (clock_get_local(&ti) && (ti.tm_hour < 7 || ti.tm_hour >= 21)) {
        night = 1;
    }
    (void)display_weather_clip_begin(1, wx.code, wx.temp, wx.wind, night);
}

static void draw_weather(int buttons)
{
    weather_data_t wx = {0};
    weather_snapshot(&wx);
    display_weather_info_t info = {
        .pwr_on = player_is_playing(),
        .fetched = wx.fetched,
        .fetching = wx.fetching,
        .temp = wx.temp,
        .feels = wx.feels,
        .humidity = wx.humidity,
        .wind = wx.wind,
        .wind_deg = wx.wind_deg,
        .code = wx.code,
        .night = 0,
        .city = wx.city,
        .desc = wx.desc,
        .advice = wx.advice,
        .day_n = wx.day_n,
        .day_code = wx.day_code,
        .day_tmax = wx.day_tmax,
        .day_tmin = wx.day_tmin,
        .buttons = buttons,
    };
    struct tm ti;
    if (clock_get_local(&ti) && (ti.tm_hour < 7 || ti.tm_hour >= 21)) {
        info.night = 1;
    }
    display_draw_weather(&info);
}

static void draw_clock(void)
{
    settings_t *s = settings_get();
    char now[16];
    clock_format_time(now, sizeof(now));
    display_clock_info_t info = {
        .enabled = s->alarm_on,
        .hour = s->alarm_h,
        .minute = s->alarm_m,
        .volume = s->alarm_vol,
        .station = s->alarm_st,
        .days = s->alarm_days,
        .off_enabled = s->alarm_off_on,
        .off_hour = s->alarm_off_h,
        .off_minute = s->alarm_off_m,
        .field = (s_clock_field <= CF_STOP_M) ? s_clock_field :
                 (s_clock_field <= CF_DAY6) ? 6 :
                 (s_clock_field <= CF_TEST) ? s_clock_field - CF_STATION + 7 : -1,
        .day_cursor = (s_clock_field >= CF_DAY0 && s_clock_field <= CF_DAY6) ? s_clock_field - CF_DAY0
                                                                           : s_day_cursor,
        .edit = s_clock_edit,
        .station_name = stations_name(s->alarm_st),
        .now = now,
    };
    display_set_nav_focus(s_clock_field >= CF_HOME ? s_clock_field - CF_HOME + 1 : 0);
    display_draw_clock(&info);
    display_set_nav_focus(0);
}

static void draw_search(void)
{
    display_search_info_t info = {
        .count = rb_result_count(),
        .selected = s_rb_sel,
        .category = rb_category(),
        .category_count = rb_category_count(),
        .offset = rb_offset(),
        .busy = rb_busy(),
        .has_more = rb_has_more(),
        .marked = rb_marked_count(),
        .category_name = rb_category_name((s_search_edit && s_search_field == 0) ? s_search_cat : rb_category()),
        .status = rb_status(),
        .name = rb_result_name,
        .is_marked = rb_result_marked,
        .field = s_search_field,
        .edit = s_search_edit,
    };
    display_set_nav_focus(s_search_field >= SF_HOME ? s_search_field - SF_HOME + 1 : 0);
    display_draw_search(&info);
    display_set_nav_focus(0);
}

/* Tabs menu: the tabs, then the switch cells (MENU_LOUD, MENU_SLEEP), then HOME
 * (= MENU_N, touch only). */
#define MENU_LOUD TAB_N
#define MENU_SLEEP (TAB_N + 1)
#define MENU_N (TAB_N + 2)

/* the longest label that fits the cell: full word + state, short + state, short only */
static const char *menu_loud_label(char *buf, size_t n)
{
    int bw = 0, bh = 0;
    display_menu_cell(MENU_LOUD, MENU_N, NULL, NULL, &bw, &bh);
    const int on = player_loudness();
    const char *st = on ? TR("вкл", "on") : TR("выкл", "off");
    const char *full = TR("Тонкомпенсация", "Loudness");
    const char *brief = TR("Тонкомп.", "Loudness");
    if (bh >= 34) {
        const char *w = display_utf8_width_ex(full, 1) <= bw - 6 ? full : brief;
        snprintf(buf, n, "%s\n%s", w, st);
        return buf;
    }
    snprintf(buf, n, "%s: %s", brief, st);
    if (display_utf8_width_ex(buf, 1) <= bw - 6) {
        return buf;
    }
    return brief;  /* state still shows as the green tint */
}

static void menu_loud_toggle(void)
{
    settings_t *st = settings_get();
    st->loudness = !player_loudness();
    player_set_loudness(st->loudness);
    settings_save_async();  /* UI stack is in PSRAM: no flash write from here */
    ESP_LOGI(TAG, "loudness %s", st->loudness ? "on" : "off");
}

/* sleep timer cell: "Sleep timer" + "off" / "25 min" */
static const char *menu_sleep_label(char *buf, size_t n)
{
    int bw = 0, bh = 0;
    display_menu_cell(MENU_SLEEP, MENU_N, NULL, NULL, &bw, &bh);
    char st[24];
    int m = ui_sleep_left_min();
    if (m > 0) {
        snprintf(st, sizeof(st), TR("%d мин", "%d min"), m);
    } else {
        strlcpy(st, TR("выкл", "off"), sizeof(st));
    }
    const char *full = TR("Таймер сна", "Sleep timer");
    const char *brief = TR("Сон", "Sleep");
    if (bh >= 34) {
        const char *w = display_utf8_width_ex(full, 1) <= bw - 6 ? full : brief;
        snprintf(buf, n, "%s\n%s", w, st);
        return buf;
    }
    snprintf(buf, n, "%s: %s", brief, st);
    return buf;
}

static signed char tab_icon(ui_mode_t m)
{
    switch (m) {
    case UI_MAIN: return DISP_ICON_PLAYER;
    case UI_LIST: return DISP_ICON_RADIO;
    case UI_SD: return DISP_ICON_SD;
    case UI_DLNA: return DISP_ICON_DLNA;
    case UI_FM: return DISP_ICON_FM;
    case UI_BT: return DISP_ICON_BT;
    case UI_YA: return DISP_ICON_YANDEX;
    case UI_AU: return DISP_ICON_AUDIUS;
    case UI_JA: return DISP_ICON_JAMENDO;
    case UI_CLOCK: return DISP_ICON_CLOCK;
    case UI_WEATHER: return DISP_ICON_WEATHER;
    case UI_SEARCH: return DISP_ICON_SEARCH;
    default: return DISP_ICON_NONE;
    }
}

static void draw_menu(void)
{
    const char *lab[TAB_ALL_N + 2];
    signed char icon[TAB_ALL_N + 2];
    char loud[64];
    char sleep[64];
    int n = TAB_N;
    for (int i = 0; i < n; i++) {
        lab[i] = k_tab_lab[i];
        icon[i] = tab_icon(k_tabs[i]);
    }
    icon[MENU_LOUD] = DISP_ICON_NONE;  /* switches keep their text: it shows the state */
    icon[MENU_SLEEP] = DISP_ICON_NONE;
    lab[MENU_LOUD] = menu_loud_label(loud, sizeof(loud));
    lab[MENU_SLEEP] = menu_sleep_label(sleep, sizeof(sleep));
    display_set_nav_focus(s_menu_sel == MENU_N ? 1 : 0);  /* HOME focused with the knob */
    int lit = (player_loudness() ? 1 << MENU_LOUD : 0) | (s_sleep_end ? 1 << MENU_SLEEP : 0);
    display_draw_menu_icons(lab, icon, MENU_N, s_menu_sel, lit);
    display_set_nav_focus(0);
}

/* "Artist - Title" from a file name; a track number in front ("01. ", "01 - ") is dropped */
static void split_name(const char *s, char *artist, char *title, size_t n)
{
    size_t d = strspn(s, "0123456789");
    size_t g = d ? strspn(s + d, " .-_") : 0;
    if (d && d <= 3 && g && strpbrk(s + d, ".-_") && strpbrk(s + d, ".-_") < s + d + g) {
        s += d + g;
    }
    const char *sep = strstr(s, " - ");
    if (!sep) {
        return;
    }
    size_t len = (size_t)(sep - s);
    strlcpy(artist, s, len + 1 < n ? len + 1 : n);
    strlcpy(title, sep + 3, n);
    char *dot = strrchr(title, '.');
    if (dot && dot != title && strlen(dot) <= 5 && !strchr(dot, ' ')) {
        *dot = 0;  /* .mp3, .flac */
    }
}

/* tell the cover search which song plays (from 15 s before the screensaver starts) */
static void saver_art_tick(void)
{
    static TickType_t last;
    TickType_t now = xTaskGetTickCount();
    if (last && now - last < pdMS_TO_TICKS(200)) {
        return;
    }
    last = now;
    char artist[96] = {0};
    char title[96] = {0};
    play_source_t src = player_source();
    if (!settings_get()->saver_cover || src == SRC_FM) {
        /* no song */
    } else if (src == SRC_BT) {
        strlcpy(artist, bt_artist(), sizeof(artist));
        strlcpy(title, bt_title(), sizeof(title));
    } else if (player_is_playing() || player_is_paused()) {
        strlcpy(artist, player_artist(), sizeof(artist));
        strlcpy(title, player_title(), sizeof(title));
        if (src == SRC_SD && (!artist[0] || !title[0])) {
            split_name(sd_file_title(sd_playing_index()), artist, title, sizeof(title));
        }
    }
    logo_art_track(artist, title);
}

static void draw_saver(void)
{
    TickType_t now = xTaskGetTickCount();
    TickType_t dur = saver_page_ticks(s_saver_page);
    if (s_saver_at == 0) {
        s_saver_at = now;
    }
    if (s_saver_page && settings_get()->saver_wx_s <= 0) {
        s_saver_page = 0;  /* weather page switched off while it was showing */
    }
    if (now - s_saver_at >= dur) {
        s_saver_page = s_saver_page ? 0 : 1;
        s_saver_at = now;
    }
    if (s_saver_page) {
        draw_weather(0);
    } else {
        char tbuf[16];
        char wday[32];
        char date[24];
        clock_format_time(tbuf, sizeof(tbuf));
        clock_format_weekday(wday, sizeof(wday));
        clock_format_date(date, sizeof(date));
        display_draw_saver_clock(settings_get()->saver_cover ? logo_art_pixels() : NULL, tbuf, wday, date);
    }
}

void ui_redraw(void)
{
    s_need_draw = 1;
}

static void draw_setup_ap(void)
{
    ap_apply_draw();
    display_setup_ap_info_t info = {
        .present = fm_present() ? 1 : 0,
        .fm_on = fm_is_on() ? 1 : 0,
        .browse = 0,
        .volume = player_volume(),
        .pick = s_setup_pick,
        .hide = (pick_avail(0) ? 0 : 1) | (pick_avail(1) ? 0 : 2) | (pick_avail(2) ? 0 : 4),
        .freq = "",
        .rds = "",
        .ap_status = wifi_setup_status(),
    };
    display_draw_setup_ap(&info);
}

/* ---- Settings tile (setup AP): join a WiFi network, touch calibration ---- */
#define WF_MAX 30
enum { WF_OFF = 0, WF_LIST, WF_KBD, WF_SAVED, WF_MENU, WF_CONN, WF_FAIL };
static wifi_scan_item_t s_wf_items[WF_MAX];
static volatile int s_wf_n;
static volatile int s_wf_scanning;
static int s_wf_page;
static int s_wf_sel;
static char s_wf_pass[65];
static int s_wf_show;
static int s_kb_layer;  /* 0 letters, 1 digits/symbols, 2 more symbols */
static int s_kb_shift;  /* letters: 0 small, 1 capital; stays until switched back */
static int s_wf_foc;    /* knob focus on the current settings screen */
static int s_wf_enc;    /* 1 = the knob was used: draw the focus frame */
static char s_wf_why[64];
static void (*s_touch_cal)(void);
static bool (*s_touch_cal_done)(void);

void ui_set_touch_cal(void (*start)(void), bool (*calibrated)(void))
{
    s_touch_cal = start;
    s_touch_cal_done = calibrated;
}

enum { KB_SHIFT = 1, KB_DEL, KB_LAYER, KB_OK };
typedef struct {
    int x, y, w, h, code;
    char lab[16];  /* UTF-8: Cyrillic labels take 2 bytes per letter */
} kb_key_t;

#define KB_RAISE 40  /* keyboard sits this many px above the lower half of the screen */

static int wf_small(void) { return display_height() <= 240; }
static int wf_bar_h(void) { return wf_small() ? 30 : 38; }
static int wf_row_h(void) { return wf_small() ? 30 : 36; }
static int wf_rows(void) { return (display_height() - 2 * wf_bar_h() - 8) / wf_row_h(); }
static int wf_field_h(void) { return wf_small() ? 30 : 38; }
static int kb_row_h(void) { return (display_height() - (display_height() / 2 + 2) - 2) / 4; }
static int kb_top(void) { return display_height() / 2 + 2 - KB_RAISE; }

static int in_rect(int x, int y, int rx, int ry, int rw, int rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

static void fit_text(char *s, int max_w)
{
    while (s[0] && display_utf8_width(s) > max_w) {
        int n = strlen(s);
        do {
            n--;
        } while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80);
        s[n] = 0;
    }
}

static void wf_scan_task(void *arg)
{
    (void)arg;
    int n = wifi_scan_networks(s_wf_items, WF_MAX);
    s_wf_n = n;
    s_wf_page = 0;
    s_wf_scanning = 0;
    s_need_draw = 1;
    vTaskDelete(NULL);
}

static void wf_scan(void)
{
    if (s_wf_scanning) {
        return;
    }
    s_wf_scanning = 1;
    if (xTaskCreate(wf_scan_task, "wfscan", 4096, NULL, 4, NULL) != pdPASS) {
        s_wf_scanning = 0;
        s_wf_n = -1;
    }
}

static void wf_menu_open(void)
{
    s_wf = WF_MENU;
    s_wf_foc = 1;
}

static void wf_open(void)
{
    s_wf = WF_LIST;
    s_wf_foc = 1;
    s_wf_n = 0;
    s_wf_page = 0;
    wf_scan();
}

static void wf_cal_start(void)
{
    if (!s_touch_cal) {
        return;
    }
    s_wf_foc = 2;
    s_touch_cal();  /* the touch task draws the crosses, the UI pauses meanwhile */
}

static void wf_reboot_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(1500));
    esp_restart();
}

static void wf_fail(const char *why)
{
    strlcpy(s_wf_why, why, sizeof(s_wf_why));
    s_wf = WF_FAIL;
    s_wf_foc = 0;
    s_need_draw = 1;
}

/* save the network and reboot into normal (station) mode */
static void wf_save(void)
{
    esp_err_t err = wifi_sta_save(s_wf_items[s_wf_sel].ssid, s_wf_pass);
    ESP_LOGW(TAG, "wifi saved '%s': %s", s_wf_items[s_wf_sel].ssid, esp_err_to_name(err));
    if (err != ESP_OK) {
        char m[64];
        snprintf(m, sizeof(m), "NVS: %s", esp_err_to_name(err));
        wf_fail(m);
        return;
    }
    s_wf = WF_SAVED;
    s_need_draw = 1;
    if (xTaskCreate(wf_reboot_task, "wfboot", 2048, NULL, 3, NULL) != pdPASS) {
        esp_restart();
    }
}

/* Test the password first (the AP stays up): a wrong one used to be saved, the radio
 * rebooted, did not get on the network and came back to the setup AP. */
static void wf_conn_task(void *arg)
{
    (void)arg;
    char why[64] = {0};
    esp_err_t err = wifi_sta_try(s_wf_items[s_wf_sel].ssid, s_wf_pass, 20000, why, sizeof(why));
    if (err == ESP_OK) {
        wf_save();
    } else {
        wf_fail(why[0] ? why : esp_err_to_name(err));
    }
    vTaskDelete(NULL);
}

static void wf_connect(void)
{
    int len = strlen(s_wf_pass);
    if (s_wf_items[s_wf_sel].secure && len < 8) {
        wf_fail(TR("Пароль: минимум 8 символов", "Password: at least 8 characters"));
        return;
    }
    s_wf = WF_CONN;
    s_wf_why[0] = 0;
    if (xTaskCreate(wf_conn_task, "wfconn", 4096, NULL, 4, NULL) != pdPASS) {
        wf_fail(TR("Нет памяти для задачи", "No memory for the task"));
    }
}

static void kb_add(kb_key_t *k, int *n, int x, int y, int w, int h, int code, const char *lab)
{
    kb_key_t *p = &k[(*n)++];
    p->x = x;
    p->y = y;
    p->w = w;
    p->h = h;
    p->code = code;
    strlcpy(p->lab, lab, sizeof(p->lab));
}

static int kb_build(kb_key_t *k)
{
    static const char *const r_let[3] = { "qwertyuiop", "asdfghjkl", "zxcvbnm" };
    static const char *const r_s1[3] = { "1234567890", "-/:;()$&@\"", ".,?!'" };
    static const char *const r_s2[3] = { "[]{}#%^*+=", "_\\|~<>`", ".,?!'" };
    const char *const *r = s_kb_layer == 0 ? r_let : (s_kb_layer == 1 ? r_s1 : r_s2);
    int W = display_width();
    int top = kb_top();
    int rh = kb_row_h();
    int hu = W / 20;
    int n = 0;
    for (int row = 0; row < 3; row++) {
        int len = strlen(r[row]);
        int side = (row == 2) ? 3 : 0;
        int x = (W - (2 * len + 2 * side) * hu) / 2;
        int y = top + row * rh;
        if (side) {
            /* letters: case switch (abc = small, ABC = capital) */
            const char *sl = s_kb_layer == 0 ? (s_kb_shift ? "ABC" : "abc") : (s_kb_layer == 1 ? "#+=" : "123");
            kb_add(k, &n, x, y, side * hu, rh, KB_SHIFT, sl);
            x += side * hu;
        }
        for (int i = 0; i < len; i++) {
            char c = r[row][i];
            if (s_kb_layer == 0 && s_kb_shift && c >= 'a' && c <= 'z') {
                c = c - 'a' + 'A';
            }
            char lab[2] = { c, 0 };
            kb_add(k, &n, x, y, 2 * hu, rh, (unsigned char)c, lab);
            x += 2 * hu;
        }
        if (side) {
            kb_add(k, &n, x, y, side * hu, rh, KB_DEL, TR("Удал", "Del"));
        }
    }
    int x = (W - 20 * hu) / 2;
    int y = top + 3 * rh;
    kb_add(k, &n, x, y, 4 * hu, rh, KB_LAYER, s_kb_layer ? "ABC" : "123");
    kb_add(k, &n, x + 4 * hu, y, 12 * hu, rh, ' ', TR("пробел", "space"));
    kb_add(k, &n, x + 16 * hu, y, 4 * hu, rh, KB_OK, "OK");
    return n;
}

/* settings menu tiles: 0 WiFi, 1 touch calibration */
static void wf_menu_rect(int i, int *x, int *y, int *w, int *h)
{
    int W = display_width(), H = display_height();
    int bar = wf_bar_h();
    int gap = wf_small() ? 8 : 12;
    int th = (H - bar - 3 * gap) / 2;
    if (th > 84) {
        th = 84;
    }
    *x = 8;
    *w = W - 16;
    *h = th;
    *y = bar + gap + i * (th + gap);
}

/* failure screen buttons: 0 back, 1 save anyway */
static void wf_fail_rect(int i, int *x, int *y, int *w, int *h)
{
    int W = display_width(), H = display_height();
    *w = (W - 24) / 2;
    *h = wf_small() ? 36 : 44;
    *x = i ? W / 2 + 4 : 8;
    *y = H - *h - (wf_small() ? 10 : 20);
}

/* focus count of the current screen */
static int wf_foc_n(void)
{
    if (s_wf == WF_MENU) {
        return 3;  /* back, WiFi, calibration */
    }
    if (s_wf == WF_LIST) {
        int n = s_wf_scanning ? 0 : s_wf_n;
        return 2 + (n > 0 ? n : 0);  /* back, scan, networks */
    }
    if (s_wf == WF_KBD) {
        kb_key_t k[48];
        return 2 + kb_build(k);  /* back, show, keys */
    }
    if (s_wf == WF_FAIL) {
        return 2;
    }
    return 0;
}

/* rectangle of focus item f on the current screen; 0 = none */
static int wf_foc_rect(int f, int *x, int *y, int *w, int *h)
{
    int W = display_width();
    int bar = wf_bar_h();
    if (s_wf == WF_FAIL) {
        if (f < 0 || f > 1) {
            return 0;
        }
        wf_fail_rect(f, x, y, w, h);
        return 1;
    }
    if (f == 0) {  /* "<" back */
        *x = 4;
        *y = 2;
        *w = 56;
        *h = bar - 4;
        return 1;
    }
    if (s_wf == WF_MENU) {
        if (f > 2) {
            return 0;
        }
        wf_menu_rect(f - 1, x, y, w, h);
        return 1;
    }
    if (s_wf == WF_LIST) {
        if (f == 1) {
            *x = W - 84;
            *y = 2;
            *w = 80;
            *h = bar - 4;
            return 1;
        }
        int idx = f - 2;
        int n = s_wf_scanning ? 0 : s_wf_n;
        int rows = wf_rows();
        if (idx < 0 || idx >= n || idx / rows != s_wf_page) {
            return 0;
        }
        *x = 4;
        *y = bar + 4 + (idx % rows) * wf_row_h();
        *w = W - 8;
        *h = wf_row_h() - 3;
        return 1;
    }
    if (s_wf == WF_KBD) {
        if (f == 1) {
            *x = W - 80;
            *y = bar + 6;
            *w = 76;
            *h = wf_field_h();
            return 1;
        }
        kb_key_t k[48];
        int n = kb_build(k);
        int i = f - 2;
        if (i < 0 || i >= n) {
            return 0;
        }
        *x = k[i].x;
        *y = k[i].y;
        *w = k[i].w;
        *h = k[i].h;
        return 1;
    }
    return 0;
}

static void wf_draw_focus(void)
{
    int x, y, w, h;
    if (!s_wf_enc || !wf_foc_rect(s_wf_foc, &x, &y, &w, &h)) {
        return;
    }
    display_draw_round_rect(x, y, w, h, 6, 0xFFE0);
    display_draw_round_rect(x + 1, y + 1, w - 2, h - 2, 5, 0xFFE0);
}

static void wf_draw_menu(void)
{
    int bar = wf_bar_h();
    display_lock();
    display_fill_bg();
    display_draw_button(4, 2, 56, bar - 4, "<", 0, 1);
    display_draw_utf8(68, bar / 2 + 6, COL_HEADER, TR("Настройки", "Settings"));
    const char *const lab[2] = { TR("Подключиться к WiFi", "Connect to WiFi"),
                                         TR("Калибровка тачскрина", "Touch calibration") };
    for (int i = 0; i < 2; i++) {
        int x, y, w, h;
        wf_menu_rect(i, &x, &y, &w, &h);
        int dis = (i == 1 && !s_touch_cal);
        display_fill_round_rect(x, y, w, h, 10, COL_BG_DARK);
        display_draw_round_rect(x, y, w, h, 10, COL_BTN_BORDER);
        int sc = (display_utf8_width_ex(lab[i], 2) <= w - 16 && h >= 64) ? 2 : 1;
        int ty = y + h / 2 + (sc == 2 ? 4 : 0);
        display_draw_utf8_ex(x + 12, ty, dis ? COL_MUTED : COL_HEADER, lab[i], sc);
        const char *sub;
        if (i == 0) {
            sub = TR("выбор сети и пароль с экрана", "pick a network, type the password");
        } else if (!s_touch_cal) {
            sub = TR("тачскрин не найден", "touchscreen not found");
        } else if (s_touch_cal_done && s_touch_cal_done()) {
            sub = TR("по 4 точкам, сейчас: откалиброван", "4 points, now: calibrated");
        } else {
            sub = TR("по 4 точкам, сейчас: заводская", "4 points, now: factory");
        }
        display_draw_utf8(x + 12, ty + (sc == 2 ? 24 : 20), COL_MUTED, sub);
    }
    wf_draw_focus();
    display_flush();
    display_unlock();
}

static void wf_draw_list(void)
{
    int W = display_width(), H = display_height();
    int bar = wf_bar_h(), rh = wf_row_h(), rows = wf_rows();
    int n = s_wf_scanning ? 0 : s_wf_n;
    int pages = n > 0 ? (n + rows - 1) / rows : 1;
    if (s_wf_page >= pages) {
        s_wf_page = pages - 1;
    }
    display_lock();
    display_fill_bg();
    display_draw_button(4, 2, 56, bar - 4, "<", 0, 1);
    display_draw_utf8(68, bar / 2 + 6, COL_HEADER, TR("Сети WiFi", "WiFi networks"));
    display_draw_button(W - 84, 2, 80, bar - 4, s_wf_scanning ? "..." : TR("Поиск", "Scan"), 0, 1);
    int y0 = bar + 4;
    if (s_wf_scanning) {
        display_draw_utf8(12, y0 + 24, COL_TEXT, TR("Поиск сетей...", "Scanning..."));
    } else if (n <= 0) {
        display_draw_utf8(12, y0 + 24, COL_MUTED, n < 0 ? TR("Ошибка поиска", "Scan failed") : TR("Сети не найдены", "No networks found"));
    }
    for (int i = 0; i < rows; i++) {
        int idx = s_wf_page * rows + i;
        if (idx >= n) {
            break;
        }
        const wifi_scan_item_t *it = &s_wf_items[idx];
        int y = y0 + i * rh;
        int h = rh - 3;
        int cy = y + h / 2;
        display_fill_round_rect(4, y, W - 8, h, 6, COL_BG_DARK);
        char nm[33];
        strlcpy(nm, it->ssid, sizeof(nm));
        fit_text(nm, W - 80);
        display_draw_utf8(12, cy + 5, COL_TEXT, nm);
        int lvl = it->rssi > -55 ? 4 : it->rssi > -67 ? 3 : it->rssi > -75 ? 2 : 1;
        int bx = W - 36;
        for (int b = 0; b < 4; b++) {
            int bh = 4 + b * 3;
            display_fill_rect(bx + b * 6, cy + 7 - bh, 4, bh, b < lvl ? 0x07E0 : 0x4208);
        }
        if (it->secure) {
            int lx = W - 56;
            display_draw_round_rect(lx + 2, cy - 7, 7, 9, 3, 0xFFE0);
            display_fill_rect(lx, cy - 2, 11, 9, 0xFFE0);
        }
    }
    if (pages > 1) {
        int by = H - bar + 2;
        display_draw_button(4, by, 80, bar - 4, "<<", 0, 1);
        display_draw_button(W - 84, by, 80, bar - 4, ">>", 0, 1);
        char pg[24];
        snprintf(pg, sizeof(pg), "%d/%d", s_wf_page + 1, pages);
        display_draw_utf8((W - display_utf8_width(pg)) / 2, by + bar / 2 + 3, COL_MUTED, pg);
    }
    wf_draw_focus();
    display_flush();
    display_unlock();
}

static void wf_draw_kbd(void)
{
    int W = display_width(), H = display_height();
    int bar = wf_bar_h(), fh = wf_field_h();
    int fy = bar + 6, fw = W - 8 - 80;
    display_lock();
    display_fill_bg();
    display_draw_button(4, 2, 56, bar - 4, "<", 0, 1);
    char nm[33];
    strlcpy(nm, s_wf_items[s_wf_sel].ssid, sizeof(nm));
    fit_text(nm, W - 76);
    display_draw_utf8(68, bar / 2 + 6, COL_HEADER, nm);
    display_fill_round_rect(4, fy, fw, fh, 6, COL_BG_DARK);
    display_draw_round_rect(4, fy, fw, fh, 6, COL_MUTED);
    char shown[66];
    int len = strlen(s_wf_pass);
    if (s_wf_show) {
        strlcpy(shown, s_wf_pass, sizeof(shown));
    } else {
        memset(shown, '*', len);
        shown[len] = 0;
    }
    const char *p = shown;
    while (*p && display_utf8_width(p) > fw - 22) {
        p++;
    }
    display_draw_utf8(12, fy + fh / 2 + 5, COL_TEXT, p);
    display_fill_rect(13 + display_utf8_width(p), fy + 6, 2, fh - 12, COL_ACCENT);
    display_draw_button(W - 80, fy, 76, fh, s_wf_show ? TR("Скрыть", "Hide") : TR("Показать", "Show"), 0, 1);
    kb_key_t k[48];
    int n = kb_build(k);
    for (int i = 0; i < n; i++) {
        /* glass keys like the Tabs screen; special keys a bit denser */
        uint16_t tint = COL_WATER;
        int alpha = 34;
        if (k[i].code == KB_OK) {
            tint = 0x07E0;
            alpha = 80;
        } else if (k[i].code == KB_SHIFT && s_kb_layer == 0 && s_kb_shift) {
            tint = COL_WATER_ON;
            alpha = 96;
        } else if (k[i].code < ' ') {
            alpha = 64;
        }
        display_draw_glass(k[i].x + 2, k[i].y + 2, k[i].w - 4, k[i].h - 4, 5, tint, alpha);
        int tw = display_utf8_width(k[i].lab);
        display_draw_utf8(k[i].x + (k[i].w - tw) / 2, k[i].y + k[i].h / 2 + 5, COL_TEXT, k[i].lab);
    }
    /* the strip freed under the raised keyboard: case and what OK does */
    int sy = kb_top() + 4 * kb_row_h();
    if (H - sy >= 18) {
        char hint[80];
        snprintf(hint, sizeof(hint), TR("%s   OK = подключиться", "%s   OK = connect"),
                 s_kb_layer ? TR("Символы", "Symbols")
                            : (s_kb_shift ? TR("Буквы: ABC", "Letters: ABC") : TR("Буквы: abc", "Letters: abc")));
        fit_text(hint, W - 16);
        display_draw_utf8(8, sy + (H - sy) / 2 + 6, COL_MUTED, hint);
    }
    wf_draw_focus();
    display_flush();
    display_unlock();
}

static void wf_draw_msg(void)
{
    int W = display_width(), H = display_height();
    char nm[33];
    strlcpy(nm, s_wf_items[s_wf_sel].ssid, sizeof(nm));
    fit_text(nm, W - 24);
    display_lock();
    display_fill_bg();
    if (s_wf == WF_CONN) {
        display_draw_utf8(12, H / 2 - 24, COL_HEADER, TR("Подключение...", "Connecting..."));
        display_draw_utf8(12, H / 2 + 2, COL_TEXT, nm);
        display_draw_utf8(12, H / 2 + 28, COL_MUTED, TR("проверка пароля, до 20 с", "checking the password, up to 20 s"));
    } else if (s_wf == WF_SAVED) {
        display_draw_utf8(12, H / 2 - 24, 0x07E0, TR("Подключено, сеть сохранена", "Connected, network saved"));
        display_draw_utf8(12, H / 2 + 2, COL_TEXT, nm);
        display_draw_utf8(12, H / 2 + 28, COL_TEXT, TR("Перезагрузка...", "Rebooting..."));
    } else {
        int top = wf_small() ? 30 : 50;
        display_draw_utf8(12, top, 0xF800, TR("Не удалось подключиться", "Could not connect"));
        display_draw_utf8(12, top + 26, COL_TEXT, nm);
        char why[64];
        strlcpy(why, s_wf_why, sizeof(why));
        fit_text(why, W - 24);
        display_draw_utf8(12, top + 52, COL_HEADER, why);
        const char *const bl[2] = { TR("Назад", "Back"), TR("Сохранить", "Save") };
        for (int i = 0; i < 2; i++) {
            int x, y, w, h;
            wf_fail_rect(i, &x, &y, &w, &h);
            display_draw_button(x, y, w, h, bl[i], 0, 1);
        }
        wf_draw_focus();
    }
    display_flush();
    display_unlock();
}

static void wf_draw(void)
{
    if (s_wf == WF_MENU) {
        wf_draw_menu();
    } else if (s_wf == WF_LIST) {
        wf_draw_list();
    } else if (s_wf == WF_KBD) {
        wf_draw_kbd();
    } else {
        wf_draw_msg();
    }
}

static void wf_pick_network(int idx)
{
    s_wf_sel = idx;
    s_wf_pass[0] = 0;
    s_wf_show = 0;
    s_kb_layer = 0;
    s_kb_shift = 0;
    s_wf = WF_KBD;
    s_wf_foc = 2;  /* first key */
}

static void wf_tap(int x, int y)
{
    int W = display_width(), H = display_height();
    int bar = wf_bar_h();
    if (s_wf == WF_MENU) {
        int rx, ry, rw, rh;
        if (in_rect(x, y, 0, 0, 72, bar)) {
            s_wf = WF_OFF;
            return;
        }
        for (int i = 0; i < 2; i++) {
            wf_menu_rect(i, &rx, &ry, &rw, &rh);
            if (in_rect(x, y, rx, ry, rw, rh)) {
                if (i == 0) {
                    wf_open();
                } else {
                    wf_cal_start();
                }
                return;
            }
        }
        return;
    }
    if (s_wf == WF_FAIL) {
        int rx, ry, rw, rh;
        wf_fail_rect(0, &rx, &ry, &rw, &rh);
        if (in_rect(x, y, rx, ry, rw, rh)) {
            s_wf = WF_KBD;
            s_wf_foc = 2;
            return;
        }
        wf_fail_rect(1, &rx, &ry, &rw, &rh);
        if (in_rect(x, y, rx, ry, rw, rh)) {
            wf_save();  /* user insists: keep the old behaviour */
        }
        return;
    }
    if (s_wf == WF_LIST) {
        int rows = wf_rows(), rh = wf_row_h();
        int n = s_wf_scanning ? 0 : s_wf_n;
        int pages = n > 0 ? (n + rows - 1) / rows : 1;
        if (in_rect(x, y, 0, 0, 72, bar)) {
            wf_menu_open();
        } else if (in_rect(x, y, W - 96, 0, 96, bar)) {
            wf_scan();
        } else if (y >= H - bar) {
            if (x < W / 3 && s_wf_page > 0) {
                s_wf_page--;
            } else if (x > 2 * W / 3 && s_wf_page < pages - 1) {
                s_wf_page++;
            }
        } else if (y >= bar + 4) {
            int i = (y - bar - 4) / rh;
            int idx = s_wf_page * rows + i;
            if (i < rows && idx < n) {
                wf_pick_network(idx);
            }
        }
        return;
    }
    if (s_wf != WF_KBD) {
        return;
    }
    if (in_rect(x, y, 0, 0, 72, bar)) {
        s_wf = WF_LIST;
        s_wf_foc = 2 + s_wf_sel;
        return;
    }
    if (y < kb_top()) {
        if (x >= W - 84 && y >= bar) {
            s_wf_show = !s_wf_show;
        }
        return;
    }
    kb_key_t k[48];
    int n = kb_build(k);
    for (int i = 0; i < n; i++) {
        if (!in_rect(x, y, k[i].x, k[i].y, k[i].w, k[i].h)) {
            continue;
        }
        int len = strlen(s_wf_pass);
        switch (k[i].code) {
        case KB_SHIFT:
            if (s_kb_layer == 0) {
                s_kb_shift = !s_kb_shift;  /* small <-> capital, stays */
            } else {
                s_kb_layer = s_kb_layer == 1 ? 2 : 1;
            }
            break;
        case KB_DEL:
            if (len > 0) {
                s_wf_pass[len - 1] = 0;
            }
            break;
        case KB_LAYER:
            s_kb_layer = s_kb_layer ? 0 : 1;
            break;
        case KB_OK:
            wf_connect();
            break;
        default:
            if (len < 63) {
                s_wf_pass[len] = (char)k[i].code;
                s_wf_pass[len + 1] = 0;
            }
            break;
        }
        return;
    }
}

/* knob on the settings screens: turn = move the frame, click = press it */
static void wf_enc_turn(int step)
{
    int n = wf_foc_n();
    s_wf_enc = 1;
    if (n <= 0) {
        return;
    }
    if (s_wf_foc >= n) {
        s_wf_foc = n - 1;
    }
    s_wf_foc += step > 0 ? 1 : -1;
    if (s_wf_foc < 0) {
        s_wf_foc = n - 1;
    }
    if (s_wf_foc >= n) {
        s_wf_foc = 0;
    }
    if (s_wf == WF_LIST && s_wf_foc >= 2) {
        s_wf_page = (s_wf_foc - 2) / wf_rows();  /* the list follows the frame */
    }
}

static void wf_enc_click(void)
{
    int x, y, w, h;
    if (!s_wf_enc) {
        s_wf_enc = 1;  /* first click only shows where the frame is */
        return;
    }
    if (s_wf == WF_LIST && s_wf_foc >= 2) {
        s_wf_page = (s_wf_foc - 2) / wf_rows();
    }
    if (!wf_foc_rect(s_wf_foc, &x, &y, &w, &h)) {
        return;
    }
    int keep = s_wf_foc;
    int before = s_wf;
    wf_tap(x + w / 2, y + h / 2);
    /* typing with the knob: stay on the same key (the layout may have changed) */
    if (s_wf == before && s_wf == WF_KBD) {
        int n = wf_foc_n();
        s_wf_foc = keep < n ? keep : n - 1;
    }
}

/* double click / long press: one screen back */
static void wf_back(void)
{
    if (s_wf == WF_FAIL) {
        s_wf = WF_KBD;
        s_wf_foc = 2;
    } else if (s_wf == WF_KBD) {
        s_wf = WF_LIST;
        s_wf_foc = 2 + s_wf_sel;
    } else if (s_wf == WF_LIST) {
        wf_menu_open();
    } else if (s_wf == WF_MENU) {
        s_wf = WF_OFF;
    }
}

void ui_draw_now(void)
{
    s_need_draw = 0;
    if (setup_picker()) {
        if (s_wf) {
            wf_draw();
            return;
        }
        draw_setup_ap();
        return;
    }
    if (s_saver) {
        draw_saver();
        return;
    }
    switch (s_mode) {
    case UI_LIST: draw_list(); break;
    case UI_SD: draw_sd(); break;
    case UI_BT: draw_bt(); break;
    case UI_YA: draw_ya(); break;
    case UI_AU: draw_au(); break;
    case UI_JA: draw_ja(); break;
    case UI_FM: draw_fm(); break;
    case UI_DLNA: draw_dlna(); break;
    case UI_WEATHER: draw_weather(1); break;
    case UI_CLOCK: draw_clock(); break;
    case UI_SEARCH: draw_search(); break;
    case UI_MENU: draw_menu(); break;
    default: draw_main(); break;
    }
}

static void ap_touch_vol(int v)
{
    player_set_volume(v);
    if (bt_is_on()) {
        bt_set_volume(player_volume());
    }
}

static int hit_ap_ctrl(int x, int y)
{
    if (!s_setup_ap) {
        return 0;
    }
    int pct = 0;
    int k = display_ap_ctrl_hit(x, y, &pct);
    if (k == 1 || k == 2) {
        go_home();
        return 1;
    }
    if (k == 3) {
        ap_touch_vol(player_volume() - 5);
        return 1;
    }
    if (k == 4) {
        ap_touch_vol(player_volume() + 5);
        return 1;
    }
    if (k == 5) {
        ap_touch_vol(pct);
        return 1;
    }
    return 0;
}

static int hit_vol(int x, int y)
{
    if (y < VOL_Y - 16 || y > VOL_Y + VOL_BTN_H + 20) {
        return 0;
    }
    if (x >= VOL_MINUS_X && x < VOL_MINUS_X + VOL_BTN_W) {
        player_set_volume(player_volume() - 5);
        if (bt_is_on()) {
            bt_set_volume(player_volume());
        }
        return 1;
    }
    if (x >= VOL_PLUS_X && x < VOL_PLUS_X + VOL_BTN_W) {
        player_set_volume(player_volume() + 5);
        if (bt_is_on()) {
            bt_set_volume(player_volume());
        }
        return 1;
    }
    if (x >= VOL_BAR_X && x <= VOL_BAR_X + VOL_BAR_W) {
        int v = ((x - VOL_BAR_X) * 100) / VOL_BAR_W;
        player_set_volume(v);
        if (bt_is_on()) {
            bt_set_volume(player_volume());
        }
        return 1;
    }
    return 0;
}

static int hit_home(int x, int y)
{
    /* Drawn button stops short of the glass edge, so a finger on HOME often lands below it. */
    int top = NAV_BTN_Y - 8;
    if (y < top || y >= TFT_H) {
        return 0;
    }
    int home_r = NAV_BACK_X + NAV_BTN_W + 12;
    if (x >= 0 && x < home_r) {
        go_home();
        return 1;
    }
    return 0;
}

static int hit_nav(int x, int y)
{
    if (hit_home(x, y)) {
        return 1;
    }
    int top = NAV_BTN_Y - 8;
    if (y < top || y >= TFT_H) {
        return 0;
    }
    int list_l = TAB_BTN_X - 12;
    if (x >= list_l && x < TFT_W) {
        open_menu();
        return 1;
    }
    return 0;
}

static int hit_pwr(int x, int y, play_source_t src)
{
    if (y >= SRC_PWR_Y && y < SRC_PWR_Y + SRC_PWR_H && x >= SRC_PWR_X && x < SRC_PWR_X + SRC_PWR_W) {
        player_source_power(src, !player_source_is_on(src));
        return 1;
    }
    return 0;
}

static int hit_transport(int x, int y)
{
    if (!settings_get()->touch_ui) {
        return 0;
    }
    if (y < BTN_Y - UY(12) || y > BTN_Y + BTN_H + UY(12)) {
        return 0;
    }
    int start = BTN_START_X;
    int w = BTN_W;
    int g = BTN_GAP;
    int span = TAB_BTN_X + TAB_BTN_W - start;  /* MENU may be a few px wider */
    if (x < start - UX(8) || x >= start + span + UX(8)) {
        return 0;
    }
    int rel = x - start;
    if (rel < 0) {
        rel = 0;
    }
    int i = rel / (w + g);
    if (i < 0) {
        i = 0;
    }
    if (i > 4) {
        i = 4;
    }
    if (i == 0) {
        main_skip(-1);
        return 1;
    }
    if (i == 1) {
        main_pp();
        return 1;
    }
    if (i == 2) {
        main_stop();
        return 1;
    }
    if (i == 3) {
        main_skip(1);
        return 1;
    }
    open_menu();
    return 1;
}

static int hit_bt(int x, int y)
{
    if (hit_pwr(x, y, SRC_BT)) {
        return 1;
    }
    int onW = UX(100);
    int onH = UY(32);
    int onX = (TFT_W - onW) / 2;
    if (y >= UY(196) && y <= UY(196) + onH && x >= onX && x < onX + onW) {
        if (bt_is_on()) {
            bt_link_stop();
        } else {
            bt_link_start();
        }
        return 1;
    }
    if (y >= UY(232) && y <= UY(260)) {
        int n = 5;
        int gap = UX(8);
        int btnW = (TFT_W - UX(20) - gap * (n - 1)) / n;
        if (btnW < UX(48)) {
            btnW = UX(48);
        }
        int startX = (TFT_W - (n * btnW + (n - 1) * gap)) / 2;
        const char *cmd[] = {"PREV", "PLAY", "PAUSE", "STOP", "NEXT"};
        for (int i = 0; i < n; i++) {
            int bx = startX + i * (btnW + gap);
            if (x >= bx && x < bx + btnW) {
                bt_avrcp(cmd[i]);
                return 1;
            }
        }
    }
    return hit_nav(x, y);
}

static bool svc_mode(ui_mode_t m)
{
    return m == UI_YA || m == UI_AU || m == UI_JA;
}

/* a button of the Yandex / Audius / Jamendo tab, tapped or clicked with the knob */
static void svc_act(int btn)
{
    const play_source_t src = s_mode == UI_YA ? SRC_YANDEX : s_mode == UI_AU ? SRC_AUDIUS : SRC_JAMENDO;
#define SVC(ya, au, ja) (src == SRC_YANDEX ? ya() : src == SRC_AUDIUS ? au() : ja())
    switch (btn) {
    case YA_BTN_PWR: {
        bool on = player_source() == src && (player_is_playing() || player_is_paused());
        player_source_power(src, !on);
        break;
    }
    case YA_BTN_WAVE: SVC(ya_wave, au_genre_next, ja_genre_next); break; /* genre after genre, then the favourites */
    case YA_BTN_PREV: SVC(ya_prev, au_prev, ja_prev); break;
    case YA_BTN_PLAY: SVC(ya_pp, au_pp, ja_pp); break;
    case YA_BTN_STOP: SVC(ya_stop, au_stop, ja_stop); break;
    case YA_BTN_NEXT: SVC(ya_next, au_next, ja_next); break;
    case YA_BTN_LIST: ya_list_show(); break; /* Yandex only */
    case YA_BTN_HOME: go_home(); break;
    case YA_BTN_MENU:
        s_enc_aux = 0;
        open_menu();
        break;
    default: break;
    }
#undef SVC
}

static int hit_svc(int x, int y)
{
    if (y >= SRC_PWR_Y && y < SRC_PWR_Y + SRC_PWR_H && x >= SRC_PWR_X && x < SRC_PWR_X + SRC_PWR_W) {
        svc_act(YA_BTN_PWR);
        return 1;
    }
    if (ya_list_open()) {
        int r = display_ya_list_hit(x, y);
        switch (r) {
        case 0: return hit_nav(x, y);
        case YA_LIST_PGUP: ya_list_page(-1); break;
        case YA_LIST_PGDN: ya_list_page(1); break;
        case YA_LIST_BACK: s_ya_list = 0; break;
        default: ya_list_play(s_ya_sel / YA_LIST_ROWS * YA_LIST_ROWS + r - YA_LIST_ROW1); break;
        }
        return 1;
    }
    int b = display_ya_hit(x, y);
    switch (b) {
    case 0: return hit_nav(x, y);
    case YA_BTN_VOL_DOWN: player_set_volume(player_volume() - 5); break;
    case YA_BTN_VOL_UP: player_set_volume(player_volume() + 5); break;
    case YA_BTN_VOL_BAR: player_set_volume(((x - VOL_BAR_X) * 100) / VOL_BAR_W); break;
    default: svc_act(b); break;
    }
    return 1;
}

static int hit_fm(int x, int y)
{
    if (y >= SRC_PWR_Y && y < SRC_PWR_Y + SRC_PWR_H && x >= SRC_PWR_X && x < SRC_PWR_X + SRC_PWR_W) {
        if (fm_is_on()) {
            fm_stop();
        } else {
            fm_start();
        }
        return 1;
    }
    if (!s_setup_ap && fm_present() && y >= FM_VOL_Y && y <= FM_VOL_Y + FM_VOL_H) {
        if (x >= VOL_MINUS_X && x < VOL_MINUS_X + VOL_BTN_W) {
            player_set_volume(player_volume() - 2);
            return 1;
        }
        if (x >= VOL_PLUS_X && x < VOL_PLUS_X + VOL_BTN_W) {
            player_set_volume(player_volume() + 2);
            return 1;
        }
        if (x >= VOL_BAR_X && x <= VOL_BAR_X + VOL_BAR_W) {
            player_set_volume(((x - VOL_BAR_X) * 100) / VOL_BAR_W);
            return 1;
        }
    }
    int btnW = UX(80);
    int btnH = UY(28);
    int gap = UX(10);
    int startX = UX(10);
    int yBtn = UY(204);
    int yBtn2 = UY(236);
    if (y >= yBtn && y <= yBtn + btnH) {
        if (x >= startX && x < startX + btnW) {
            fm_seek(-1);
        } else if (x >= startX + btnW + gap && x < startX + 2 * (btnW + gap)) {
            if (!fm_is_on() && fm_present()) {
                fm_start();
            }
            fm_tune_by(-10);
        } else if (x >= startX + 2 * (btnW + gap) && x < startX + 3 * (btnW + gap)) {
            if (fm_is_on()) {
                fm_stop();
            } else {
                fm_start();
            }
        } else if (x >= startX + 3 * (btnW + gap) && x < startX + 4 * (btnW + gap)) {
            if (!fm_is_on() && fm_present()) {
                fm_start();
            }
            fm_tune_by(10);
        } else if (x >= startX + 4 * (btnW + gap) && x < startX + 5 * (btnW + gap)) {
            fm_seek(1);
        } else {
            return 0;
        }
        return 1;
    }
    if (y >= yBtn2 && y <= yBtn2 + btnH) {
        if (x >= startX && x < startX + btnW) {
            fm_scan_start();
        } else if (x >= startX + btnW + gap && x < startX + 2 * (btnW + gap)) {
            fm_fav_add();
        } else if (x >= startX + 2 * (btnW + gap) && x < startX + 3 * (btnW + gap)) {
            fm_fav_step(-1);
        } else if (x >= startX + 3 * (btnW + gap) && x < startX + 4 * (btnW + gap)) {
            fm_fav_step(1);
        } else if (x >= startX + 4 * (btnW + gap) && x < startX + 5 * (btnW + gap)) {
            /* Wi-Fi off while FM plays (else power save); applied by the FM task */
            settings_t *st = settings_get();
            st->fm_wifi_off = !st->fm_wifi_off;
            settings_save_async();  /* UI stack is in PSRAM: no flash write from here */
            fm_set_wifi_off(st->fm_wifi_off);
            ui_redraw();
        } else {
            return 0;
        }
        return 1;
    }
    return hit_nav(x, y);
}

static int hit_list(int x, int y)
{
    if (hit_pwr(x, y, SRC_STREAM) || hit_nav(x, y)) {
        return 1;
    }
    int arrow = display_list_arrow_hit(x, y);
    if (arrow) {
        page_list(arrow);
        return 1;
    }
    int rows = display_list_rows();
    int row_y = 50;
    int shown = 0;
    int skipped = 0;
    int c = stations_count();
    for (int i = 0; i < c && shown < rows; i++) {
        if (!stations_is_stream(i)) {
            continue;
        }
        if (skipped < s_list_off) {
            skipped++;
            continue;
        }
        if (y >= row_y && y < row_y + 28) {
            player_play_index(i);
            enter_mode(UI_MAIN);
            return 1;
        }
        row_y += 28;
        shown++;
    }
    return 0;
}

static void sd_activate(int i)
{
    if (i < 0 || i >= sd_file_count()) {
        return;
    }
    if (sd_open(i)) {
        s_sd_sel = 0;
        s_sd_off = 0;
        if (s_mode != UI_SD) {
            enter_mode(UI_SD);
        }
        return;
    }
    s_sd_sel = i;
    player_play_sd(i);
    if (!s_setup_ap && s_mode == UI_SD) {
        enter_mode(UI_MAIN);
    }
}

static int hit_sd(int x, int y)
{
    if (hit_pwr(x, y, SRC_SD) || hit_nav(x, y)) {
        return 1;
    }
    if (y >= UY(235) && y < UY(268)) {
        if (x < UX(80)) {
            page_sd(-1);
            return 1;
        }
        if (x > UX(400)) {
            page_sd(1);
            return 1;
        }
    }
    int n = sd_file_count();
    int yrow = 50;
    int shown = 0;
    for (int i = s_sd_off; i < n && shown < 5; i++) {
        if (y >= yrow && y < yrow + 28) {
            sd_activate(i);
            return 1;
        }
        yrow += 28;
        shown++;
    }
    return 0;
}

static int hit_dlna(int x, int y)
{
    if (hit_pwr(x, y, SRC_DLNA) || hit_nav(x, y)) {
        return 1;
    }
    if (y >= UY(235) && y < UY(268)) {
        if (x < UX(80)) {
            dlna_page(-1);
            return 1;
        }
        if (x > UX(400)) {
            dlna_page(1);
            return 1;
        }
    }
    int n = dlna_list_count();
    if (n <= 0 && y >= 50 && y < 230) {
        dlna_start_search();
        return 1;
    }
    int yrow = 50;
    int shown = 0;
    int off = dlna_scroll();
    for (int i = off; i < n && shown < 5; i++) {
        if (y >= yrow && y < yrow + 28) {
            bool go_main = !dlna_row_folder(i);
            dlna_enter(i);
            if (go_main) {
                enter_mode(UI_MAIN);
            }
            return 1;
        }
        yrow += 28;
        shown++;
    }
    return 0;
}

static int hit_weather(int x, int y)
{
    if (TFT_H < 280 &&  /* ON/OFF button exists only on the small-screen weather page */
        y >= SRC_PWR_Y && y < SRC_PWR_Y + SRC_PWR_H &&
        x >= SRC_PWR_X && x < SRC_PWR_X + SRC_PWR_W) {
        if (player_is_playing()) {
            player_stop();
        } else {
            player_play_index(stations_current());
        }
        return 1;
    }
    return hit_nav(x, y);
}

static bool hit_box(int tx, int ty, int x, int y, int w, int h)
{
    x = UX(x);
    y = UY(y);
    w = UX(w);
    h = UY(h);
    int px = UX(8);
    int py = UY(10);
    return tx >= x - px && tx < x + w + px && ty >= y - py && ty < y + h + py;
}

static void wrap_hour(int *v, int step)
{
    *v += step;
    if (*v < 0) {
        *v = 23;
    }
    if (*v > 23) {
        *v = 0;
    }
}

static void wrap_min(int *v, int step)
{
    *v += step;
    if (*v < 0) {
        *v = 59;
    }
    if (*v > 59) {
        *v = 0;
    }
}

static int hit_clock(int x, int y)
{
    settings_t *s = settings_get();
    s_clock_edit = 0;
    if (hit_box(x, y, 12, 48, 90, 36)) {
        s->alarm_on = !s->alarm_on;
        s_clock_field = 0;
        settings_save_alarm();
        return 1;
    }
    if (hit_box(x, y, 200, 48, 70, 40)) {
        s_clock_field = 1;
        wrap_hour(&s->alarm_h, 1);
        settings_save_alarm();
        return 1;
    }
    if (hit_box(x, y, 280, 48, 70, 40)) {
        s_clock_field = 2;
        wrap_min(&s->alarm_m, 1);
        settings_save_alarm();
        return 1;
    }
    if (hit_box(x, y, 12, 92, 90, 36)) {
        s->alarm_off_on = !s->alarm_off_on;
        s_clock_field = 3;
        settings_save_alarm();
        return 1;
    }
    if (hit_box(x, y, 200, 92, 70, 40)) {
        s_clock_field = 4;
        wrap_hour(&s->alarm_off_h, 1);
        settings_save_alarm();
        return 1;
    }
    if (hit_box(x, y, 280, 92, 70, 40)) {
        s_clock_field = 5;
        wrap_min(&s->alarm_off_m, 1);
        settings_save_alarm();
        return 1;
    }
    for (int d = 0; d < 7; d++) {
        int dx = 24 + d * 62;
        if (hit_box(x, y, dx, 136, 56, 28)) {
            s->alarm_days ^= (1 << d);
            s_clock_field = CF_DAY0 + d;
            s_day_cursor = d;
            settings_save_alarm();
            return 1;
        }
    }
    if (hit_box(x, y, 20, 176, 80, 36)) {
        s_clock_field = CF_STATION;
        s->alarm_st = next_stream(s->alarm_st, -1);
        settings_save_alarm();
        return 1;
    }
    if (hit_box(x, y, 380, 176, 80, 36)) {
        s_clock_field = CF_STATION;
        s->alarm_st = next_stream(s->alarm_st, 1);
        settings_save_alarm();
        return 1;
    }
    if (hit_box(x, y, 20, 216, 80, 36)) {
        s_clock_field = CF_VOL;
        s->alarm_vol -= 2;
        if (s->alarm_vol < 5) {
            s->alarm_vol = 5;
        }
        settings_save_alarm();
        return 1;
    }
    if (hit_box(x, y, 380, 216, 80, 36)) {
        s_clock_field = CF_VOL;
        s->alarm_vol += 2;
        if (s->alarm_vol > 100) {
            s->alarm_vol = 100;
        }
        settings_save_alarm();
        return 1;
    }
    if (hit_box(x, y, 250, 216, 120, 36)) {
        s_clock_field = CF_TEST;
        settings_save_alarm();
        alarm_fire();
        return 1;
    }
    return hit_nav(x, y);
}

static int hit_search(int x, int y)
{
    s_search_edit = 0;  // touch leaves encoder edit mode
    if (hit_box(x, y, 20, 48, 80, 36)) {
        int cat = rb_category() - 1;
        if (cat < 0) {
            cat = rb_category_count() - 1;
        }
        rb_request_cat(cat);
        return 1;
    }
    if (hit_box(x, y, 380, 48, 80, 36)) {
        int cat = rb_category() + 1;
        if (cat >= rb_category_count()) {
            cat = 0;
        }
        rb_request_cat(cat);
        return 1;
    }
    if (hit_box(x, y, 110, 48, 260, 36)) {
        rb_request("");
        return 1;
    }
    int show = 4;
    int start = s_rb_sel - 1;
    if (start < 0) {
        start = 0;
    }
    if (start > rb_result_count() - show) {
        start = rb_result_count() - show;
    }
    if (start < 0) {
        start = 0;
    }
    int yrow = 118;
    for (int i = 0; i < show && start + i < rb_result_count(); i++) {
        if (hit_box(x, y, 8, yrow - 16, 464, 28)) {
            s_rb_sel = start + i;
            rb_toggle_mark(s_rb_sel);
            return 1;
        }
        yrow += 30;
    }
    if (hit_box(x, y, 20, 236, 70, 28)) {
        rb_page(-1);
        return 1;
    }
    if (hit_box(x, y, 390, 236, 70, 28)) {
        rb_page(1);
        return 1;
    }
    if (hit_box(x, y, 100, 236, 280, 28)) {
        rb_add_marked();
        return 1;
    }
    return hit_nav(x, y);
}

static int hit_menu(int x, int y)
{
    for (int i = 0; i < MENU_N; i++) {
        int bx, by, bw, bh;
        display_menu_cell(i, MENU_N, &bx, &by, &bw, &bh);
        if (x >= bx && x < bx + bw && y >= by && y < by + bh) {
            s_menu_sel = i;
            if (i == MENU_LOUD) {
                menu_loud_toggle();  /* stay in the menu, the cell shows the new state */
            } else if (i == MENU_SLEEP) {
                sleep_cycle();
            } else {
                enter_mode(k_tabs[i]);
            }
            return 1;
        }
    }
    return hit_home(x, y);
}

int ui_on_tap(int x, int y)
{
    if (!settings_get()->touch_ui) {
        return 0;
    }
    ui_note_action();
    if (s_wf && setup_picker()) {
        s_wf_enc = 0;  /* finger in use: hide the knob frame */
        wf_tap(x, y);
        ui_redraw();
        return 1;
    }
    if (s_setup_ap && hit_ap_ctrl(x, y)) {
        ui_redraw();
        return 1;
    }
    if (setup_picker()) {
        int t = display_setup_tile_hit(x, y);
        if (t == 3) {
            s_setup_pick = 3;
            s_wf_enc = 0;
            wf_menu_open();
        } else if (t >= 0) {
            s_setup_pick = t;
            setup_open_pick();
        }
        ui_redraw();
        return 1;
    }
    if (s_saver) {
        s_need_draw = 1;
        return 1;
    }
    int used = 0;
    switch (s_mode) {
    case UI_LIST: used = hit_list(x, y); break;
    case UI_SD: used = hit_sd(x, y); break;
    case UI_BT: used = hit_bt(x, y); break;
    case UI_YA:
    case UI_AU:
    case UI_JA: used = hit_svc(x, y); break;
    case UI_FM: used = hit_fm(x, y); break;
    case UI_DLNA: used = hit_dlna(x, y); break;
    case UI_WEATHER: used = hit_weather(x, y); break;
    case UI_CLOCK: used = hit_clock(x, y); break;
    case UI_SEARCH: used = hit_search(x, y); break;
    case UI_MENU: used = hit_menu(x, y); break;
    default:
        if (s_mode == UI_MAIN && display_main_title_hit(x, y)) {
            main_to_radio();  /* NecRadio title: leave SD, USB, FM and play the radio */
            used = 1;
            break;
        }
        if (s_mode == UI_MAIN && display_main_weather_hit(x, y)) {
            enter_mode(UI_WEATHER);  /* weather icon works as a button */
            used = 1;
            break;
        }
        used = hit_vol(x, y) || hit_transport(x, y);
        break;
    }
    if (used) {
        ui_redraw();
    }
    ESP_LOGI(TAG, "tap %d,%d %s", x, y, used ? "hit" : "miss");
    return used;
}

void ui_on_swipe(int dir)
{
    if (!settings_get()->touch_ui) {
        return;
    }
    ui_note_action();
    if (s_saver) {
        return;
    }
    if (s_wf && setup_picker()) {
        if (s_wf == 1) {
            s_wf_page += dir < 0 ? 1 : -1;
            if (s_wf_page < 0) {
                s_wf_page = 0;
            }
            ui_redraw();
        }
        return;
    }
    if (setup_picker()) {
        s_setup_pick = pick_step(s_setup_pick, dir);
        ui_redraw();
        return;
    }
    if (s_mode == UI_LIST) {
        page_list(dir < 0 ? 1 : -1);
    } else if (s_mode == UI_SD) {
        page_sd(dir < 0 ? 1 : -1);
    } else if (s_mode == UI_FM) {
        fm_tune_by(dir > 0 ? 10 : -10);
    } else if (s_mode == UI_DLNA) {
        dlna_page(dir < 0 ? 1 : -1);
    } else if (ya_list_open()) {
        ya_list_page(dir < 0 ? 1 : -1);
    } else if (s_mode == UI_WEATHER) {
        go_next_tab();
    } else if (s_mode == UI_MAIN) {
        main_skip(dir);
    }
    ui_redraw();
}

static void list_enc_turn(int step)
{
    if (stations_count() <= 0) {
        return;
    }
    s_list_sel = next_stream(s_list_sel, step > 0 ? 1 : -1);
    list_show_sel();
}

static void sd_enc_turn(int step)
{
    int n = sd_file_count();
    if (n <= 0) {
        return;
    }
    s_sd_sel += step;
    if (s_sd_sel < 0) {
        s_sd_sel = n - 1;
    }
    if (s_sd_sel >= n) {
        s_sd_sel = 0;
    }
    s_sd_off = (s_sd_sel / 5) * 5;
}

/* HOME / MENU are only drawn with the touch UI; without it they are not focusable */
static int clock_field_max(void)
{
    return display_touch_ui() ? CF_MENU : CF_TEST;
}

/* Alarm tab, NecRadio Universal scheme: turn = move between fields; click = edit the
 * field, turn = change it, click = confirm (saves); TEST / HOME / MENU act on a click;
 * double click = home (handled for every tab). No timeout: editing stays until click. */
static void clock_enc_turn(int step)
{
    settings_t *s = settings_get();
    if (!s_clock_edit) {
        int m = clock_field_max();
        s_clock_field += step > 0 ? 1 : -1;
        if (s_clock_field < 0) {
            s_clock_field = m;
        }
        if (s_clock_field > m) {
            s_clock_field = 0;
        }
        if (s_clock_field >= CF_DAY0 && s_clock_field <= CF_DAY6) {
            s_day_cursor = s_clock_field - CF_DAY0;
        }
        return;
    }
    if (s_clock_field == CF_ON) {
        s->alarm_on = !s->alarm_on;
    } else if (s_clock_field == CF_START_H) {
        wrap_hour(&s->alarm_h, step);
    } else if (s_clock_field == CF_START_M) {
        wrap_min(&s->alarm_m, step);
    } else if (s_clock_field == CF_STOP) {
        s->alarm_off_on = !s->alarm_off_on;
    } else if (s_clock_field == CF_STOP_H) {
        wrap_hour(&s->alarm_off_h, step);
    } else if (s_clock_field == CF_STOP_M) {
        wrap_min(&s->alarm_off_m, step);
    } else if (s_clock_field >= CF_DAY0 && s_clock_field <= CF_DAY6) {
        s->alarm_days ^= (1 << (s_clock_field - CF_DAY0));
    } else if (s_clock_field == CF_STATION) {
        s->alarm_st = next_stream(s->alarm_st, step > 0 ? 1 : -1);
    } else if (s_clock_field == CF_VOL) {
        s->alarm_vol += (step > 0 ? 1 : -1) * 2;
        if (s->alarm_vol < 5) {
            s->alarm_vol = 5;
        }
        if (s->alarm_vol > 100) {
            s->alarm_vol = 100;
        }
    }
}

static void clock_enc_click(void)
{
    if (s_clock_edit) {  /* confirm */
        s_clock_edit = 0;
        settings_save_alarm();
        return;
    }
    if (s_clock_field == CF_TEST) {
        settings_save_alarm();
        alarm_fire();
    } else if (s_clock_field == CF_HOME) {
        go_home();
    } else if (s_clock_field == CF_MENU) {
        open_menu();
    } else {
        s_clock_edit = 1;  /* start editing this field */
        if (s_clock_field >= CF_DAY0 && s_clock_field <= CF_DAY6) {
            s_day_cursor = s_clock_field - CF_DAY0;
        }
    }
}

static void enc_touch(void)
{
    s_enc_aux_at = xTaskGetTickCount();
}

static void enc_vol(int step)
{
    player_set_volume(player_volume() + step * 2);
    if (bt_is_on()) {
        bt_set_volume(player_volume());
    }
}

static void enc_radio_pp(void)
{
    main_pp();
}

static void main_skip(int dir)
{
    if (dir == 0) {
        return;
    }
    play_source_t src = player_source();
    if (src == SRC_YANDEX) {
        (dir > 0 ? ya_next() : ya_prev());
        return;
    }
    if (src == SRC_AUDIUS) {
        (dir > 0 ? au_next() : au_prev());
        return;
    }
    if (src == SRC_JAMENDO) {
        (dir > 0 ? ja_next() : ja_prev());
        return;
    }
    if (src == SRC_BT) {
        if (!bt_is_on()) {
            bt_link_start();
        }
        bt_avrcp(dir > 0 ? "NEXT" : "PREV");
        return;
    }
    if (src == SRC_FM) {
        if (!fm_is_on() && fm_present()) {
            fm_start();
        }
        fm_tune_by(dir > 0 ? 10 : -10);
        return;
    }
    if (src == SRC_SD) {
        int n = sd_file_count();
        if (n <= 0) {
            return;
        }
        int i = sd_playing_index();
        if (i < 0) {
            i = s_sd_sel;
        }
        i = sd_step_file(i, dir);  /* shuffle / next folder apply to "next" too */
        if (i < 0) {
            return;
        }
        s_sd_sel = i;
        s_sd_off = (i / 5) * 5;
        player_play_sd(i);
        return;
    }
    if (src == SRC_DLNA) {
        dlna_play_adjacent(dir);
        return;
    }
    player_play_index(stations_step(dir > 0 ? 1 : -1));
}

static void main_browse(int dir)
{
    if (dir == 0) {
        return;
    }
    play_source_t src = player_source();
    if (src == SRC_YANDEX) {
        (dir > 0 ? ya_next() : ya_prev());
        return;
    }
    if (src == SRC_AUDIUS) {
        (dir > 0 ? au_next() : au_prev());
        return;
    }
    if (src == SRC_JAMENDO) {
        (dir > 0 ? ja_next() : ja_prev());
        return;
    }
    if (src == SRC_BT) {
        if (!bt_is_on()) {
            bt_link_start();
        }
        bt_avrcp(dir > 0 ? "NEXT" : "PREV");
        return;
    }
    if (src == SRC_FM) {
        fm_tune_by(dir > 0 ? 10 : -10);
        return;
    }
    if (src == SRC_SD) {
        int n = sd_file_count();
        if (n <= 0) {
            return;
        }
        int i = s_sd_sel;
        if (i < 0) {
            i = sd_playing_index();
        }
        if (i < 0) {
            i = 0;
        }
        i += dir;
        if (i < 0) {
            i = n - 1;
        }
        if (i >= n) {
            i = 0;
        }
        s_sd_sel = i;
        s_sd_off = (i / 5) * 5;
        return;
    }
    if (src == SRC_DLNA) {
        dlna_cursor(dir);
        return;
    }
    stations_step(dir > 0 ? 1 : -1);
}

static void main_browse_play(void)
{
    play_source_t src = player_source();
    if (src == SRC_YANDEX) {
        ya_pp();
        return;
    }
    if (src == SRC_AUDIUS) {
        au_pp();
        return;
    }
    if (src == SRC_JAMENDO) {
        ja_pp();
        return;
    }
    if (src == SRC_BT) {
        return;
    }
    if (src == SRC_FM) {
        if (!fm_is_on() && fm_present()) {
            fm_start();
        }
        return;
    }
    if (src == SRC_SD) {
        if (sd_file_count() > 0) {
            int i = s_sd_sel;
            if (i < 0) {
                i = 0;
            }
            sd_activate(i);
        }
        return;
    }
    if (src == SRC_DLNA) {
        int idx = dlna_item_index();
        if (dlna_on_servers()) {
            dlna_enter(idx);
        } else {
            dlna_play(idx);
        }
        return;
    }
    player_play_index(stations_current());
}

static void main_pp(void)
{
    play_source_t src = player_source();
    if (src == SRC_YANDEX) {
        ya_pp();
        return;
    }
    if (src == SRC_AUDIUS) {
        au_pp();
        return;
    }
    if (src == SRC_JAMENDO) {
        ja_pp();
        return;
    }
    if (src == SRC_BT) {
        enc_bt_pp();
        return;
    }
    if (src == SRC_FM) {
        enc_fm_pp();
        return;
    }
    if (player_is_playing()) {
        if (player_pause()) {
            return;
        }
        player_stop();
        return;
    }
    if (player_resume()) {
        return;
    }
    if (src == SRC_SD) {
        int i = sd_playing_index();
        if (i < 0 || sd_file_is_dir(i)) {
            i = sd_next_file(i, 1);
        }
        if (i >= 0) {
            player_play_sd(i);
        }
        return;
    }
    if (src == SRC_DLNA) {
        dlna_power(true);
        return;
    }
    player_play_index(stations_current());
}

static void main_to_radio(void)
{
    if (player_source() == SRC_STREAM && player_is_playing()) {
        return;
    }
    player_source_power(SRC_STREAM, true);
}

static void main_stop(void)
{
    if (player_source() == SRC_YANDEX) {
        ya_stop();
        return;
    }
    if (player_source() == SRC_AUDIUS) {
        au_stop();
        return;
    }
    if (player_source() == SRC_JAMENDO) {
        ja_stop();
        return;
    }
    if (player_source() == SRC_BT) {
        bt_avrcp("STOP");
        return;
    }
    if (player_source() == SRC_FM) {
        fm_stop();
        return;
    }
    player_stop();
}

static void enc_fm_pp(void)
{
    if (fm_is_on()) {
        fm_stop();
    } else {
        fm_start();
    }
}

static void enc_bt_pp(void)
{
    if (!bt_is_on()) {
        bt_link_start();
        return;
    }
    bt_avrcp(bt_playing() ? "PAUSE" : "PLAY");
}

/* last encoder detent, for the FM redraw limit in the UI loop */
static TickType_t s_enc_turn_at;

static void handle_enc_turn(int step)
{
    s_enc_turn_at = xTaskGetTickCount();
    ui_note_action();
    if (s_saver) {
        return;
    }
    if (s_wf && setup_picker()) {
        wf_enc_turn(step);
        ui_redraw();
        return;
    }
    if (s_setup_ap) {
        if (s_mode == UI_SD) {
            if (s_ap_mode >= 1) {
                sd_enc_turn(step);
            } else {
                enc_vol(step);
            }
        } else if (s_ap_mode == 2) {
            ap_btn_turn(s_ap_i, step);
        } else if (s_ap_mode == 1) {
            int n = ap_btn_n();
            if (n > 0 && setup_picker()) {
                s_ap_i = pick_step(s_ap_i, step);  /* skips tiles of absent modules */
                s_setup_pick = s_ap_i;
            } else if (n > 0) {
                s_ap_i += step > 0 ? 1 : -1;
                if (s_ap_i < 0) {
                    s_ap_i = n - 1;
                }
                if (s_ap_i >= n) {
                    s_ap_i = 0;
                }
                if (setup_picker()) {
                    s_setup_pick = s_ap_i;
                }
            }
        } else {
            enc_vol(step);
        }
        ui_redraw();
        return;
    }
    switch (s_mode) {
    case UI_MENU: {
        int last = display_touch_ui() ? MENU_N : MENU_N - 1;  /* MENU_N = HOME button */
        s_menu_sel += step > 0 ? 1 : -1;
        if (s_menu_sel < 0) {
            s_menu_sel = last;
        }
        if (s_menu_sel > last) {
            s_menu_sel = 0;
        }
        break;
    }
    case UI_MAIN:
        if (s_enc_aux == 1) {
            main_browse(step);
        } else {
            enc_vol(step);
        }
        break;
    case UI_LIST:
        list_enc_turn(step);
        break;
    case UI_SD:
        sd_enc_turn(step);
        break;
    case UI_DLNA:
        dlna_cursor(step);
        break;
    case UI_FM:
        if (s_enc_aux == 2) {
            fm_tune_by(step > 0 ? 10 : -10);
        } else {
            enc_vol(step);
        }
        break;
    case UI_YA:
    case UI_AU:
    case UI_JA:
        if (ya_list_open()) {
            ya_list_move(step > 0 ? 1 : -1, true);
        } else if (s_enc_aux == ENC_AUX_BTN) {
            enc_touch();
            do {
                s_svc_sel = (s_svc_sel + (step > 0 ? 1 : SVC_BTN_N - 1)) % SVC_BTN_N;
            } while ((!display_touch_ui() &&
                      (k_svc_btn[s_svc_sel] == YA_BTN_HOME || k_svc_btn[s_svc_sel] == YA_BTN_MENU)) ||
                     (s_mode != UI_YA && k_svc_btn[s_svc_sel] == YA_BTN_LIST));
        } else {
            enc_vol(step);
        }
        break;
    case UI_BT:
        if (s_enc_aux == 3) {
            enc_touch();
            if (!bt_is_on()) {
                bt_link_start();
            }
            bt_avrcp(step > 0 ? "NEXT" : "PREV");
        } else {
            enc_vol(step);
        }
        break;
    case UI_CLOCK:
        enc_touch();
        clock_enc_turn(step);
        break;
    case UI_WEATHER:
        s_nav_focus = (s_nav_focus == 1) ? 2 : 1;
        break;
    case UI_SEARCH:
        /* same scheme as the Alarm tab: turn = move focus; click = edit (category / list),
         * turn = change, click = confirm. Before, s_search_field was always 0: every
         * detent fired a network query and SEARCH/ADD/<< >> were unreachable. */
        if (!s_search_edit) {
            int sf_n = display_touch_ui() ? SF_N : SF_HOME;  /* HOME/MENU only when drawn */
            s_search_field += step;
            if (s_search_field < 0) {
                s_search_field = sf_n - 1;
            }
            if (s_search_field >= sf_n) {
                s_search_field = 0;
            }
        } else if (s_search_field == 0) {
            s_search_cat += step;  // only shown; the query runs on confirm
            if (s_search_cat < 0) {
                s_search_cat = rb_category_count() - 1;
            }
            if (s_search_cat >= rb_category_count()) {
                s_search_cat = 0;
            }
        } else if (s_search_field == 2 && rb_result_count() > 0) {
            int next = s_rb_sel + step;
            if (next >= rb_result_count()) {
                if (rb_has_more()) {
                    rb_page(1);
                    s_rb_sel = 0;
                }
            } else if (next < 0) {
                if (rb_offset() > 0) {
                    rb_page(-1);
                    s_rb_sel = 0;
                }
            } else {
                s_rb_sel = next;
            }
        }
        break;
    default:
        break;
    }
    ui_redraw();
}

static void handle_enc_clicks(int n)
{
    ui_note_action();
    enc_touch();
    if (s_saver || n < 1) {
        return;
    }
    if (n > 3) {
        n = 3;
    }
    if (s_wf && setup_picker()) {
        if (n >= 2) {
            wf_back();
        } else {
            wf_enc_click();
        }
        ui_redraw();
        return;
    }
    if (s_setup_ap) {
        if (n >= 2) {
            s_ap_mode = 0;
            go_home();
            ui_redraw();
            return;
        }
        if (n == 1 && s_mode == UI_SD) {
            if (s_ap_mode >= 1) {
                if (sd_file_count() > 0) {
                    int i = s_sd_sel;
                    if (i < 0) {
                        i = 0;
                    }
                    sd_activate(i);
                }
            } else {
                ap_tab_pp();
            }
            ui_redraw();
            return;
        }
        if (n == 1 && setup_picker()) {
            if (s_ap_mode == 1) {
                s_setup_pick = s_ap_i;
                if (s_setup_pick == 3) {
                    s_wf_enc = 1;
                    wf_menu_open();
                } else {
                    setup_open_pick();
                }
            }
            ui_redraw();
            return;
        }
        if (n == 1 && s_ap_mode == 2) {
            s_ap_mode = 1;
        } else if (n == 1 && s_ap_mode == 1) {
            ap_btn_click(s_ap_i);
            if (ap_btn_adj(s_ap_i)) {
                s_ap_mode = 2;
            }
        } else if (n == 1) {
            ap_tab_pp();
        }
        ui_redraw();
        return;
    }
    if (n == 2 && s_mode != UI_MAIN) {
        if (s_mode == UI_CLOCK) {
            settings_save_alarm();
        }
        s_clock_edit = 0;
        s_enc_aux = 0;
        go_home();
        ui_redraw();
        return;
    }
    switch (s_mode) {
    case UI_MAIN:
        if (n == 3) {
            main_to_radio();  /* three short clicks: same as tapping the NecRadio title */
        } else if (n == 2) {
            s_enc_aux = (s_enc_aux == 1) ? 0 : 1;
            if (s_enc_aux == 1 && player_source() == SRC_SD) {
                int i = sd_playing_index();
                s_sd_sel = (i < 0) ? 0 : i;
            }
        } else if (n == 1 && s_enc_aux == 1) {
            main_browse_play();
            s_enc_aux = 0;
        } else if (n == 1) {
            enc_radio_pp();
        }
        break;
    case UI_MENU:
        if (n == 1 && s_menu_sel >= 0 && s_menu_sel < TAB_N) {
            enter_mode(k_tabs[s_menu_sel]);
        } else if (n == 1 && s_menu_sel == MENU_LOUD) {
            menu_loud_toggle();
        } else if (n == 1 && s_menu_sel == MENU_SLEEP) {
            sleep_cycle();
        } else if (n == 1 && s_menu_sel == MENU_N) {
            go_home();
        }
        break;
    case UI_LIST:
        if (n == 1 && stations_count() > 0) {
            player_play_index(s_list_sel);
            enter_mode(UI_MAIN);
        }
        break;
    case UI_SD:
        if (n == 1 && sd_file_count() > 0) {
            int i = s_sd_sel;
            if (i < 0) {
                i = 0;
            }
            sd_activate(i);
        }
        break;
    case UI_DLNA:
        if (n == 1) {
            if (dlna_list_count() <= 0) {
                dlna_start_search();
            } else {
                int idx = dlna_item_index();
                bool go_main = !dlna_row_folder(idx);
                dlna_enter(idx);
                if (go_main) {
                    enter_mode(UI_MAIN);
                }
            }
        }
        break;
    case UI_FM:
        if (n == 1 && s_enc_aux == 2) {
            if (!fm_is_on() && fm_present()) {
                fm_start();
            }
            s_enc_aux = 0;
        } else if (n == 1) {
            enc_fm_pp();
        }
        break;
    case UI_YA:
    case UI_AU:
    case UI_JA: /* 2 clicks = home, above */
        if (ya_list_open() && n == 1) {
            ya_list_play(s_ya_sel);
        } else if (n == 1) {
            svc_act(s_enc_aux == ENC_AUX_BTN ? k_svc_btn[s_svc_sel] : YA_BTN_PLAY);
        } else if (n == 3) {
            svc_act(s_mode == UI_YA ? YA_BTN_PREV : YA_BTN_WAVE);
        }
        break;
    case UI_BT:
        if (n == 3) {
            s_enc_aux = 3;
            if (!bt_is_on()) {
                bt_link_start();
            }
        } else if (n == 1 && s_enc_aux == 3) {
            bt_avrcp("PLAY");
            s_enc_aux = 0;
        } else if (n == 1) {
            enc_bt_pp();
        }
        break;
    case UI_CLOCK:
        if (n == 1) {
            clock_enc_click();
        }
        break;
    case UI_WEATHER:
        if (n == 1) {
            if (s_nav_focus == 2) {
                open_menu();
            } else {
                go_home();
            }
        }
        break;
    case UI_SEARCH:
        if (n == 1) {
            if (s_search_edit) {  // confirm
                s_search_edit = 0;
                if (s_search_field == 0) {
                    rb_request_cat(s_search_cat);
                    s_rb_sel = 0;
                } else if (s_search_field == 2 && rb_result_count() > 0) {
                    rb_toggle_mark(s_rb_sel);
                }
            } else if (s_search_field == 0) {
                s_search_cat = rb_category();
                s_search_edit = 1;
            } else if (s_search_field == 1) {
                rb_request("");
                s_rb_sel = 0;
            } else if (s_search_field == 2) {
                if (rb_result_count() > 0) {
                    s_search_edit = 1;
                }
            } else if (s_search_field == 3) {
                rb_page(-1);
                s_rb_sel = 0;
            } else if (s_search_field == 4) {
                rb_add_marked();
            } else if (s_search_field == 5) {
                rb_page(1);
                s_rb_sel = 0;
            } else if (s_search_field == SF_HOME) {
                go_home();
            } else if (s_search_field == SF_HOME + 1) {
                open_menu();
            }
        }
        break;
    default:
        break;
    }
    ui_redraw();
}

void ui_enc_click(void)
{
    ui_enc_clicks(1);
}

static void handle_enc_long(void)
{
    ui_note_action();
    enc_touch();
    if (s_saver) {
        return;
    }
    if (s_wf && setup_picker()) {
        wf_back();
        ui_redraw();
        return;
    }
    if (s_setup_ap) {
        if (s_mode == UI_SD) {
            s_ap_mode = (s_ap_mode == 0) ? 1 : 0;
            ui_redraw();
            return;
        }
        if (s_ap_mode == 0) {
            s_ap_mode = 1;
            s_ap_i = setup_picker() ? s_setup_pick : 0;
        } else {
            s_ap_mode = 0;
        }
        ui_redraw();
        return;
    }
    if (s_mode == UI_FM) {
        s_enc_aux = 2;
        ui_redraw();
        return;
    }
    if (ya_list_open()) {
        s_ya_list = 0;
        ui_redraw();
        return;
    }
    if (svc_mode(s_mode)) { /* cursor over the buttons; again = back to volume */
        s_svc_sel = SVC_SEL_PLAY;
        s_enc_aux = s_enc_aux == ENC_AUX_BTN ? 0 : ENC_AUX_BTN;
        ui_redraw();
        return;
    }
    if (s_mode != UI_MAIN) {
        return;
    }
    s_enc_aux = 0;
    open_menu();
    ui_redraw();
}

static void ui_post_enc(int t, int a)
{
    ui_ev_ensure();
    if (!s_ev) {
        return;
    }
    ui_ev_t e = {.t = t, .a = a, .b = 0};
    xQueueSend(s_ev, &e, 0);
}

void ui_enc_turn(int step)
{
    ui_post_enc(UI_EV_ENC_TURN, step);
}

void ui_enc_clicks(int n)
{
    ui_post_enc(UI_EV_ENC_CLICKS, n);
}

void ui_enc_long(void)
{
    ui_post_enc(UI_EV_ENC_LONG, 0);
}

/* extra buttons / IR remote: same actions in every source (radio, SD, FM, BT, DLNA) */
void ui_remote(ui_remote_t act)
{
    ui_post_enc(UI_EV_REMOTE, (int)act);
}

void ui_ir_act(const char *act)
{
    if (!act || !act[0]) {
        return;
    }
    ui_ev_ensure();
    if (!s_ev) {
        return;
    }
    strlcpy(s_ir_cmd, act, sizeof(s_ir_cmd));
    ui_ev_t e = {.t = UI_EV_IR_CMD, .a = 0, .b = 0};
    xQueueSend(s_ev, &e, 0);
}

static void handle_remote(int act)
{
    static int s_mute_vol = -1;
    ui_note_action();
    if (act != UI_RC_MUTE && act != UI_RC_VOLUP && act != UI_RC_VOLDOWN) {
        /* any other key keeps the mute */
    } else if (act != UI_RC_MUTE && s_mute_vol >= 0) {
        s_mute_vol = -1;  /* volume keys end the mute */
    }
    switch (act) {
    case UI_RC_PLAYPAUSE:
        main_pp();
        break;
    case UI_RC_PLAY:
        if (!player_is_playing()) {
            main_pp();
        }
        break;
    case UI_RC_STOP:
        main_stop();
        break;
    case UI_RC_NEXT:
        main_skip(1);
        break;
    case UI_RC_PREV:
        main_skip(-1);
        break;
    case UI_RC_VOLUP:
        enc_vol(2);  /* +4% (enc_vol steps by 2%) */
        break;
    case UI_RC_VOLDOWN:
        enc_vol(-2);
        break;
    case UI_RC_MUTE:
        if (s_mute_vol >= 0) {
            player_set_volume(s_mute_vol);
            s_mute_vol = -1;
        } else {
            s_mute_vol = player_volume();
            player_set_volume(0);
        }
        if (bt_is_on()) {
            bt_set_volume(player_volume());
        }
        break;
    case UI_RC_HOME:
        go_home();
        break;
    case UI_RC_MENU:
        handle_enc_long();
        return;
    case UI_RC_ENC_LEFT:
        handle_enc_turn(-1);
        return;
    case UI_RC_ENC_RIGHT:
        handle_enc_turn(1);
        return;
    case UI_RC_ENC_CLICK:
        handle_enc_clicks(1);
        return;
    case UI_RC_BRIGHTUP:
    case UI_RC_BRIGHTDOWN: {
        settings_t *s = settings_get();
        int v = s->brightness + (act == UI_RC_BRIGHTUP ? 10 : -10);
        s->brightness = v < 10 ? 10 : (v > 100 ? 100 : v);
        display_set_brightness(s->brightness);  /* saved with the next settings save */
        break;
    }
    default:
        return;
    }
    ui_redraw();
}

/* IR: 1 when the screen has a cursor (menu, lists, tabs with focus). There the
 * prev/next keys move the cursor and play/playpause confirm (Enter) instead of
 * switching stations / toggling playback. */
static int ir_cursor_ctx(void)
{
    if (s_saver) {
        return 0;
    }
    if (s_wf && setup_picker()) {
        return 1;
    }
    if (s_setup_ap) {
        return s_ap_mode >= 1;
    }
    switch (s_mode) {
    case UI_MENU:
    case UI_LIST:
    case UI_SD:
    case UI_DLNA:
    case UI_CLOCK:
    case UI_WEATHER:
    case UI_SEARCH:
        return 1;
    case UI_MAIN:
        return s_enc_aux == 1;  /* browse mode (double click) */
    case UI_YA:
    case UI_AU:
    case UI_JA:
        return s_enc_aux == ENC_AUX_BTN || ya_list_open();
    default:
        return 0;
    }
}

/* IR "back": one level up - leave an edit / sub-mode first, then the screen. */
static void ir_back(void)
{
    ui_note_action();
    if (s_saver) {
        return;
    }
    if (s_wf && setup_picker()) {
        wf_back();
    } else if (s_setup_ap) {
        if (s_ap_mode > 0) {
            s_ap_mode--;
        } else {
            go_home();
        }
    } else if (s_mode == UI_MENU) {
        open_menu();  /* back to the screen the menu was opened from */
    } else if (s_mode == UI_SEARCH && s_search_edit) {
        s_search_edit = 0;
    } else if (s_mode == UI_CLOCK && s_clock_edit) {
        s_clock_edit = 0;
    } else if (s_mode == UI_DLNA && !dlna_on_servers()) {
        dlna_go_up();  /* parent folder; from the top folder - the server list */
    } else if (ya_list_open()) {
        s_ya_list = 0;
    } else if (s_enc_aux) {
        s_enc_aux = 0;
    } else if (s_mode != UI_MAIN) {
        if (s_mode == UI_CLOCK) {
            settings_save_alarm();
        }
        go_home();
    }
    ui_redraw();
}

static void handle_ir_cmd(void)
{
    char a[28];
    strlcpy(a, s_ir_cmd, sizeof(a));
    if (!a[0]) {
        return;
    }
    if (!strcmp(a, "back")) {
        ir_back();
        return;
    }
    if (!strcmp(a, "sleep")) {  /* sleep timer: off -> 15 -> 30 -> 60 -> 90 -> 120 -> off */
        sleep_cycle();
        s_need_draw = 1;
        return;
    }
    if (!strcmp(a, "ok")) {
        handle_remote(UI_RC_ENC_CLICK);
        return;
    }
    if (ir_cursor_ctx()) {
        if (!strcmp(a, "prev")) {
            handle_remote(UI_RC_ENC_LEFT);
            return;
        }
        if (!strcmp(a, "next")) {
            handle_remote(UI_RC_ENC_RIGHT);
            return;
        }
        if (!strcmp(a, "playpause") || !strcmp(a, "play")) {
            handle_remote(UI_RC_ENC_CLICK);
            return;
        }
    }
    if (!strcmp(a, "playpause")) {
        handle_remote(UI_RC_PLAYPAUSE);
        return;
    }
    if (!strcmp(a, "play")) {
        handle_remote(UI_RC_PLAY);
        return;
    }
    if (!strcmp(a, "stop")) {
        handle_remote(UI_RC_STOP);
        return;
    }
    if (!strcmp(a, "next")) {
        handle_remote(UI_RC_NEXT);
        return;
    }
    if (!strcmp(a, "prev")) {
        handle_remote(UI_RC_PREV);
        return;
    }
    if (!strcmp(a, "volup")) {
        handle_remote(UI_RC_VOLUP);
        return;
    }
    if (!strcmp(a, "voldown")) {
        handle_remote(UI_RC_VOLDOWN);
        return;
    }
    if (!strcmp(a, "mute")) {
        handle_remote(UI_RC_MUTE);
        return;
    }
    if (!strcmp(a, "home")) {
        handle_remote(UI_RC_HOME);
        return;
    }
    if (!strcmp(a, "menu")) {
        handle_remote(UI_RC_MENU);
        return;
    }
    if (!strcmp(a, "enc_left")) {
        handle_remote(UI_RC_ENC_LEFT);
        return;
    }
    if (!strcmp(a, "enc_right")) {
        handle_remote(UI_RC_ENC_RIGHT);
        return;
    }
    if (!strcmp(a, "enc_click")) {
        handle_remote(UI_RC_ENC_CLICK);
        return;
    }
    if (!strcmp(a, "enc_long")) {
        handle_remote(UI_RC_MENU);
        return;
    }
    if (!strcmp(a, "brightup")) {
        handle_remote(UI_RC_BRIGHTUP);
        return;
    }
    if (!strcmp(a, "brightdown")) {
        handle_remote(UI_RC_BRIGHTDOWN);
        return;
    }
    ui_note_action();
    if (!strncmp(a, "tab:", 4)) {
        const char *n = a + 4;
        if (!strcmp(n, "main") || !strcmp(n, "home")) {
            go_home();
        } else if (!strcmp(n, "menu") || !strcmp(n, "tabs")) {
            open_menu();
        } else if (!strcmp(n, "nexttab")) {
            go_next_tab();
        } else if (!strcmp(n, "prevtab")) {
            go_prev_tab();
        } else if (!strcmp(n, "list")) {
            enter_mode(UI_LIST);
        } else if (!strcmp(n, "sd")) {
            enter_mode(UI_SD);
        } else if (!strcmp(n, "dlna")) {
            enter_mode(UI_DLNA);
        } else if (!strcmp(n, "fm")) {
            enter_mode(UI_FM);
        } else if (!strcmp(n, "bt")) {
            enter_mode(UI_BT);
        } else if (!strcmp(n, "yandex")) {
            enter_mode(UI_YA);
        } else if (!strcmp(n, "audius")) {
            enter_mode(UI_AU);
        } else if (!strcmp(n, "jamendo")) {
            enter_mode(UI_JA);
        } else if (!strcmp(n, "clock")) {
            enter_mode(UI_CLOCK);
        } else if (!strcmp(n, "weather")) {
            enter_mode(UI_WEATHER);
        } else if (!strcmp(n, "search")) {
            enter_mode(UI_SEARCH);
        }
        s_need_draw = 1;
        return;
    }
    if (!strncmp(a, "src:", 4)) {
        const char *s = a + 4;
        if (!strcmp(s, "stream")) {
            player_source_power(SRC_STREAM, true);
        } else if (!strcmp(s, "sd")) {
            player_source_power(SRC_SD, true);
        } else if (!strcmp(s, "dlna")) {
            player_source_power(SRC_DLNA, true);
        } else if (!strcmp(s, "fm")) {
            player_source_power(SRC_FM, true);
        } else if (!strcmp(s, "bt")) {
            player_source_power(SRC_BT, true);
        } else if (!strcmp(s, "yandex")) {
            player_source_power(SRC_YANDEX, true);
        } else if (!strcmp(s, "audius")) {
            player_source_power(SRC_AUDIUS, true);
        } else if (!strcmp(s, "jamendo")) {
            player_source_power(SRC_JAMENDO, true);
        }
        s_need_draw = 1;
        return;
    }
    if (!strncmp(a, "station:", 8)) {
        player_play_index(atoi(a + 8));
        enter_mode(UI_MAIN);
        s_need_draw = 1;
        return;
    }
}

static void ui_drain_input(void)
{
    ui_ev_t e;
    while (s_ev && xQueueReceive(s_ev, &e, 0) == pdTRUE) {
        if (e.t == UI_EV_TAP) {
            ui_on_tap(e.a, e.b);
        } else if (e.t == UI_EV_SWIPE) {
            ui_on_swipe(e.a);
        } else if (e.t == UI_EV_ENC_TURN) {
            handle_enc_turn(e.a);
        } else if (e.t == UI_EV_ENC_CLICKS) {
            handle_enc_clicks(e.a);
        } else if (e.t == UI_EV_ENC_LONG) {
            handle_enc_long();
        } else if (e.t == UI_EV_REMOTE) {
            handle_remote(e.a);
        } else if (e.t == UI_EV_IR_CMD) {
            handle_ir_cmd();
        } else if (e.t == UI_EV_WEB_ACT) {
            int was = s_saver;
            ui_note_action();
            if (was) {
                go_home();
            }
        }
    }
}

/* The source was switched somewhere else (web page, IR, MQTT, alarm) while the screen
 * still shows the tab of the old one: e.g. FM on from the web opens the FM tab, a station
 * picked on the web afterwards started the stream but the FM tab stayed on the display. */
static void ui_follow_source(void)
{
    static int inited;
    static play_source_t last;
    play_source_t src = player_source();
    if (!inited) {
        inited = 1;
        last = src;
        return;
    }
    if (src == last) {
        return;
    }
    last = src;
    if (s_setup_ap || s_saver || (src != SRC_STREAM && src != SRC_SD)) {
        return;
    }
    if ((s_mode == UI_FM && src != SRC_FM) || (s_mode == UI_BT && src != SRC_BT) ||
        (s_mode == UI_DLNA && src != SRC_DLNA) || (s_mode == UI_YA && src != SRC_YANDEX) ||
        (s_mode == UI_AU && src != SRC_AUDIUS) || (s_mode == UI_JA && src != SRC_JAMENDO)) {
        go_home();
    }
}

/* UI task only: the tab list must not change in the middle of a drawing */
static void ui_services_tick(void)
{
    static uint32_t last;
    uint32_t off = g_nr_svc_off;
    if (off == last) {
        return;
    }
    last = off;
    s_tab_cnt = 0;
    s_menu_sel = 0;
    if (!mode_avail(s_mode)) {
        go_home();
    }
    s_need_draw = 1;
}

static void ui_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "task core %d", xPortGetCoreID());
    int last_sec = -2;
    int last_ctick = -2;
    TickType_t last_weather = 0;
    for (;;) {
        if (s_ui_paused) {
            ui_drain_input();
            vTaskDelay(pdMS_TO_TICKS(40));
            continue;
        }
        ui_services_tick();
        ui_drain_input();
        ui_follow_source();
        int fm_vu_off = ui_fm_vu_off();
        {
            static int last_fm_vu_off = -1;
            if (fm_vu_off != last_fm_vu_off) {
                last_fm_vu_off = fm_vu_off;
                display_set_vu_off(fm_vu_off);
                s_need_draw = 1;
            }
        }
        ui_alarm_tick();
        alarm_ramp_tick();
        ui_sleep_tick();
        ui_chime_tick();
        TickType_t now_t = xTaskGetTickCount();
        if ((s_enc_aux == 3 && now_t - s_enc_aux_at > pdMS_TO_TICKS(5000)) ||
            (s_enc_aux == ENC_AUX_BTN && now_t - s_enc_aux_at > pdMS_TO_TICKS(ENC_AUX_BTN_MS))) {
            s_enc_aux = 0;
            s_need_draw = 1;
        }
        if (s_saver_enabled && !s_setup_ap && !s_saver &&
            xTaskGetTickCount() - s_last_action >= pdMS_TO_TICKS(60000)) {
            s_saver = 1;
            s_saver_page = 0;
            s_saver_at = xTaskGetTickCount();
            s_need_draw = 1;
        }
        if (s_saver || (s_saver_enabled && !s_setup_ap &&
                        xTaskGetTickCount() - s_last_action >= pdMS_TO_TICKS(45000))) {
            saver_art_tick();
        }
        {
            static TickType_t perf_at;
            if (xTaskGetTickCount() - perf_at >= pdMS_TO_TICKS(60000)) {
                perf_at = xTaskGetTickCount();
                display_perf_log();
            }
        }
        int sec = clock_second();
        /* the clocks' own redraw tick: every second, or once a minute with seconds off */
        int ctick = clock_show_seconds() ? sec : clock_minute_of_day();
        if (s_setup_ap && !s_wf && !s_touch_hold && !s_need_draw) {
            static TickType_t last_ap_vu;
            static char last_ap_tk[160];
            TickType_t now = xTaskGetTickCount();
            if (last_ap_vu == 0 || now - last_ap_vu >= pdMS_TO_TICKS(100)) {
                int vl = 0, vr = 0;
                player_vu_take(&vl, &vr);
                char tk[160] = {0};
                if (s_mode == UI_FM) {
                    const char *rds = fm_rds();
                    strlcpy(tk, (rds && rds[0]) ? rds : "", sizeof(tk));
                } else if (s_mode == UI_BT) {
                    if (bt_artist()[0] && bt_title()[0]) {
                        snprintf(tk, sizeof(tk), "%s - %s", bt_artist(), bt_title());
                    } else {
                        strlcpy(tk, bt_title(), sizeof(tk));
                    }
                } else if (s_mode == UI_SD && s_sd_sel >= 0) {
                    strlcpy(tk, sd_file_title(s_sd_sel), sizeof(tk));
                }
                /* FM VU off: no 10 Hz frame flush, only when the text changes */
                if (!fm_vu_off || strcmp(last_ap_tk, tk) != 0) {
                    last_ap_vu = now;
                    strlcpy(last_ap_tk, tk, sizeof(last_ap_tk));
                    display_refresh_vu(vl, vr, player_is_playing() || fm_is_on(), tk);
                }
            }
        }
        if (s_mode == UI_MAIN && !s_setup_ap && !s_saver && !s_touch_hold && !s_need_draw) {
            static TickType_t last_vu;
            TickType_t now = xTaskGetTickCount();
            char track[160];
            main_track(track, sizeof(track));
            static char last_tk[160];
            /* 10 frames/s; down to 5 when a heavy stream leaves too little CPU for a frame */
            static TickType_t vu_period = pdMS_TO_TICKS(100);
            int due = last_vu == 0 || now - last_vu >= vu_period;
            if (due && fm_vu_off) {
                /* FM VU off: the full-frame flush every 100 ms (QSPI 32 MHz, 3rd
                 * harmonic 96 MHz) is heard as noise in FM; redraw only when the
                 * track line text changes */
                due = strcmp(last_tk, track) != 0;
            }
            if (due) {
                last_vu = now;
                strlcpy(last_tk, track, sizeof(last_tk));
                int vl = 0;
                int vr = 0;
                player_vu_take(&vl, &vr);
                display_refresh_vu(vl, vr, player_is_playing(), track);
                vu_period = (xTaskGetTickCount() - now) * 2;
                if (vu_period < pdMS_TO_TICKS(100)) {
                    vu_period = pdMS_TO_TICKS(100);
                } else if (vu_period > pdMS_TO_TICKS(200)) {
                    vu_period = pdMS_TO_TICKS(200);
                }
            }
        }
        static TickType_t last_draw_at;
        int draw_wait = 0;
        if (s_need_draw && player_source() == SRC_FM && fm_is_on()) {
            /* FM + encoder turning: each redraw is a full QSPI frame (32 MHz,
             * 3rd harmonic 96 MHz) heard as noise. At most 5 frames/s while
             * turning, the last state is drawn 150 ms after the last detent. */
            TickType_t now = xTaskGetTickCount();
            int turning = s_enc_turn_at && now - s_enc_turn_at < pdMS_TO_TICKS(150);
            draw_wait = turning && now - last_draw_at < pdMS_TO_TICKS(200);
        }
        if (s_need_draw) {
            if (!draw_wait) {
                ui_draw_now();
                last_draw_at = xTaskGetTickCount();
                last_sec = sec;
                last_ctick = ctick;
                ui_drain_input();
            }
        } else if (s_saver && !s_touch_hold) {
            static int last_saver_page = -1;
            TickType_t dur = saver_page_ticks(s_saver_page);
            if (s_saver_at == 0 || xTaskGetTickCount() - s_saver_at >= dur ||
                last_saver_page != s_saver_page || ctick != last_ctick) {
                last_saver_page = s_saver_page;
                last_sec = sec;
                last_ctick = ctick;
                ui_draw_now();
            }
        } else if (s_mode == UI_FM && !s_touch_hold) {
            static char last_rds[48];
            const char *rds = fm_rds();
            if (!rds) {
                rds = "";
            }
            if (strcmp(last_rds, rds) != 0) {
                strlcpy(last_rds, rds, sizeof(last_rds));
                ui_draw_now();
            }
        } else if (s_mode == UI_MAIN && !s_setup_ap && !s_touch_hold && sec >= 0 && sec != last_sec) {
            last_sec = sec;
            char ip[24] = {0};
            char tbuf[16];
            char dbuf[16];
            char wday[24];
            wifi_sta_ip(ip, sizeof(ip));
            clock_format_hm(tbuf, sizeof(tbuf));
            clock_format_date(dbuf, sizeof(dbuf));
            clock_format_weekday_short(wday, sizeof(wday));
            char media[32];
            ui_media_label(media, sizeof(media), 1);
            display_set_track_progress(main_track_progress());
            display_refresh_time(tbuf, dbuf, wday, ip,
                                 player_is_playing() && player_source() != SRC_FM && player_source() != SRC_BT,
                                 player_buffer_percent(), media);
        } else if (svc_mode(s_mode) && !s_touch_hold && sec >= 0 && sec != last_sec) {
            last_sec = sec;  /* status, track and progress come from HA / the stream */
            ui_draw_now();
        } else if (s_mode == UI_WEATHER && !s_touch_hold &&
                   xTaskGetTickCount() - last_weather >= pdMS_TO_TICKS(5000)) {
            last_weather = xTaskGetTickCount();
            ui_draw_now();
        } else if (s_mode == UI_CLOCK && !s_touch_hold && ctick >= 0 && ctick != last_ctick) {
            last_sec = sec;
            last_ctick = ctick;
            ui_draw_now();
        }
        {
            int on_wx = s_saver ? s_saver_page : (s_mode == UI_WEATHER);
            static TickType_t last_arm;
            TickType_t now = xTaskGetTickCount();
            if (last_arm == 0 || now - last_arm >= pdMS_TO_TICKS(1000)) {
                last_arm = now;
                weather_clip_arm();
            }
            if (on_wx && !s_touch_hold && !s_need_draw) {
                (void)display_weather_clip_tick();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void ui_start_setup_ap(void)
{
    s_setup_ap = 1;
    s_setup_pick = pick_step(3, 1);  /* first tile present in this kit */
    s_ap_mode = 0;
    s_ap_i = 0;
    s_saver_enabled = 0;
    s_mode = UI_MAIN;
    display_set_ap_layout(1);
    s_need_draw = 1;
    ui_start();
}

void ui_start(void)
{
    ui_ev_ensure();
    s_last_action = xTaskGetTickCount();
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(
        ui_task, "ui", 24576, NULL, NR_PRIO_UI, NULL, NR_CORE_UI,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "task create failed heap int=%u psram=%u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    }
}
