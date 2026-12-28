"""Tab icons for the display (Tabs screen) and the web page tab bar.

Sources: tools/tab_icons/src/*  (user pictures) + icons drawn here (no picture given).
Outputs:
  components/display/tab_icons.h   RGB565 + 8-bit alpha, 24 px and 20 px sets
  tools/tab_icons/web_icons.json   name -> base64 WebP (48 px, shown at 26 px)
  tools/tab_icons/preview.png      all icons on the dark tab colour, for a look

Run:  python tools/tab_icons/make_tab_icons.py   (needs Pillow)
"""
import base64
import io
import json
import math
import os

from PIL import Image, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
SRC = os.path.join(HERE, "src")
BIG = 256  # drawing canvas

# order = enum order in the C header (display_icon_t in display.h)
DISPLAY_ICONS = ["player", "radio", "sd", "dlna", "fm", "bt", "yandex", "audius", "jamendo",
                 "clock", "weather", "search"]
WEB_ICONS = ["radio", "sd", "dlna", "fm", "bt", "yandex", "audius", "jamendo", "clock",
             "settings", "manage", "wifi", "mqtt"]
DISPLAY_SIZES = [24, 20]
WEB_SIZE = 48


# ---------- helpers ----------
def trim(im):
    a = im.getchannel("A").point(lambda v: 255 if v > 12 else 0)
    box = a.getbbox()
    return im.crop(box) if box else im


def fit(im, n, pad=0.04):
    """trimmed picture centred in an n x n transparent square (aspect kept)"""
    im = trim(im)
    inner = n * (1 - 2 * pad)
    k = inner / max(im.width, im.height)
    w, h = max(1, round(im.width * k)), max(1, round(im.height * k))
    # premultiplied resize: no dark/white fringes on the edges
    sm = im.convert("RGBa").resize((w, h), Image.LANCZOS).convert("RGBA")
    out = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    out.paste(sm, ((n - w) // 2, (n - h) // 2), sm)
    return out


def white_key(im, logo_min):
    """white background -> transparent, for a one-colour logo on white (anti-aliased)"""
    im = im.convert("RGBA")
    px = im.load()
    for y in range(im.height):
        for x in range(im.width):
            r, g, b, _ = px[x, y]
            m = min(r, g, b)
            a = max(0.0, min(1.0, (255 - m) / (255 - logo_min)))
            if a <= 0.02:
                px[x, y] = (0, 0, 0, 0)
                continue
            # un-mix the white
            rr = round((r - 255 * (1 - a)) / a)
            gg = round((g - 255 * (1 - a)) / a)
            bb = round((b - 255 * (1 - a)) / a)
            px[x, y] = (max(0, min(255, rr)), max(0, min(255, gg)), max(0, min(255, bb)), round(a * 255))
    return im


def flood_clear(im, tol=40):
    """near-white area touching the border -> transparent (white inside the logo stays)"""
    im = im.convert("RGBA")
    w, h = im.size
    px = im.load()
    seen = bytearray(w * h)
    stack = [(x, 0) for x in range(w)] + [(x, h - 1) for x in range(w)] + \
            [(0, y) for y in range(h)] + [(w - 1, y) for y in range(h)]
    mask = Image.new("L", (w, h), 0)
    mp = mask.load()
    while stack:
        x, y = stack.pop()
        if x < 0 or y < 0 or x >= w or y >= h or seen[y * w + x]:
            continue
        seen[y * w + x] = 1
        r, g, b, a = px[x, y]
        if a > 0 and min(r, g, b) < 255 - tol:
            continue
        mp[x, y] = 255
        stack += [(x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)]
    mask = mask.filter(ImageFilter.MaxFilter(3)).filter(ImageFilter.GaussianBlur(0.8))
    alpha = im.getchannel("A")
    alpha = Image.composite(Image.new("L", (w, h), 0), alpha, mask)
    im.putalpha(alpha)
    return im


def src(name):
    return Image.open(os.path.join(SRC, name)).convert("RGBA")


# ---------- user pictures ----------
def icon_radio():
    return src("radio.png")


def icon_fm():
    return src("fm.png")


def icon_dlna():
    return src("dlna.webp")


def icon_audius():
    im = src("audius.webp")
    # the sign only: rows above the AUDIUS lettering (first fully clear row band)
    a = im.getchannel("A")
    w, h = im.size
    top = a.getbbox()[1]
    y = top
    while y < h and a.crop((0, y, w, y + 1)).getbbox():
        y += 1
    return im.crop((0, 0, w, y))


def icon_jamendo():
    im = white_key(src("jamendo.jpg"), logo_min=40)
    # the hexagon only: columns left of the first clear gap after it
    a = im.getchannel("A")
    w, h = im.size
    x = a.getbbox()[0]
    while x < w and a.crop((x, 0, x + 1, h)).getbbox():
        x += 1
    im = im.crop((0, 0, x, h))
    # a thin outline is lost at 20-24 px: fill the hexagon red, the marks become white
    w, h = im.size
    px = im.load()
    alpha = [[px[x, y][3] for x in range(w)] for y in range(h)]
    # outside = transparent pixels reachable from the border
    outside = [[False] * w for _ in range(h)]
    stack = [(x, y) for x in range(w) for y in (0, h - 1)] + [(x, y) for y in range(h) for x in (0, w - 1)]
    while stack:
        x, y = stack.pop()
        if x < 0 or y < 0 or x >= w or y >= h or outside[y][x] or alpha[y][x] >= 128:
            continue
        outside[y][x] = True
        stack += [(x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)]
    # ring = opaque pixels touching the outside; other opaque pixels inside are the marks
    ring = [[False] * w for _ in range(h)]
    stack = [(x, y) for y in range(h) for x in range(w) if alpha[y][x] >= 128 and any(
        0 <= x + dx < w and 0 <= y + dy < h and outside[y + dy][x + dx]
        for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)))]
    while stack:
        x, y = stack.pop()
        if x < 0 or y < 0 or x >= w or y >= h or ring[y][x] or alpha[y][x] < 128:
            continue
        ring[y][x] = True
        stack += [(x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)]
    red = (239, 42, 87)
    out = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    op = out.load()
    for y in range(h):
        for x in range(w):
            if outside[y][x]:
                op[x, y] = (*red, alpha[y][x])  # soft outer edge
            elif ring[y][x]:
                op[x, y] = (*red, 255)
            else:
                k = alpha[y][x] / 255  # mark coverage -> white over red
                op[x, y] = tuple(round(c * (1 - k) + 255 * k) for c in red) + (255,)
    return out


