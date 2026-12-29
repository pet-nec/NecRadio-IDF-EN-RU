#include "display_spi.h"

#include "board.h"

#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <math.h>
#include <string.h>

#if defined(PANEL_SPI)

static const char *TAG = "lcdspi";

#define LCD_HOST SPI2_HOST
#define SPI_ROWS 8

/* 180 degrees = mirror both axes. ST7789 240x240 has 240x320 of RAM:
 * mirrored rows start at line 80. */
static int s_rot180 = KIT_ROTATE180;

static uint8_t madctl_now(void)
{
    return (uint8_t)(PANEL_MADCTL ^ (s_rot180 ? 0xC0 : 0x00));
}

static int panel_y_off(void)
{
    if (KIT_DISP == KDISP_ST7789_240x240) {
        return s_rot180 ? 80 : 0;
    }
    return 0;
}

#define SPI_PX_BYTES (KIT_PANEL_18BIT ? 3 : 2)
static uint8_t *s_be;

static void wr(spi_device_handle_t spi, int dc, const void *buf, int bits)
{
    gpio_set_level(TFT_DC, dc);
    spi_transaction_t t = {
        .length = (size_t)bits,
    };
    if (bits <= 32) {
        /* commands and window bounds: inside the descriptor. The UI task stack is in PSRAM,
         * so a pointer to it made the driver allocate a DMA copy for every single byte. */
        t.flags = SPI_TRANS_USE_TXDATA;
        memcpy(t.tx_data, buf, (size_t)(bits + 7) / 8);
    } else {
        t.tx_buffer = buf;
    }
    esp_err_t err = spi_device_polling_transmit(spi, &t);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "send %d bits: %s", bits, esp_err_to_name(err));
    }
}

/* TFT, touch and SD share this bus. CS is GPIO, not spics, so it must not go
 * low until this device owns the bus, and it must stay owned until CS rises.
 * Otherwise an SD read (the weather clip) clocks in while the panel is selected
 * and the JPEG never decodes.
 * The idle level of SCK differs too: touch and SD are SPI mode 0 (low), ST7789 / ST7796
 * mode 3 (high). The driver switches it only when a transfer starts. With CS already low
 * the panel took that edge for a clock bit and lost the command - always the first one
 * after a touch read, CASET: the whole frame poured into the VU column, or the VU bars
 * became a line across the screen. One byte with CS high switches the level first. */
static void cs_begin(spi_device_handle_t spi)
{
    spi_device_acquire_bus(spi, portMAX_DELAY);
    if (PANEL_SPI_MODE != 0) {
        const uint8_t nop = 0x00;
        wr(spi, 0, &nop, 8);
    }
    gpio_set_level(TFT_CS, 0);
}

static void cs_end(spi_device_handle_t spi)
{
    gpio_set_level(TFT_CS, 1);
    spi_device_release_bus(spi);
}

static void cmd(spi_device_handle_t spi, uint8_t c)
{
    cs_begin(spi);
    wr(spi, 0, &c, 8);
    cs_end(spi);
}

static void cmdn(spi_device_handle_t spi, uint8_t c, const uint8_t *d, int n)
{
    cs_begin(spi);
    wr(spi, 0, &c, 8);
    if (n > 0) {
        wr(spi, 1, d, n * 8);
    }
    cs_end(spi);
}

static void cmd1(spi_device_handle_t spi, uint8_t c, uint8_t d)
{
    cmdn(spi, c, &d, 1);
}

void display_spi_set_rot180(spi_device_handle_t spi, int on)
{
    s_rot180 = on ? 1 : 0;
    if (spi) {
        cmd1(spi, 0x36, madctl_now());
    }
}

/* Exactly what Arduino_GFX (NecRadio Universal, "type1") sends: the extended power
 * commands CF/ED/E8/CB/F7/EA, its VCOM / power values, sleep-out at the end.
 * The generic Adafruit-style list left some 2.4" clone modules white. */
