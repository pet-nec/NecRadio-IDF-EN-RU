/* Print the kit_cfg_t layout and two sample blobs, using the headers the
 * firmware compiles. webflash/test/nvs.test.mjs compares this with nvs.js.
 * Little-endian host required (ESP32-S3 is little-endian; CI is x86_64). */
#include "kit_cfg.h"
#include "ui.h"

#include <stdio.h>
#include <string.h>

#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error this dump is the on-flash layout only on a little-endian host
#endif

typedef struct {
    uint32_t magic;
    uint8_t ver;
    uint8_t board;
    uint16_t size;
    kit_cfg_t cfg;
} kit_blob_t;

#define KIT_MAGIC_LOCAL 0x434B524EUL

_Static_assert(sizeof(kit_cfg_t) == 51, "kit_cfg_t size");
_Static_assert(sizeof(kit_blob_t) == 60, "kit_blob_t size");
_Static_assert(offsetof(kit_blob_t, cfg) == 8, "kit blob cfg offset");
_Static_assert(offsetof(kit_cfg_t, reserved) == 43, "reserved offset");

static void dump_blob(const char *name, const kit_blob_t *b)
{
    const unsigned char *p = (const unsigned char *)b;
    printf("BLOB %s ", name);
    for (size_t i = 0; i < sizeof(*b); i++) {
        printf("%02x", p[i]);
    }
    printf("\n");
}

static void pins_minus_one(kit_cfg_t *c)
{
    c->tft_dc = c->tft_cs = c->tft_rst = c->tft_mosi = c->tft_sck = c->tft_miso = c->bl = -1;
    c->enc_a = c->enc_b = c->enc_btn = -1;
    c->i2s_bclk = c->i2s_lrc = c->i2s_dout = -1;
    c->fm_sda = c->fm_scl = c->fm_i2s_din = -1;
    c->bt_tx = c->bt_rx = -1;
    c->hw_btn[0] = c->hw_btn[1] = c->hw_btn[2] = -1;
    c->ir_pin = -1;
    c->t_cs = c->t_irq = -1;
    c->sd_cs = c->sd_sck = c->sd_mosi = c->sd_miso = -1;
}

static kit_blob_t blob_jc(void)
{
    kit_blob_t b;
    memset(&b, 0, sizeof(b));
    b.magic = KIT_MAGIC_LOCAL;
    b.ver = 1;
    b.board = KIT_BOARD_JC3248;
    b.size = sizeof(kit_cfg_t);
    pins_minus_one(&b.cfg);
    b.cfg.disp = KDISP_AXS15231B;
    b.cfg.hw_btn_act[0] = UI_RC_PREV;
    b.cfg.hw_btn_act[1] = UI_RC_PLAYPAUSE;
    b.cfg.hw_btn_act[2] = UI_RC_NEXT;
    b.cfg.hw_btn_count = 0;
    b.cfg.ir_pin = 44;
    b.cfg.ext_dac = 0;
    b.cfg.encoder = 1;
    b.cfg.touch = 1;
    b.cfg.lang_en = 0;
    b.cfg.fm_i2s = 0;
    b.cfg.invert = 0;
    b.cfg.usb_host = 1;
    b.cfg.ir = 1;
    b.cfg.bt = 1;
    b.cfg.fm = 1;
    return b;
}

static kit_blob_t blob_dv(void)
{
    kit_blob_t b;
    memset(&b, 0, sizeof(b));
    b.magic = KIT_MAGIC_LOCAL;
    b.ver = 1;
    b.board = KIT_BOARD_DEVKIT;
    b.size = sizeof(kit_cfg_t);
    b.cfg.disp = KDISP_ILI9488;
    b.cfg.tft_dc = 9;
    b.cfg.tft_cs = 10;
    b.cfg.tft_rst = 8;
    b.cfg.tft_mosi = 11;
    b.cfg.tft_sck = 12;
    b.cfg.tft_miso = 13;
    b.cfg.bl = 1;
    b.cfg.enc_a = 4;
    b.cfg.enc_b = 5;
    b.cfg.enc_btn = 48;
    b.cfg.i2s_bclk = 41;
    b.cfg.i2s_lrc = 42;
    b.cfg.i2s_dout = 40;
    b.cfg.fm_sda = 2;
    b.cfg.fm_scl = 21;
    b.cfg.fm_i2s_din = 39;
    b.cfg.bt_tx = 43;
    b.cfg.bt_rx = 44;
    b.cfg.hw_btn[0] = 16;
    b.cfg.hw_btn[1] = 18;
    b.cfg.hw_btn[2] = 17;
    b.cfg.hw_btn_act[0] = UI_RC_VOLUP;
    b.cfg.hw_btn_act[1] = UI_RC_MUTE;
    b.cfg.hw_btn_act[2] = UI_RC_HOME;
    b.cfg.hw_btn_count = 3;
    b.cfg.ir_pin = 14;
    b.cfg.t_cs = 7;
    b.cfg.t_irq = 3;
    b.cfg.sd_cs = 15;
    b.cfg.sd_sck = 38;
    b.cfg.sd_mosi = 47;
    b.cfg.sd_miso = 18;
    b.cfg.ext_dac = 1;
    b.cfg.encoder = 0;
    b.cfg.touch = 1;
    b.cfg.lang_en = 1;
    b.cfg.fm_i2s = 1;
    b.cfg.invert = 1;
    b.cfg.usb_host = 0;
    b.cfg.ir = 1;
    b.cfg.bt = 0;
    b.cfg.fm = 1;
    return b;
}

