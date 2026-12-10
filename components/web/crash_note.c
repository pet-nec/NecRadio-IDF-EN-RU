#include "crash_note.h"

#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_cpu_utils.h"
#include "esp_debug_helpers.h"
#include "esp_private/panic_internal.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/xtensa_context.h"

#include <inttypes.h>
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
static char s_text[480];

/* Panic details, written by the panic handler. The console is off on these
 * builds, so this is the only record of a Guru Meditation. */
#define PANIC_MAGIC 0x4E525043u
#define PANIC_BT_N 12

typedef struct {
    uint32_t magic;
    char reason[48];
    char task[16];
    char abort_msg[64];
    uint32_t addr;
    uint32_t bt[PANIC_BT_N];
    uint8_t bt_n;
    uint8_t core;
} panic_rtc_t;

RTC_NOINIT_ATTR static panic_rtc_t s_panic;

static void IRAM_ATTR copy_str(char *dst, const char *src, size_t n)
{
    size_t i = 0;
    if (src) {
        for (; i + 1 < n && src[i]; i++) {
            dst[i] = src[i];
        }
    }
    dst[i] = 0;
}

void __real_esp_panic_handler(panic_info_t *info);

void IRAM_ATTR __wrap_esp_panic_handler(panic_info_t *info)
{
    s_panic.magic = 0;
    copy_str(s_panic.reason, info ? info->reason : NULL, sizeof(s_panic.reason));
    copy_str(s_panic.abort_msg, g_panic_abort_details, sizeof(s_panic.abort_msg));
    s_panic.core = info ? (uint8_t)info->core : 0;
    s_panic.addr = info ? (uint32_t)info->addr : 0;
    TaskHandle_t cur = info ? xTaskGetCurrentTaskHandleForCore(info->core) : NULL;
    copy_str(s_panic.task, cur ? pcTaskGetName(cur) : "?", sizeof(s_panic.task));
    s_panic.bt_n = 0;
    if (info && info->frame) {
        const XtExcFrame *xf = (const XtExcFrame *)info->frame;
        esp_backtrace_frame_t fr = {.pc = xf->pc, .sp = xf->a1, .next_pc = xf->a0, .exc_frame = (void *)xf};
        s_panic.bt[s_panic.bt_n++] = esp_cpu_process_stack_pc(fr.pc);
        while (s_panic.bt_n < PANIC_BT_N && fr.next_pc != 0 && esp_backtrace_get_next_frame(&fr)) {
            s_panic.bt[s_panic.bt_n++] = esp_cpu_process_stack_pc(fr.pc);
        }
    }
    s_panic.magic = PANIC_MAGIC;
    __real_esp_panic_handler(info);
}

static void append_panic(void)
{
    if (s_panic.magic != PANIC_MAGIC) {
        return;
    }
    size_t n = strlen(s_text);
    n += (size_t)snprintf(s_text + n, sizeof(s_text) - n, " | %s, core %u, task %s, addr 0x%08" PRIx32,
                          s_panic.reason, (unsigned)s_panic.core, s_panic.task, s_panic.addr);
    if (n < sizeof(s_text) && s_panic.abort_msg[0]) {
        n += (size_t)snprintf(s_text + n, sizeof(s_text) - n, ", %s", s_panic.abort_msg);
    }
    if (n < sizeof(s_text) && s_panic.bt_n) {
        n += (size_t)snprintf(s_text + n, sizeof(s_text) - n, " | bt");
        for (int i = 0; i < s_panic.bt_n && i < PANIC_BT_N && n < sizeof(s_text); i++) {
            n += (size_t)snprintf(s_text + n, sizeof(s_text) - n, " 0x%08" PRIx32, s_panic.bt[i]);
        }
    }
}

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
    if (reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT || reason == ESP_RST_TASK_WDT ||
        reason == ESP_RST_WDT) {
        append_panic();
    }
    s_panic.magic = 0;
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