static void ili9341_init(spi_device_handle_t spi)
{
    static const uint8_t cf[] = {0x00, 0xC1, 0x30};
    static const uint8_t ed[] = {0x64, 0x03, 0x12, 0x81};
    static const uint8_t e8[] = {0x85, 0x00, 0x78};
    static const uint8_t cb[] = {0x39, 0x2C, 0x00, 0x34, 0x02};
    static const uint8_t ea[] = {0x00, 0x00};
    static const uint8_t c5[] = {0x30, 0x30};
    static const uint8_t b1[] = {0x00, 0x1A};
    static const uint8_t b6[] = {0x08, 0x82, 0x27};
    if (TFT_RST < 0) {
        cmd(spi, 0x01);  /* software reset only without a reset line */
        vTaskDelay(pdMS_TO_TICKS(150));
    }
    cmdn(spi, 0xCF, cf, 3);
    cmdn(spi, 0xED, ed, 4);
    cmdn(spi, 0xE8, e8, 3);
    cmdn(spi, 0xCB, cb, 5);
    cmd1(spi, 0xF7, 0x20);
    cmdn(spi, 0xEA, ea, 2);
    cmd1(spi, 0xC0, 0x10);
    cmd1(spi, 0xC1, 0x00);
    cmdn(spi, 0xC5, c5, 2);
    cmd1(spi, 0xC7, 0xB7);
    cmd1(spi, 0x3A, 0x55);
    cmdn(spi, 0xB1, b1, 2);
    cmdn(spi, 0xB6, b6, 3);
    cmd1(spi, 0xF2, 0x00);
    cmd1(spi, 0x26, 0x01);
    cmd(spi, 0x11);
    vTaskDelay(pdMS_TO_TICKS(150));
    cmd(spi, 0x29);
    cmd(spi, (PANEL_IPS ^ KIT_INVERT) ? 0x21 : 0x20);  /* INVON / INVOFF (board_panel.h + flasher) */
    cmd1(spi, 0x36, madctl_now());
    vTaskDelay(pdMS_TO_TICKS(20));
}


/* Arduino_GFX ili9488_init_operations + COLMOD 0x66. SPI ILI9488 has no RGB565
 * (0x55): the bus is 18-bit, 3 bytes/pixel. 16-bit writes look like noise/wrong colours. */
static void ili9488_init(spi_device_handle_t spi)
{
    static const uint8_t e0[] = {0x00, 0x03, 0x09, 0x08, 0x16, 0x0A, 0x3F, 0x78,
                                 0x4C, 0x09, 0x0A, 0x08, 0x16, 0x1A, 0x0F};
    static const uint8_t e1[] = {0x00, 0x16, 0x19, 0x03, 0x0F, 0x05, 0x32, 0x45,
                                 0x46, 0x04, 0x0E, 0x0D, 0x35, 0x37, 0x0F};
    static const uint8_t c0[] = {0x17, 0x15};
    static const uint8_t c5[] = {0x00, 0x12, 0x80};
    static const uint8_t b6[] = {0x02, 0x02};
    static const uint8_t f7[] = {0xA9, 0x51, 0x2C, 0x82};
    if (TFT_RST < 0) {
        cmd(spi, 0x01);
        vTaskDelay(pdMS_TO_TICKS(150));
    }
    cmdn(spi, 0xE0, e0, 15);
    cmdn(spi, 0xE1, e1, 15);
    cmdn(spi, 0xC0, c0, 2);
    cmd1(spi, 0xC1, 0x41);
    cmdn(spi, 0xC5, c5, 3);
    cmd1(spi, 0xB0, 0x80);
    cmd1(spi, 0xB1, 0xA0);
    cmd1(spi, 0xB4, 0x02);
    cmdn(spi, 0xB6, b6, 2);
    cmd1(spi, 0xE9, 0x00);
    cmdn(spi, 0xF7, f7, 4);
    cmd(spi, 0x11);
    vTaskDelay(pdMS_TO_TICKS(150));
    cmd1(spi, 0x3A, 0x66);
    cmd1(spi, 0x36, madctl_now());
    cmd(spi, (PANEL_IPS ^ KIT_INVERT) ? 0x21 : 0x20);
    cmd(spi, 0x29);
    vTaskDelay(pdMS_TO_TICKS(20));
}

static void ili9342_init(spi_device_handle_t spi)
{
    static const uint8_t c5[] = {0x3E, 0x28};
    static const uint8_t b1[] = {0x00, 0x18};
    static const uint8_t b6[] = {0x08, 0x82, 0x27};
    if (TFT_RST < 0) {
        cmd(spi, 0x01);
        vTaskDelay(pdMS_TO_TICKS(150));
    }
    cmd1(spi, 0xC0, 0x23);
    cmd1(spi, 0xC1, 0x10);
    cmdn(spi, 0xC5, c5, 2);
    cmd1(spi, 0xC7, 0x86);
    cmd1(spi, 0x37, 0x00);
    cmd1(spi, 0x3A, 0x55);
    cmdn(spi, 0xB1, b1, 2);
    cmdn(spi, 0xB6, b6, 3);
    cmd(spi, 0x11);
    vTaskDelay(pdMS_TO_TICKS(150));
    cmd1(spi, 0x36, madctl_now());
    cmd(spi, (PANEL_IPS ^ KIT_INVERT) ? 0x21 : 0x20);
    cmd(spi, 0x29);
    vTaskDelay(pdMS_TO_TICKS(20));
}