def icon_bt():
    im = src("bt.png")
    # crop to the blue pill (leaves any faint watermark out), then clear the white around it
    px = im.load()
    xs, ys = [], []
    for y in range(im.height):
        for x in range(im.width):
            r, g, b, a = px[x, y]
            if a > 0 and b > r + 60 and b > g + 30:
                xs.append(x)
                ys.append(y)
    im = im.crop((min(xs) - 2, min(ys) - 2, max(xs) + 3, max(ys) + 3))
    return flood_clear(im)


def icon_yandex():
    return flood_clear(src("yandex.png"))


# ---------- drawn icons ----------
ORANGE = (255, 140, 0, 255)
WHITE = (250, 250, 250, 255)
LIGHT = (220, 226, 232, 255)
SLATE = (84, 110, 122, 255)
DARK = (55, 71, 79, 255)


def canvas():
    im = Image.new("RGBA", (BIG, BIG), (0, 0, 0, 0))
    return im, ImageDraw.Draw(im)


def icon_player():
    im, d = canvas()
    d.ellipse((8, 8, 248, 248), fill=ORANGE)
    d.polygon([(98, 66), (98, 190), (196, 128)], fill=WHITE)
    return im


def icon_sd():
    im, d = canvas()
    body = [(70, 16), (204, 16), (222, 34), (222, 240), (34, 240), (34, 60), (70, 16)]
    d.polygon(body, fill=(41, 121, 255, 255))
    for i in range(5):  # gold contacts
        x = 70 + i * 28
        d.rounded_rectangle((x, 34, x + 16, 84), 4, fill=(255, 202, 40, 255))
    d.rounded_rectangle((62, 120, 194, 214), 14, fill=WHITE)
    # "SD" on the label
    d.line((92, 142, 112, 142), fill=(41, 121, 255, 255), width=12)
    d.line((92, 142, 92, 166), fill=(41, 121, 255, 255), width=12)
    d.line((92, 166, 112, 166), fill=(41, 121, 255, 255), width=12)
    d.line((112, 166, 112, 192), fill=(41, 121, 255, 255), width=12)
    d.line((92, 192, 112, 192), fill=(41, 121, 255, 255), width=12)
    d.line((136, 140, 136, 194), fill=(41, 121, 255, 255), width=12)
    d.arc((112, 140, 168, 194), -90, 90, fill=(41, 121, 255, 255), width=12)
    return im


