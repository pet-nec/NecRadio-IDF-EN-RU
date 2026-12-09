import re
import shutil
from pathlib import Path

src = Path(r"C:\Users\necul\Documents\Arduino\libraries\U8g2\src\clib\u8g2_fonts.c")
text = src.read_text(encoding="latin-1")
start = text.find("const uint8_t u8g2_font_unifont_t_cyrillic[")
end = text.find("const uint8_t u8g2_font_", start + 40)
chunk = text[start:end]
eq = chunk.find("=")
chunk = chunk[eq + 1 :]


def parse_c_strings(s: str) -> bytes:
    out = bytearray()
    for m in re.finditer(r'"((?:[^"\\]|\\.)*)"', s, re.S):
        raw = m.group(1)
        i = 0
        while i < len(raw):
            if raw[i] != "\\":
                out.append(ord(raw[i]))
                i += 1
                continue
            n = raw[i + 1]
            if n in "01234567":
                j = i + 1
                v = 0
                cnt = 0
                while j < len(raw) and raw[j] in "01234567" and cnt < 3:
                    v = v * 8 + int(raw[j])
                    j += 1
                    cnt += 1
                out.append(v & 255)
                i = j
            elif n == "n":
                out.append(10)
                i += 2
            elif n == "r":
                out.append(13)
                i += 2
            elif n == "t":
                out.append(9)
                i += 2
            elif n == "\\":
                out.append(92)
                i += 2
            elif n == '"':
                out.append(34)
                i += 2
            elif n == "x":
                out.append(int(raw[i + 2 : i + 4], 16))
                i += 4
            else:
                out.append(ord(n))
                i += 2
    return bytes(out)


b = parse_c_strings(chunk)
print("len", len(b), "max_h", b[10])
out = Path(r"C:\Users\necul\Desktop\NecRadio-IDF\components\display\u8g2_font_unifont_t_cyrillic.c")
lines = [
    "#include <stdint.h>",
    "const uint8_t u8g2_font_unifont_t_cyrillic[] = {",
]
vals = [f"0x{v:02x}" for v in b]
for i in range(0, len(vals), 16):
    lines.append("    " + ", ".join(vals[i : i + 16]) + ",")
lines.append("};")
out.write_text("\n".join(lines) + "\n", encoding="ascii")
print("wrote", out)

dst = Path(r"C:\Users\necul\Desktop\NecRadio-IDF\components\stations")
dst.mkdir(parents=True, exist_ok=True)
shutil.copyfile(
    r"C:\Users\necul\Desktop\NecRadio Universal\NecRadio\data\preset_stations.txt",
    dst / "preset_stations.txt",
)
print("copied preset")