static void ili9486_init(spi_device_handle_t spi)
{
    static const uint8_t e0[] = {0x0F, 0x1F, 0x1C, 0x0C, 0x0F, 0x08, 0x48, 0x98,
                                 0x37, 0x0A, 0x13, 0x04, 0x11, 0x0D, 0x00};
    static const uint8_t e1[] = {0x0F, 0x32, 0x2E, 0x0B, 0x0D, 0x05, 0x47, 0x75,
                                 0x37, 0x06, 0x10, 0x03, 0x24, 0x20, 0x00};
    static const uint8_t c5[] = {0x00, 0x00, 0x00, 0x00};
    if (TFT_RST < 0) {
        cmd(spi, 0x01);
        vTaskDelay(pdMS_TO_TICKS(150));
    }
    cmd(spi, 0x11);
    vTaskDelay(pdMS_TO_TICKS(150));
    cmd1(spi, 0x3A, 0x55);
    cmd1(spi, 0xC2, 0x44);
    cmdn(spi, 0xC5, c5, 4);
    cmdn(spi, 0xE0, e0, 15);
    cmdn(spi, 0xE1, e1, 15);
    cmd1(spi, 0x36, madctl_now());
    cmd(spi, (PANEL_IPS ^ KIT_INVERT) ? 0x21 : 0x20);
    cmd(spi, 0x29);
    vTaskDelay(pdMS_TO_TICKS(150));
}