def icon_clock():
    im, d = canvas()
    d.ellipse((10, 10, 246, 246), fill=ORANGE)
    d.ellipse((34, 34, 222, 222), fill=WHITE)
    for k in range(12):
        a = k * math.pi / 6
        r1, r2 = (82, 96) if k % 3 else (70, 96)
        d.line((128 + r1 * math.sin(a), 128 - r1 * math.cos(a), 128 + r2 * math.sin(a), 128 - r2 * math.cos(a)),
               fill=DARK, width=10 if k % 3 == 0 else 6)
    d.line((128, 128, 128, 64), fill=DARK, width=16)       # minute hand (12)
    d.line((128, 128, 176, 150), fill=DARK, width=18)      # hour hand (~4)
    d.ellipse((114, 114, 142, 142), fill=ORANGE)
    return im


def icon_weather():
    im, d = canvas()
    sun = (255, 193, 7, 255)
    cx, cy = 100, 100
    for k in range(8):
        a = k * math.pi / 4
        d.line((cx + 62 * math.cos(a), cy + 62 * math.sin(a), cx + 92 * math.cos(a), cy + 92 * math.sin(a)),
               fill=sun, width=16)
    d.ellipse((cx - 50, cy - 50, cx + 50, cy + 50), fill=sun)
    cloud = (236, 239, 241, 255)
    d.ellipse((70, 140, 150, 220), fill=cloud)
    d.ellipse((116, 104, 216, 204), fill=cloud)
    d.ellipse((176, 146, 248, 218), fill=cloud)
    d.rounded_rectangle((100, 170, 228, 226), 28, fill=cloud)
    return im


def icon_search():
    im, d = canvas()
    d.line((150, 150, 232, 232), fill=ORANGE, width=40)
    d.ellipse((14, 14, 178, 178), fill=(144, 202, 249, 255))
    d.ellipse((40, 40, 152, 152), fill=(227, 242, 253, 255))
    return im


def icon_settings():
    im, d = canvas()
    col = (176, 190, 197, 255)
    for k in range(8):
        a = k * math.pi / 4
        pts = []
        for da, r in ((-0.2, 70), (-0.15, 116), (0.15, 116), (0.2, 70)):
            pts.append((128 + r * math.cos(a + da), 128 + r * math.sin(a + da)))
        d.polygon(pts, fill=col)
    d.ellipse((34, 34, 222, 222), fill=col)
    d.ellipse((86, 86, 170, 170), fill=(0, 0, 0, 0))
    return im


def icon_manage():
    im, d = canvas()
    for i in range(3):
        y = 40 + i * 72
        d.ellipse((14, y + 4, 58, y + 48), fill=ORANGE)
        d.rounded_rectangle((78, y + 6, 242, y + 46), 20, fill=LIGHT)
    return im


def icon_wifi():
    im, d = canvas()
    col = (79, 195, 247, 255)
    cx, cy = 128, 214
    for r in (196, 136, 76):
        d.arc((cx - r, cy - r, cx + r, cy + r), 225, 315, fill=col, width=30)
    d.ellipse((cx - 24, cy - 24, cx + 24, cy + 24), fill=col)
    return im