#define FIELD(name) printf("FIELD %s %zu\n", #name, offsetof(kit_cfg_t, name))
#define ENUM_ACT(name) printf("ENUM %s %d\n", #name, name)
#define CONST_INT(name) printf("CONST %s %d\n", #name, name)

int main(void)
{
    printf("SIZE cfg %zu\n", sizeof(kit_cfg_t));
    printf("SIZE blob %zu\n", sizeof(kit_blob_t));
    printf("SIZE cfgOff %zu\n", offsetof(kit_blob_t, cfg));
    FIELD(disp);
    FIELD(tft_dc);
    FIELD(tft_cs);
    FIELD(tft_rst);
    FIELD(tft_mosi);
    FIELD(tft_sck);
    FIELD(tft_miso);
    FIELD(bl);
    FIELD(enc_a);
    FIELD(enc_b);
    FIELD(enc_btn);
    FIELD(i2s_bclk);
    FIELD(i2s_lrc);
    FIELD(i2s_dout);
    FIELD(fm_sda);
    FIELD(fm_scl);
    FIELD(fm_i2s_din);
    FIELD(bt_tx);
    FIELD(bt_rx);
    FIELD(hw_btn);
    FIELD(hw_btn_act);
    FIELD(hw_btn_count);
    FIELD(ir_pin);
    FIELD(t_cs);
    FIELD(t_irq);
    FIELD(sd_cs);
    FIELD(sd_sck);
    FIELD(sd_mosi);
    FIELD(sd_miso);
    FIELD(ext_dac);
    FIELD(encoder);
    FIELD(touch);
    FIELD(lang_en);
    FIELD(fm_i2s);
    FIELD(invert);
    FIELD(usb_host);
    FIELD(ir);
    FIELD(bt);
    FIELD(fm);
    FIELD(reserved);
    ENUM_ACT(UI_RC_NONE);
    ENUM_ACT(UI_RC_PLAYPAUSE);
    ENUM_ACT(UI_RC_PLAY);
    ENUM_ACT(UI_RC_STOP);
    ENUM_ACT(UI_RC_NEXT);
    ENUM_ACT(UI_RC_PREV);
    ENUM_ACT(UI_RC_VOLUP);
    ENUM_ACT(UI_RC_VOLDOWN);
    ENUM_ACT(UI_RC_MUTE);
    ENUM_ACT(UI_RC_HOME);
    ENUM_ACT(UI_RC_MENU);
    ENUM_ACT(UI_RC_ENC_LEFT);
    ENUM_ACT(UI_RC_ENC_RIGHT);
    ENUM_ACT(UI_RC_ENC_CLICK);
    ENUM_ACT(UI_RC_BRIGHTUP);
    ENUM_ACT(UI_RC_BRIGHTDOWN);
    CONST_INT(KDISP_NONE);
    CONST_INT(KDISP_ILI9341);
    CONST_INT(KDISP_ILI9342);
    CONST_INT(KDISP_ST7789_240x320);
    CONST_INT(KDISP_ST7789_240x240);
    CONST_INT(KDISP_ST7735);
    CONST_INT(KDISP_ST7796);
    CONST_INT(KDISP_ILI9488);
    CONST_INT(KDISP_ILI9486);
    CONST_INT(KDISP_GC9A01);
    CONST_INT(KDISP_AXS15231B);
    CONST_INT(KDISP_COUNT);
    CONST_INT(KIT_BOARD_JC3248);
    CONST_INT(KIT_BOARD_DEVKIT);
    CONST_INT(KIT_BOARD_CUSTOM);
    kit_blob_t jc = blob_jc();
    kit_blob_t dv = blob_dv();
    dump_blob("jc", &jc);
    dump_blob("dv", &dv);
    return 0;
}