static void st7735_init(spi_device_handle_t spi)
{
    static const uint8_t frm[] = {0x01, 0x2C, 0x2D};
    static const uint8_t frm3[] = {0x01, 0x2C, 0x2D, 0x01, 0x2C, 0x2D};
    static const uint8_t p1[] = {0xA2, 0x02, 0x84};
    static const uint8_t p3[] = {0x0A, 0x00};
    static const uint8_t p4[] = {0x8A, 0x2A};
    static const uint8_t p5[] = {0x8A, 0xEE};
    static const uint8_t gp[] = {0x09, 0x16, 0x09, 0x20, 0x21, 0x1B, 0x13, 0x19,
                                 0x17, 0x15, 0x1E, 0x2B, 0x04, 0x05, 0x02, 0x0E};
    static const uint8_t gn[] = {0x0B, 0x14, 0x08, 0x1E, 0x22, 0x1D, 0x18, 0x1E,
                                 0x1B, 0x1A, 0x24, 0x2B, 0x06, 0x06, 0x02, 0x0F};
    if (TFT_RST < 0) {
        cmd(spi, 0x01);
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    cmd(spi, 0x11);
    vTaskDelay(pdMS_TO_TICKS(120));
    cmdn(spi, 0xB1, frm, 3);
    cmdn(spi, 0xB2, frm, 3);
    cmdn(spi, 0xB3, frm3, 6);
    cmd1(spi, 0xB4, 0x07);
    cmdn(spi, 0xC0, p1, 3);
    cmd1(spi, 0xC1, 0xC5);
    cmdn(spi, 0xC2, p3, 2);
    cmdn(spi, 0xC3, p4, 2);
    cmdn(spi, 0xC4, p5, 2);
    cmd1(spi, 0xC5, 0x0E);
    cmd1(spi, 0x3A, 0x05);
    cmdn(spi, 0xE0, gp, 16);
    cmdn(spi, 0xE1, gn, 16);
    cmd1(spi, 0x36, madctl_now());
    cmd(spi, (PANEL_IPS ^ KIT_INVERT) ? 0x21 : 0x20);
    cmd(spi, 0x13);
    vTaskDelay(pdMS_TO_TICKS(10));
    cmd(spi, 0x29);
    vTaskDelay(pdMS_TO_TICKS(10));
}

static void st7796_init(spi_device_handle_t spi)
{
    static const uint8_t b6[] = {0x80, 0x22, 0x3B};
    static const uint8_t e8[] = {0x40, 0x8A, 0x00, 0x00, 0x29, 0x19, 0xA5, 0x33};
    static const uint8_t e0[] = {0xF0, 0x09, 0x0B, 0x06, 0x04, 0x15, 0x2F, 0x54,
                                 0x42, 0x3C, 0x17, 0x14, 0x18, 0x1B};
    static const uint8_t e1[] = {0xE0, 0x09, 0x0B, 0x06, 0x04, 0x03, 0x2B, 0x43,
                                 0x42, 0x3B, 0x16, 0x14, 0x17, 0x1B};
    if (TFT_RST < 0) {
        cmd(spi, 0x01);
        vTaskDelay(pdMS_TO_TICKS(120));
    }
    cmd1(spi, 0x3A, 0x55);
    cmd1(spi, 0xF0, 0xC3);
    cmd1(spi, 0xF0, 0x96);
    cmd1(spi, 0xB4, 0x01);
    cmdn(spi, 0xB6, b6, 3);
    cmdn(spi, 0xE8, e8, 8);
    cmd1(spi, 0xC1, 0x06);
    cmd1(spi, 0xC2, 0xA7);
    cmd1(spi, 0xC5, 0x18);
    cmdn(spi, 0xE0, e0, 14);
    cmdn(spi, 0xE1, e1, 14);
    cmd1(spi, 0xF0, 0x3C);
    cmd1(spi, 0xF0, 0x69);
    cmd(spi, 0x11);
    vTaskDelay(pdMS_TO_TICKS(120));
    cmd1(spi, 0x36, madctl_now());
    cmd(spi, (PANEL_IPS ^ KIT_INVERT) ? 0x21 : 0x20);
    cmd(spi, 0x38);
    cmd(spi, 0x29);
    vTaskDelay(pdMS_TO_TICKS(120));
}

static void gc9a01_init(spi_device_handle_t spi)
{
    static const uint8_t b6[] = {0x00, 0x20};
    static const uint8_t r90[] = {0x08, 0x08, 0x08, 0x08};
    static const uint8_t ff[] = {0x60, 0x01, 0x04};
    static const uint8_t e1[] = {0x10, 0x0E};
    static const uint8_t df[] = {0x21, 0x0C, 0x02};
    static const uint8_t f0[] = {0x45, 0x09, 0x08, 0x08, 0x26, 0x2A};
    static const uint8_t f1[] = {0x43, 0x70, 0x72, 0x36, 0x37, 0x6F};
    static const uint8_t f2[] = {0x45, 0x09, 0x08, 0x08, 0x26, 0x2A};
    static const uint8_t f3[] = {0x43, 0x70, 0x72, 0x36, 0x37, 0x6F};
    static const uint8_t ed[] = {0x1B, 0x0B};
    static const uint8_t r70[] = {0x07, 0x07, 0x04, 0x0E, 0x0F, 0x09, 0x07, 0x08, 0x03};
    static const uint8_t r62[] = {0x18, 0x0D, 0x71, 0xED, 0x70, 0x70, 0x18, 0x0F, 0x71, 0xEF, 0x70, 0x70};
    static const uint8_t r63[] = {0x18, 0x11, 0x71, 0xF1, 0x70, 0x70, 0x18, 0x13, 0x71, 0xF3, 0x70, 0x70};
    static const uint8_t r64[] = {0x28, 0x29, 0xF1, 0x01, 0xF1, 0x00, 0x07};
    static const uint8_t r66[] = {0x3C, 0x00, 0xCD, 0x67, 0x45, 0x45, 0x10, 0x00, 0x00, 0x00};
    static const uint8_t r67[] = {0x00, 0x3C, 0x00, 0x00, 0x00, 0x01, 0x54, 0x10, 0x32, 0x98};
    static const uint8_t r74[] = {0x10, 0x85, 0x80, 0x00, 0x00, 0x4E, 0x00};
    if (TFT_RST < 0) {
        cmd(spi, 0x01);
        vTaskDelay(pdMS_TO_TICKS(120));
    }
    cmd(spi, 0xEF);
    cmd1(spi, 0xEB, 0x14);
    cmd(spi, 0xFE);
    cmd(spi, 0xEF);
    cmd1(spi, 0xEB, 0x14);
    cmd1(spi, 0x84, 0x40);
    cmd1(spi, 0x85, 0xFF);
    cmd1(spi, 0x86, 0xFF);
    cmd1(spi, 0x87, 0xFF);
    cmd1(spi, 0x88, 0x0A);
    cmd1(spi, 0x89, 0x21);
    cmd1(spi, 0x8A, 0x00);
    cmd1(spi, 0x8B, 0x80);
    cmd1(spi, 0x8C, 0x01);
    cmd1(spi, 0x8D, 0x01);
    cmd1(spi, 0x8E, 0xFF);
    cmd1(spi, 0x8F, 0xFF);
    cmdn(spi, 0xB6, b6, 2);
    cmd1(spi, 0x3A, 0x05);
    cmdn(spi, 0x90, r90, 4);
    cmd1(spi, 0xBD, 0x06);
    cmd1(spi, 0xBC, 0x00);
    cmdn(spi, 0xFF, ff, 3);
    cmd1(spi, 0xC3, 0x13);
    cmd1(spi, 0xC4, 0x13);
    cmd1(spi, 0xC9, 0x22);
    cmd1(spi, 0xBE, 0x11);
    cmdn(spi, 0xE1, e1, 2);
    cmdn(spi, 0xDF, df, 3);
    cmdn(spi, 0xF0, f0, 6);
    cmdn(spi, 0xF1, f1, 6);
    cmdn(spi, 0xF2, f2, 6);
    cmdn(spi, 0xF3, f3, 6);
    cmdn(spi, 0xED, ed, 2);
    cmd1(spi, 0xAE, 0x77);
    cmd1(spi, 0xCD, 0x63);
    cmdn(spi, 0x70, r70, 9);
    cmd1(spi, 0xE8, 0x34);
    cmdn(spi, 0x62, r62, 12);
    cmdn(spi, 0x63, r63, 12);
    cmdn(spi, 0x64, r64, 7);
    cmdn(spi, 0x66, r66, 10);
    cmdn(spi, 0x67, r67, 10);
    cmdn(spi, 0x74, r74, 7);
    {
        static const uint8_t r98[] = {0x3E, 0x07};
        cmdn(spi, 0x98, r98, 2);
    }
    cmd(spi, 0x35);
    cmd(spi, 0x11);
    vTaskDelay(pdMS_TO_TICKS(120));
    cmd1(spi, 0x36, madctl_now());
    cmd(spi, (PANEL_IPS ^ KIT_INVERT) ? 0x21 : 0x20);
    cmd(spi, 0x29);
    vTaskDelay(pdMS_TO_TICKS(20));
}

static void panel_init(spi_device_handle_t spi)
{
    switch (KIT_DISP) {
    case KDISP_ILI9341:
        ili9341_init(spi);
        return;
    case KDISP_ILI9488:
        ili9488_init(spi);
        return;
    case KDISP_ILI9342:
        ili9342_init(spi);
        return;
    case KDISP_ILI9486:
        ili9486_init(spi);
        return;
    case KDISP_ST7735:
        st7735_init(spi);
        return;
    case KDISP_ST7796:
        st7796_init(spi);
        return;
    case KDISP_GC9A01:
        gc9a01_init(spi);
        return;
    default:
        break;  /* ST7789 (both sizes): generic sequence below */
    }
    cmd(spi, 0x01);
    vTaskDelay(pdMS_TO_TICKS(150));
    cmd(spi, 0x11);
    vTaskDelay(pdMS_TO_TICKS(150));

    if (KIT_DISP == KDISP_ST7789_240x320 || KIT_DISP == KDISP_ST7789_240x240) {
        const uint8_t b2[] = {0x0C, 0x0C, 0x00, 0x33, 0x33};
        const uint8_t d0[] = {0xA4, 0xA1};
        const uint8_t e0[] = {0xD0, 0x04, 0x0D, 0x11, 0x13, 0x2B, 0x3F, 0x54, 0x4C, 0x18, 0x0D, 0x0B, 0x1F, 0x23};
        const uint8_t e1[] = {0xD0, 0x04, 0x0C, 0x11, 0x13, 0x2C, 0x3F, 0x44, 0x51, 0x2F, 0x1F, 0x1F, 0x20, 0x23};
        cmdn(spi, 0xB2, b2, 5);
        cmd1(spi, 0xB7, 0x35);
        cmd1(spi, 0xBB, 0x19);
        cmd1(spi, 0xC0, 0x2C);
        cmd1(spi, 0xC2, 0x01);
        cmd1(spi, 0xC3, 0x12);
        cmd1(spi, 0xC4, 0x20);
        cmd1(spi, 0xC6, 0x0F);
        cmdn(spi, 0xD0, d0, 2);
        cmdn(spi, 0xE0, e0, 14);
        cmdn(spi, 0xE1, e1, 14);
        cmd1(spi, 0x3A, 0x55);
    }

    cmd1(spi, 0x36, madctl_now());
    cmd(spi, (PANEL_IPS ^ KIT_INVERT) ? 0x21 : 0x20);
    cmd(spi, 0x13);
    cmd(spi, 0x29);
    vTaskDelay(pdMS_TO_TICKS(20));
}

esp_err_t display_spi_start(spi_device_handle_t *out)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    int xfer = TFT_W * SPI_ROWS * SPI_PX_BYTES;
    if (xfer < 16384) {
        xfer = 16384;
    }
    spi_bus_config_t bus = {
        .mosi_io_num = TFT_MOSI,
        .miso_io_num = TFT_MISO,
        .sclk_io_num = TFT_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = xfer,
    };
    esp_err_t err = spi_bus_initialize(LCD_HOST, &bus, SPI_DMA_CH_AUTO);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "bus %s", esp_err_to_name(err));
        return err;
    }

    spi_device_interface_config_t dev = {
        .clock_speed_hz = PANEL_SPI_HZ,
        .mode = PANEL_SPI_MODE,
        .spics_io_num = -1,
        .queue_size = 1,
    };
    spi_device_handle_t spi = NULL;
    err = spi_bus_add_device(LCD_HOST, &dev, &spi);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "dev %s", esp_err_to_name(err));
        return err;
    }

    gpio_config_t io = {
        .pin_bit_mask = (1ULL << TFT_DC) | (1ULL << TFT_CS),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);
    gpio_set_level(TFT_CS, 1);
    gpio_set_level(TFT_DC, 1);

    if (TFT_RST >= 0) {
        gpio_config_t rst = {
            .pin_bit_mask = 1ULL << TFT_RST,
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        gpio_config(&rst);
        /* same timing as Arduino_GFX: 100 ms high, 150 ms low, 150 ms high */
        gpio_set_level(TFT_RST, 1);
        vTaskDelay(pdMS_TO_TICKS(100));
        gpio_set_level(TFT_RST, 0);
        vTaskDelay(pdMS_TO_TICKS(150));
        gpio_set_level(TFT_RST, 1);
        vTaskDelay(pdMS_TO_TICKS(150));
    }

    s_be = heap_caps_aligned_alloc(16, (size_t)TFT_W * SPI_ROWS * SPI_PX_BYTES,
                                   MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!s_be) {
        ESP_LOGE(TAG, "DMA stripe failed");
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "pins DC=%d CS=%d RST=%d MOSI=%d SCK=%d MISO=%d BL=%d %d Hz",
             TFT_DC, TFT_CS, TFT_RST, TFT_MOSI, TFT_SCK, TFT_MISO, BL_PIN, PANEL_SPI_HZ);
    panel_init(spi);
    *out = spi;
    ESP_LOGI(TAG, "%s SPI UI %dx%d mode %d", PANEL_NAME, TFT_W, TFT_H, PANEL_SPI_MODE);
    return ESP_OK;
}

