#pragma once

/* Call once at boot, before the web server starts. */
void crash_note_init(void);
/* Remember what is in progress. A later reset shows this text on the web page. */
void crash_note_set(const char *where);
void crash_note_clear(void);
const char *crash_note_text(void);
