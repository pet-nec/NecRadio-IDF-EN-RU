"""Screensaver fonts: anti-aliased (4 bits per pixel) glyphs from TrueType files.

  python tools/make_saver_font.py <folder with the .ttf files>

Needs Pillow. Fonts (SIL Open Font License, github.com/google/fonts):
  Gelasio[wght].ttf         clock digits; same metrics as Georgia of the web page
  MysteryQuest-Regular.ttf  date and English weekdays; the font of the NecRadio logo
  Underdog-Regular.ttf      Russian weekdays (Mystery Quest has no Cyrillic)
"""
import os
import sys
from PIL import Image, ImageDraw, ImageFont

TIME_PX, TEXT_PX = 80, 32  # sizes on the 480x320 panel; smaller panels scale them down
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "components", "display", "saver_font_data.c")
RU = "Воскресенье Понедельник Вторник Среда Четверг Пятница Суббота"
EN = "Sunday Monday Tuesday Wednesday Thursday Friday Saturday"


def glyph(font, ch):
    """(advance, x offset, top above baseline, w, h, rows of 0..15)"""
    m = 40
    im = Image.new("L", (200, 200))
    ImageDraw.Draw(im).text((m, 120), ch, font=font, fill=255, anchor="ls")
    box = im.getbbox()
    adv = round(font.getlength(ch))
    if not box:
        return [adv, 0, 0, 0, 0, []]
    c = im.crop(box)
    px = [(v * 15 + 127) // 255 for v in c.tobytes()]
    return [adv, box[0] - m, 120 - box[1], c.width, c.height, px]


def main(src):
    gel = ImageFont.truetype(os.path.join(src, "Gelasio[wght].ttf"), TIME_PX)
    gel.set_variation_by_axes([700])
    mq = ImageFont.truetype(os.path.join(src, "MysteryQuest-Regular.ttf"), TEXT_PX)
    ud = ImageFont.truetype(os.path.join(src, "Underdog-Regular.ttf"), TEXT_PX)

    time = {c: glyph(gel, c) for c in "0123456789:-"}
    wide = max(time[c][0] for c in "0123456789")
    for c in "0123456789-":  # equal steps, or the clock would jump every second
        time[c][1] += (wide - time[c][0]) // 2
        time[c][0] = wide
    text = {c: glyph(mq, c) for c in sorted(set(EN + "0123456789.- "))}
    text.update({c: glyph(ud, c) for c in sorted(set(RU)) if ord(c) > 127})
    step = max(text[c][0] for c in "0123456789")
    for c in "0123456789-":
        text[c][1] += (step - text[c][0]) // 2
        text[c][0] = step

    out = ["/* Made by tools/make_saver_font.py, do not edit.",
           " * Glyphs of Gelasio, Mystery Quest and Underdog, SIL Open Font License 1.1: fonts_OFL.txt */",
           '#include "saver_font.h"', ""]
    for name, px, tab in (("time", TIME_PX, time), ("text", TEXT_PX, text)):
        data, rows = [], []
        for ch in sorted(tab):
            adv, x, top, w, h, a = tab[ch]
            rows.append("    {0x%04X, %d, %d, %d, %d, %d, %d}," % (ord(ch), len(data), adv, x, top, w, h))
            a = a + [0] * (len(a) & 1)
            data += [a[i] | a[i + 1] << 4 for i in range(0, len(a), 2)]
        out.append("static const uint8_t k_%s_px[] = {" % name)
        out += ["    " + "".join("%d," % v for v in data[i:i + 32]) for i in range(0, len(data), 32)]
        out += ["};", "static const saver_glyph_t k_%s_gl[] = {" % name] + rows + ["};"]
        out.append("const saver_font_t saver_font_%s = {%d, %d, k_%s_gl, k_%s_px};" % (name, px, len(rows), name, name))
        out.append("")
        print(name, len(rows), "glyphs", len(data), "bytes")
    with open(OUT, "w", newline="\r\n", encoding="ascii") as f:
        f.write("\n".join(out))


if __name__ == "__main__":
    main(sys.argv[1])