/* ST7735 160x128: the UI is drawn on a 320x256 canvas (kit_cfg.c), the layout of the
 * 320x240 panels, and every 2x2 block becomes one panel pixel. The average is taken in
 * linear light, so thin light text on the dark wallpaper keeps its brightness. */
static int fb_half(void)
{
    int pw = (GFX_ROTATION & 1) ? LCD_NATIVE_H : LCD_NATIVE_W;
    return pw > 0 && TFT_W >= 2 * pw;
}

static uint16_t s_lin5[32];
static uint16_t s_lin6[64];   /* channel -> linear 0..4095 */
static uint8_t s_gam5[1024];
static uint8_t s_gam6[1024];  /* (sum of 4 linear) >> 4 -> channel */
static int s_lut_ok;

static void half_lut(void)
{
    if (s_lut_ok) {
        return;
    }
    for (int i = 0; i < 32; i++) {
        s_lin5[i] = (uint16_t)(powf((float)i / 31.0f, 2.2f) * 4095.0f + 0.5f);
    }
    for (int i = 0; i < 64; i++) {
        s_lin6[i] = (uint16_t)(powf((float)i / 63.0f, 2.2f) * 4095.0f + 0.5f);
    }
    for (int i = 0; i < 1024; i++) {
        float v = (float)(i * 4 + 2) / 4095.0f;
        if (v > 1.0f) {
            v = 1.0f;
        }
        float g = powf(v, 1.0f / 2.2f);
        s_gam5[i] = (uint8_t)(g * 31.0f + 0.5f);
        s_gam6[i] = (uint8_t)(g * 63.0f + 0.5f);
    }
    s_lut_ok = 1;
}

