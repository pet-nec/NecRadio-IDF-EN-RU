/* After a power cut the panel shows random memory, and nobody drives the backlight pin
 * until the program starts (about a second). Hold it low from the first instructions of
 * the bootloader; display_boot_screen() lights it together with the title. */
#include <stdint.h>

#include "esp_rom_gpio.h"
#include "kit_config.h"
#include "soc/gpio_reg.h"
#include "soc/gpio_sig_map.h"
#include "soc/soc.h"

#if defined(NEC_BOARD_JC3248)
#define BOOT_BL_PIN 1 /* soldered on the board, see board_jc3248.h */
#elif defined(NEC_BOARD_S3DEVKIT) && !KIT_UNIVERSAL
/* a universal image learns its pins from NVS later: do not guess here */
#if defined(BL_PIN)
#define BOOT_BL_PIN BL_PIN
#else
#define BOOT_BL_PIN 1 /* default of board_s3devkit.h */
#endif
#else
#define BOOT_BL_PIN (-1)
#endif

/* The bootloader is written only over USB, never by a web update. netupd.c looks this mark
 * up in flash and compares it with components/web/usb_notice.json: a lower number means
 * the radio still needs the USB flash that release asked for. */
#define STR2(x) #x
#define STR(x) STR2(x)
static const char s_usb_mark[] __attribute__((used)) = "NRUSBLVL=" STR(NR_USB_LEVEL) ";";

/* makes the linker keep this file */
void bootloader_hooks_include(void)
{
}

/* Runs before .bss, flash and clocks are set up: registers and ROM calls only. */
void bootloader_before_init(void)
{
    __asm__ volatile("" : : "r"(s_usb_mark)); /* referenced, so the linker keeps it */
    const int pin = BOOT_BL_PIN;
    if (pin < 0) {
        return;
    }
    const uint32_t bit = 1UL << (pin & 31);
    REG_WRITE(pin < 32 ? GPIO_OUT_W1TC_REG : GPIO_OUT1_W1TC_REG, bit);
    esp_rom_gpio_connect_out_signal((uint32_t)pin, SIG_GPIO_OUT_IDX, false, false);
    esp_rom_gpio_pad_select_gpio((uint32_t)pin);
    REG_WRITE(pin < 32 ? GPIO_ENABLE_W1TS_REG : GPIO_ENABLE1_W1TS_REG, bit);
}
