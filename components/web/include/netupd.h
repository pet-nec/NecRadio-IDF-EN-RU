#pragma once

#include <stdbool.h>
#include <stddef.h>

/* Firmware update from a LAN folder served over HTTP (see netupd.c). */
void netupd_start(void);
void netupd_set_url(const char *url);
void netupd_check_now(void);
/* false if no update is available or an install is already running */
bool netupd_install(void);
/* state for the web page; also triggers a fresh check when the last one is stale */
void netupd_json(char *out, size_t n);

/* The radio still has the old flash layout (3 MB app slots, not 5 MB). Newer images
 * do not fit there, so it needs one USB reflash with the web flasher. */
bool netupd_layout_old(void);
/* web flasher address shown with that notice */
#define NETUPD_FLASHER_URL "https://pet-nec.github.io/NecRadio-IDF-EN-RU/"
