#pragma once

#include <stdbool.h>
#include <stddef.h>

void ui_media_label(char *buf, size_t n, int compact);
void ui_start(void);
void ui_start_setup_ap(void);
void ui_enter_bt(void);
void ui_enter_ya(void);
void ui_enter_au(void);
void ui_enter_ja(void);
void ui_enter_fm(void);
void ui_enter_dlna(void);
void ui_enter_weather(void);
void ui_draw_now(void);
void ui_redraw(void);
void ui_pause(bool on);  /* stop all UI drawing (touch calibration screen) */
/* touch driver hands over its 4-point calibration (setup AP settings tile) */
void ui_set_touch_cal(void (*start)(void), bool (*calibrated)(void));
void ui_touch_hold(int down);
void ui_set_screensaver(int enabled);
void ui_post_tap(int x, int y);
void ui_post_swipe(int dir);
int ui_on_tap(int x, int y);
void ui_on_swipe(int dir);
void ui_enc_turn(int step);
void ui_enc_clicks(int n);
void ui_enc_click(void);
void ui_enc_long(void);
typedef enum {
    UI_RC_NONE = 0,
    UI_RC_PLAYPAUSE,
    UI_RC_PLAY,
    UI_RC_STOP,
    UI_RC_NEXT,
    UI_RC_PREV,
    UI_RC_VOLUP,
    UI_RC_VOLDOWN,
    UI_RC_MUTE,
    UI_RC_HOME,
    UI_RC_MENU,
    UI_RC_ENC_LEFT,
    UI_RC_ENC_RIGHT,
    UI_RC_ENC_CLICK,
    UI_RC_BRIGHTUP,
    UI_RC_BRIGHTDOWN,
} ui_remote_t;
void ui_remote(ui_remote_t act);  /* from extra buttons / IR remote (any task) */
void ui_ir_act(const char *act);  /* learned IR: playpause, tab:, src:, station:N */
void ui_note_action(void);
void ui_web_activity(void);  /* web click/move: wake screensaver, go home */
bool ui_screensaver_on(void);
bool ui_touch_enabled(void);
void ui_alarm_tick(void);
/* sleep timer: off (sound stops, screen dark) after `minutes`, 0 = cancel; any task */
void ui_sleep_set(int minutes);
int ui_sleep_left_s(void);  /* 0 = not running */
