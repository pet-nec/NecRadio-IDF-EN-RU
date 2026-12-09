import re

src = r"C:\Users\necul\Documents\Arduino\libraries\U8g2\src\clib\u8g2_fonts.c"
name = "u8g2_font_mystery_quest_32_tr"
out = r"C:\Users\necul\Desktop\NecRadio-IDF\components\display\u8g2_font_mystery_quest_32_tr.c"

with open(src, "r", encoding="utf-8", errors="replace") as f:
    s = f.read()

needle = "const uint8_t " + name
i = s.find(needle)
if i < 0:
    raise SystemExit("font not found")
n = s.find("\nconst uint8_t u8g2_font_", i + 40)
if n < 0:
    raise SystemExit("next font not found")
semi = s.rfind(";", i, n)
if semi < 0:
    raise SystemExit("semicolon not found")
block = s[i : semi + 1]
block = re.sub(r"\s*U8G2_FONT_SECTION\(\"[^\"]+\"\)", "", block)
with open(out, "w", encoding="utf-8", newline="\n") as f:
    f.write("#include <stdint.h>\n")
    f.write(block)
    f.write("\n")
print("wrote", out, "source chars", len(block), "from", i, "to", semi)
