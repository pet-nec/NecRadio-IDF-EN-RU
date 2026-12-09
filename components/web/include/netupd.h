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