static inline uint16_t half_px(const uint16_t *r0, const uint16_t *r1)
{
    uint16_t a = r0[0], b = r0[1], c = r1[0], d = r1[1];
    if (a == b && a == c && a == d) {
        return a;
    }
    int r = s_lin5[a >> 11] + s_lin5[b >> 11] + s_lin5[c >> 11] + s_lin5[d >> 11];
    int g = s_lin6[(a >> 5) & 63] + s_lin6[(b >> 5) & 63] + s_lin6[(c >> 5) & 63] + s_lin6[(d >> 5) & 63];
    int bl = s_lin5[a & 31] + s_lin5[b & 31] + s_lin5[c & 31] + s_lin5[d & 31];
    return (uint16_t)((s_gam5[r >> 4] << 11) | (s_gam6[g >> 4] << 5) | s_gam5[bl >> 4]);
}

/* canvas rectangle (x, y, w, h) -> panel pixels x/2 .. (x+w-1)/2, same for y */
static void half_send(spi_device_handle_t spi, const uint16_t *fb, int fb_w, int x, int y, int w, int h)
{
    half_lut();
    int px0 = x / 2, py0 = y / 2;
    int px1 = (x + w - 1) / 2, py1 = (y + h - 1) / 2;
    int pw = px1 - px0 + 1, ph = py1 - py0 + 1;
    uint8_t caset[] = {(uint8_t)(px0 >> 8), (uint8_t)px0, (uint8_t)(px1 >> 8), (uint8_t)px1};
    uint8_t raset[] = {(uint8_t)(py0 >> 8), (uint8_t)py0, (uint8_t)(py1 >> 8), (uint8_t)py1};
    cmdn(spi, 0x2A, caset, 4);
    cmdn(spi, 0x2B, raset, 4);

    uint8_t ramwr = 0x2C;
    cs_begin(spi);
    wr(spi, 0, &ramwr, 8);
    int per = (TFT_W * SPI_ROWS) / pw;  /* panel rows that fit the DMA stripe */
    if (per < 1) {
        per = 1;
    }
    for (int r = 0; r < ph; r += per) {
        int rows = per;
        if (r + rows > ph) {
            rows = ph - r;
        }
        uint8_t *d8 = s_be;
        uint16_t *d16 = (uint16_t *)s_be;
        for (int k = 0; k < rows; k++) {
            const uint16_t *s0 = fb + (size_t)(2 * (py0 + r + k)) * (size_t)fb_w + 2 * px0;
            const uint16_t *s1 = s0 + fb_w;
            for (int i = 0; i < pw; i++) {
                uint16_t c = half_px(s0 + 2 * i, s1 + 2 * i);
                if (KIT_PANEL_18BIT) {
                    *d8++ = (uint8_t)((c & 0xF800) >> 8);
                    *d8++ = (uint8_t)((c & 0x07E0) >> 3);
                    *d8++ = (uint8_t)(c << 3);
                } else {
                    *d16++ = (uint16_t)((c << 8) | (c >> 8));
                }
            }
        }
        wr(spi, 1, s_be, rows * pw * (KIT_PANEL_18BIT ? 24 : 16));
    }
    cs_end(spi);
}

