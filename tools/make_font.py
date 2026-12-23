#!/usr/bin/env python3
"""Turns assets/SlowBlinkLabel.ttf into src/HudFont.h, the typeface of the on-screen display.

Only needed when the font changes: pip install fonttools, then run this from the repo's folder.
Keeps Western European letters, which is what the display can show.
"""
import io
import pathlib

from fontTools import subset
from fontTools.ttLib import TTFont

ROOT = pathlib.Path(__file__).resolve().parent.parent
LETTERS = [*range(0x20, 0x7F), *range(0xA0, 0x100), 0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2026]

options = subset.Options(layout_features=[], hinting=False, notdef_outline=True, name_IDs=[0, 1, 2, 13, 14])
options.drop_tables += ["GPOS", "GSUB", "GDEF", "STAT", "meta"]
font = TTFont(ROOT / "assets" / "SlowBlinkLabel.ttf", recalcTimestamp=False)
subsetter = subset.Subsetter(options)
subsetter.populate(unicodes=LETTERS)
subsetter.subset(font)
out = io.BytesIO()
font.save(out)
data = out.getvalue()

rows = [",".join(map(str, data[i:i + 40])) for i in range(0, len(data), 40)]
(ROOT / "src" / "HudFont.h").write_text(
    "#pragma once\n"
    "// Made by tools/make_font.py from assets/SlowBlinkLabel.ttf. SlowBlink Label is cut from Mona Sans,\n"
    "// Copyright 2022 The Mona Sans Project Authors, SIL Open Font License 1.1 (see THIRD-PARTY-NOTICES.txt).\n\n"
    "namespace sf::overlay\n{\n"
    f"\tinline constexpr unsigned char kHudFont[{len(data)}] = {{\n\t\t" + ",\n\t\t".join(rows) + "\n\t};\n}\n",
    encoding="utf-8", newline="\n")
print(f"src/HudFont.h: {len(data)} bytes")
