#!/usr/bin/env python3
"""Makes src/HudFont.h, the typeface of the on-screen display with the logo in it, from
assets/SlowBlinkLabel.ttf and assets/with-slowblink.svg.

Only needed when one of those changes: pip install fonttools, then run this from the repo's folder.
Keeps Western European letters, which is what the display can show.
"""
import io
import pathlib
import re

from fontTools import subset
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.svgLib.path import parse_path
from fontTools.ttLib import TTFont

ROOT = pathlib.Path(__file__).resolve().parent.parent
LETTERS = [*range(0x20, 0x7F), *range(0xA0, 0x100), 0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2026]

options = subset.Options(layout_features=[], hinting=False, notdef_outline=True, name_IDs=[0, 1, 2, 13, 14])
options.drop_tables += ["GPOS", "GSUB", "GDEF", "STAT", "meta"]
font = TTFont(ROOT / "assets" / "SlowBlinkLabel.ttf", recalcTimestamp=False)
subsetter = subset.Subsetter(options)
subsetter.populate(unicodes=LETTERS)
subsetter.subset(font)

# The two words of the logo become one character each, so they're drawn as sharply as any other text. The eye
# isn't in there: it blinks.
svg = (ROOT / "assets" / "with-slowblink.svg").read_text(encoding="utf-8")
numbers = lambda text: [float(n) for n in re.findall(r"-?[\d.]+", text)]
part = lambda name: re.search(rf'<\w+ id="{name}"[^>]*>', svg)[0]
moved = lambda name: numbers(re.search(r'translate\(([^)]*)', part(name))[1])[0]
logo_at = numbers(re.search(r'<g transform="translate\(([^)]*)', svg)[1])[0]
width = numbers(re.search(r'viewBox="([^"]*)', svg)[1])[2] - 20
for code, name, left in (0xE000, "with", moved("with")), (0xE001, "letters", 0):
    pen = TTGlyphPen(None)
    parse_path(re.search(r' d="([^"]*)', part(name))[1], TransformPen(pen, (1, 0, 0, -1, left, 0)))
    glyph = pen.glyph()
    font["glyf"][name] = glyph
    glyph.recalcBounds(font["glyf"])
    font["hmtx"][name] = (glyph.xMax, glyph.xMin)
    for table in font["cmap"].tables:
        table.cmap[code] = name
eye_x, eye_y, eye_size = numbers(re.search(r'transform="([^"]*)', part("eye"))[1])

out = io.BytesIO()
font.save(out)
data = out.getvalue()
em = font["hhea"].ascent - font["hhea"].descent
f = lambda n: f"{n:.1f}f"

rows = [",".join(map(str, data[i:i + 40])) for i in range(0, len(data), 40)]
(ROOT / "src" / "HudFont.h").write_text(
    "#pragma once\n"
    "// Made by tools/make_font.py from assets/. SlowBlink Label is cut from Mona Sans, Copyright 2022 The Mona Sans\n"
    "// Project Authors, SIL Open Font License 1.1 (see THIRD-PARTY-NOTICES.txt).\n\n"
    "namespace sf::overlay\n{\n"
    '\t// "with slowblink", measured in thousandths of the letters\' size. y goes up from the line they stand on.\n'
    "\tnamespace logo\n\t{\n"
    '\t\tinline constexpr const char* kWith = "\\xEE\\x80\\x80";\n'
    '\t\tinline constexpr const char* kSlowBlink = "\\xEE\\x80\\x81";  // without the eye\n'
    f"\t\tinline constexpr float kFontHeight = {f(em)}, kAscent = {f(font['hhea'].ascent)};\n"
    f"\t\tinline constexpr float kWidth = {f(width)}, kSlowBlinkAt = {f(logo_at)};\n"
    f"\t\tinline constexpr float kEyeX = {f(logo_at + eye_x)}, kEyeY = {f(-eye_y)}, kEyeRadius = {f(100 * eye_size)};\n"
    "\t}\n\n"
    f"\tinline constexpr unsigned char kHudFont[{len(data)}] = {{\n\t\t" + ",\n\t\t".join(rows) + "\n\t};\n}\n",
    encoding="utf-8", newline="\n")
print(f"src/HudFont.h: {len(data)} bytes")