void display_spi_flush(spi_device_handle_t spi, const uint16_t *fb, int w, int h)
{
    if (!spi || !fb || !s_be || w <= 0 || h <= 0) {
        return;
    }
    if (fb_half()) {
        half_send(spi, fb, w, 0, 0, w & ~1, h & ~1);
        return;
    }
    uint8_t caset[] = {0x00, 0x00, (uint8_t)((w - 1) >> 8), (uint8_t)(w - 1)};
    uint8_t raset[] = {(uint8_t)(panel_y_off() >> 8), (uint8_t)panel_y_off(),
                       (uint8_t)((h - 1 + panel_y_off()) >> 8), (uint8_t)(h - 1 + panel_y_off())};
    cmdn(spi, 0x2A, caset, 4);
    cmdn(spi, 0x2B, raset, 4);

    uint8_t ramwr = 0x2C;
    cs_begin(spi);
    wr(spi, 0, &ramwr, 8);
    for (int y = 0; y < h; y += SPI_ROWS) {
        int rows = SPI_ROWS;
        if (y + rows > h) {
            rows = h - y;
        }
        int n = rows * w;
        const uint16_t *src = fb + (size_t)y * (size_t)w;
        if (KIT_PANEL_18BIT) {
            uint8_t *d = s_be;
            for (int i = 0; i < n; i++) {
                uint16_t c = src[i];
                *d++ = (uint8_t)((c & 0xF800) >> 8);
                *d++ = (uint8_t)((c & 0x07E0) >> 3);
                *d++ = (uint8_t)(c << 3);
            }
            wr(spi, 1, s_be, n * 24);
        } else {
            uint16_t *be = (uint16_t *)s_be;
            for (int i = 0; i < n; i++) {
                uint16_t c = src[i];
                be[i] = (uint16_t)((c << 8) | (c >> 8));
            }
            wr(spi, 1, s_be, n * 16);
        }
    }
    cs_end(spi);
}

