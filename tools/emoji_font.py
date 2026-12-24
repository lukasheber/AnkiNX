#!/usr/bin/env python3
"""Make app/resources/card_fonts/NotoEmoji-Regular.ttf from Google's Noto Emoji.

    pip install fonttools
    python tools/emoji_font.py <NotoEmoji[wght].ttf> <emoji-data.txt>

The variable font: https://github.com/google/fonts/tree/main/ofl/notoemoji
Unicode's list: https://www.unicode.org/Public/UCD/latest/ucd/emoji/emoji-data.txt

NanoVG draws one outline per character, so the font is fixed at its regular
weight and keeps no sequences (families, flags of regions). It has the
characters that are pictures by default and those DejaVu Sans lacks: the
others (arrows, card suits, a sun...) are text unless said otherwise, and look
like it in DejaVu.
"""
import re
import sys
from pathlib import Path

from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

FONTS = Path(__file__).resolve().parent.parent / "app/resources/card_fonts"
HEART = 0x2764  # almost always written as the picture


def characters(data: str, prop: str) -> set[int]:
    found = set()
    for first, last in re.findall(rf"^([0-9A-F]+)(?:\.\.([0-9A-F]+))?\s*;\s*{prop}\s", data, re.M):
        found.update(range(int(first, 16), int(last or first, 16) + 1))
    return found


def main() -> None:
    font = TTFont(sys.argv[1])
    data = Path(sys.argv[2]).read_text(encoding="utf-8")
    text = set(TTFont(FONTS / "DejaVuSans.ttf").getBestCmap())
    skin = characters(data, "Emoji_Modifier")
    wanted = characters(data, "Emoji_Presentation") | (characters(data, "Emoji") - text) | {HEART}
    wanted = {c for c in wanted - skin if c > 0xFF} & set(font.getBestCmap())

    font = instancer.instantiateVariableFont(font, {"wght": 400})
    options = subset.Options(layout_features=[], hinting=False, notdef_outline=False, name_IDs=[0, 1, 2, 4, 5, 6, 13, 14])
    options.drop_tables += ["GSUB", "GPOS", "GDEF", "STAT", "DSIG", "vhea", "vmtx"]
    subsetter = subset.Subsetter(options)
    subsetter.populate(unicodes=wanted)
    subsetter.subset(font)
    out = FONTS / "NotoEmoji-Regular.ttf"
    font.save(out)
    print(f"{len(wanted)} characters, {out.stat().st_size} bytes, tables {sorted(font.keys())}")
    print("units", font["head"].unitsPerEm, "ascent", font["hhea"].ascent, "descent", font["hhea"].descent,
          "advance", font["hmtx"][font.getBestCmap()[0x1F600]])


main()
