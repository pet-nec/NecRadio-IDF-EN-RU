#include "crash_note.h"

#include "esp_attr.h"
#include "esp_system.h"

#include <stdio.h>
#include <string.h>

/* Survives a software reset, a panic and the interrupt watchdog. A power cut
 * may wipe it; the magic rejects whatever was left in RTC RAM. */
#define CRASH_MAGIC 0x4E524352u

typedef struct {
    uint32_t magic;
    char where[96];
} crash_rtc_t;

RTC_NOINIT_ATTR static crash_rtc_t s_rtc;
static char s_text[192];

static const char *reason_name(esp_reset_reason_t r)
{
    switch (r) {
    case ESP_RST_POWERON: return "power-on";
    case ESP_RST_EXT: return "external pin";
    case ESP_RST_SW: return "software restart";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT: return "other watchdog";
    case ESP_RST_DEEPSLEEP: return "deep sleep";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_SDIO: return "SDIO";
    default: return "unknown";
    }
}

void crash_note_init(void)
{
    esp_reset_reason_t reason = esp_reset_reason();
    bool marked = s_rtc.magic == CRASH_MAGIC && s_rtc.where[0];
    if (!marked) {
        snprintf(s_text, sizeof(s_text), "Last reset: %s", reason_name(reason));
    } else if (reason == ESP_RST_POWERON) {
        snprintf(s_text, sizeof(s_text),
                 "Last reset: power-on (previous note: %s)", s_rtc.where);
    } else {
        snprintf(s_text, sizeof(s_text),
                 "Last reset: %s while %s", reason_name(reason), s_rtc.where);
    }
    s_rtc.magic = CRASH_MAGIC;
    s_rtc.where[0] = 0;
}

void crash_note_set(const char *where)
{
    s_rtc.magic = CRASH_MAGIC;
    if (!where) {
        s_rtc.where[0] = 0;
        return;
    }
    snprintf(s_rtc.where, sizeof(s_rtc.where), "%s", where);
}

void crash_note_clear(void)
{
    s_rtc.magic = CRASH_MAGIC;
    s_rtc.where[0] = 0;
}

const char *crash_note_text(void)
{
    return s_text[0] ? s_text : "Last reset: (not recorded)";
}