/* Send one rectangle of the framebuffer (fb_w = framebuffer stride). A full frame is
 * 137 ms on ILI9488 (18-bit, 27 MHz): with the VU meter redrawn every 100 ms the shared
 * SPI bus was never free and the XPT2046 touch was almost never read. */
void display_spi_flush_rect(spi_device_handle_t spi, const uint16_t *fb, int fb_w, int x, int y, int w, int h)
{
    if (!spi || !fb || !s_be || w <= 0 || h <= 0) {
        return;
    }
    if (fb_half()) {
        half_send(spi, fb, fb_w, x, y, w, h);
        return;
    }
    int x1 = x + w - 1;
    int y0 = y + panel_y_off();
    int y1 = y + h - 1 + panel_y_off();
    uint8_t caset[] = {(uint8_t)(x >> 8), (uint8_t)x, (uint8_t)(x1 >> 8), (uint8_t)x1};
    uint8_t raset[] = {(uint8_t)(y0 >> 8), (uint8_t)y0, (uint8_t)(y1 >> 8), (uint8_t)y1};
    cmdn(spi, 0x2A, caset, 4);
    cmdn(spi, 0x2B, raset, 4);

    uint8_t ramwr = 0x2C;
    cs_begin(spi);
    wr(spi, 0, &ramwr, 8);
    int per = (TFT_W * SPI_ROWS) / w; /* rows that fit the DMA stripe */
    if (per < 1) {
        per = 1;
    }
    for (int r = 0; r < h; r += per) {
        int rows = per;
        if (r + rows > h) {
            rows = h - r;
        }
        if (KIT_PANEL_18BIT) {
            uint8_t *d = s_be;
            for (int k = 0; k < rows; k++) {
                const uint16_t *src = fb + (size_t)(y + r + k) * (size_t)fb_w + x;
                for (int i = 0; i < w; i++) {
                    uint16_t c = src[i];
                    *d++ = (uint8_t)((c & 0xF800) >> 8);
                    *d++ = (uint8_t)((c & 0x07E0) >> 3);
                    *d++ = (uint8_t)(c << 3);
                }
            }
            wr(spi, 1, s_be, rows * w * 24);
        } else {
            uint16_t *be = (uint16_t *)s_be;
            for (int k = 0; k < rows; k++) {
                const uint16_t *src = fb + (size_t)(y + r + k) * (size_t)fb_w + x;
                for (int i = 0; i < w; i++) {
                    uint16_t c = src[i];
                    *be++ = (uint16_t)((c << 8) | (c >> 8));
                }
            }
            wr(spi, 1, s_be, rows * w * 16);
        }
    }
    cs_end(spi);
}

#else

esp_err_t display_spi_start(spi_device_handle_t *out)
{
    (void)out;
    return ESP_ERR_NOT_SUPPORTED;
}

void display_spi_flush(spi_device_handle_t spi, const uint16_t *fb, int w, int h)
{
    (void)spi;
    (void)fb;
    (void)w;
    (void)h;
}

void display_spi_flush_rect(spi_device_handle_t spi, const uint16_t *fb, int fb_w, int x, int y, int w, int h)
{
    (void)spi;
    (void)fb;
    (void)fb_w;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}

void display_spi_set_rot180(spi_device_handle_t spi, int on)
{
    (void)spi;
    (void)on;
}

#endif