def icon_mqtt():
    im, d = canvas()
    line = (206, 147, 216, 255)
    node = (171, 71, 188, 255)
    c = (128, 128)
    sats = [(128, 30), (220, 190), (36, 190)]
    for s in sats:
        d.line((c, s), fill=line, width=18)
    for x, y in sats:
        d.ellipse((x - 26, y - 26, x + 26, y + 26), fill=node)
    d.ellipse((128 - 44, 128 - 44, 128 + 44, 128 + 44), fill=node)
    d.ellipse((128 - 18, 128 - 18, 128 + 18, 128 + 18), fill=WHITE)
    return im


ICONS = {
    "player": icon_player, "radio": icon_radio, "sd": icon_sd, "dlna": icon_dlna, "fm": icon_fm,
    "bt": icon_bt, "yandex": icon_yandex, "audius": icon_audius, "jamendo": icon_jamendo,
    "clock": icon_clock, "weather": icon_weather, "search": icon_search, "settings": icon_settings,
    "manage": icon_manage, "wifi": icon_wifi, "mqtt": icon_mqtt,
}


def rgb565(r, g, b):
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def c_arrays(name, im):
    px = list(im.get_flattened_data()) if hasattr(im, "get_flattened_data") else list(im.getdata())
    col = [rgb565(r, g, b) if a else 0 for r, g, b, a in px]
    alp = [a for _, _, _, a in px]
    out = []
    n = im.width
    out.append(f"static const uint16_t k_ti_{name}_{n}_c[{n * n}] = {{")
    for i in range(0, len(col), 12):
        out.append("    " + ", ".join(f"0x{v:04X}" for v in col[i:i + 12]) + ",")
    out.append("};")
    out.append(f"static const uint8_t k_ti_{name}_{n}_a[{n * n}] = {{")
    for i in range(0, len(alp), 16):
        out.append("    " + ", ".join(f"{v}" for v in alp[i:i + 16]) + ",")
    out.append("};")
    return out


def main():
    big = {k: fit(f(), BIG) for k, f in ICONS.items()}

    # display header
    lines = ["/* GENERATED by tools/tab_icons/make_tab_icons.py - do not edit */",
             "/* Tabs screen icons, order = display_icon_t; RGB565 colour + 8-bit alpha */",
             "/* both sizes are built in: the panel (and so the size) is known only at run time */",
             "#pragma once", "#include <stdint.h>", ""]
    for n in DISPLAY_SIZES:
        for k in DISPLAY_ICONS:
            lines += c_arrays(k, fit(big[k], n, pad=0.0))
        lines.append(f"static const uint16_t *const k_tab_icon_c_{n}[] = {{" +
                     ", ".join(f"k_ti_{k}_{n}_c" for k in DISPLAY_ICONS) + "};")
        lines.append(f"static const uint8_t *const k_tab_icon_a_{n}[] = {{" +
                     ", ".join(f"k_ti_{k}_{n}_a" for k in DISPLAY_ICONS) + "};")
        lines.append("")
    hdr = os.path.join(ROOT, "components", "display", "tab_icons.h")
    with open(hdr, "w", encoding="utf-8", newline="\r\n") as f:
        f.write("\n".join(lines))

    # web
    web = {}
    for k in WEB_ICONS:
        im = fit(big[k], WEB_SIZE, pad=0.0)
        buf = io.BytesIO()
        im.save(buf, "WEBP", quality=85, method=6)  # ~2.5x smaller than PNG; data:image/webp
        web[k] = base64.b64encode(buf.getvalue()).decode("ascii")
    with open(os.path.join(HERE, "web_icons.json"), "w", encoding="utf-8") as f:
        json.dump(web, f, indent=1)

    # preview: every icon at 48 / 24 / 20 on the web tab colour
    names = list(ICONS)
    pv = Image.new("RGBA", (len(names) * 64, 120), (34, 22, 15, 255))
    for i, k in enumerate(names):
        for n, y in ((48, 4), (24, 60), (20, 92)):
            im = fit(big[k], n, pad=0.0)
            pv.alpha_composite(im, (i * 64 + (64 - n) // 2, y))
    pv.save(os.path.join(HERE, "preview.png"))
    print("ok:", hdr, "web bytes", sum(len(v) for v in web.values()))


if __name__ == "__main__":
    main()
