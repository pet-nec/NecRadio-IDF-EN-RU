#pragma once
/* Interface language. The flasher writes NR_LANG_EN into kit_config.h; at run time it is
 * g_kit.lang_en (kept in NVS, so a universal update bin keeps each kit's language).
 * TR("по-русски", "in English") picks one string at run time: it is an expression, not a
 * literal (no "a" TR(..) concatenation, no static initialisers). */
#include "kit_cfg.h"

#define TR(ru, en) (g_kit.lang_en ? (en) : (ru))
#define NR_LANG_CODE (g_kit.lang_en ? "en" : "ru")
