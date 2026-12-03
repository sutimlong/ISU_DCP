#!/usr/bin/env python3
"""Generate small TrueType fonts for the subtitle tests (ctest fixture "test_fonts").

Needs fontTools (MIT): python3 -m pip install fonttools

  dcp_test_cjk.ttf    .notdef, U+0000, U+000D, space, printable ASCII and a
                      few CJK characters (TrueType outlines, box glyphs).
  dcp_test_latin.ttf  printable ASCII only, without U+0000/U+000D: used to
                      check missing-glyph and RP 428-22 reporting.
  dcp_test_cff.otf    CFF-flavoured OpenType: must be rejected (Bv2.1 wants .ttf).

The fonts are synthetic, so tests know exactly which characters they map.

Usage: python3 -I tools/make_test_fonts.py <output-dir>
"""
import os
import sys

try:
    from fontTools.fontBuilder import FontBuilder
    from fontTools.pens.t2CharStringPen import T2CharStringPen
    from fontTools.pens.ttGlyphPen import TTGlyphPen
except ImportError:
    sys.exit("make_test_fonts: fontTools is required (python3 -m pip install fonttools)")

CJK = "你好世界字幕測試中文。，"


def box(pen, w=500):
    pen.moveTo((50, 0))
    pen.lineTo((50, 700))
    pen.lineTo((w - 50, 700))
    pen.lineTo((w - 50, 0))
    pen.closePath()


def glyph_name(cp):
    return {0: ".null", 13: "CR", 32: "space"}.get(cp, "uni%04X" % cp)


def build(path, codepoints, cff=False, family="DCP Test"):
    names = [".notdef"] + [glyph_name(cp) for cp in codepoints]
    fb = FontBuilder(1000, isTTF=not cff)
    fb.setupGlyphOrder(names)
    fb.setupCharacterMap({cp: glyph_name(cp) for cp in codepoints})
    blank = {".null", "CR", "space"}
    if cff:
        charstrings = {}
        for n in names:
            pen = T2CharStringPen(600, None)
            if n not in blank:
                box(pen)
            charstrings[n] = pen.getCharString()
        fb.setupCFF(family.replace(" ", ""), {"FullName": family}, charstrings, {})
    else:
        glyphs = {}
        for n in names:
            pen = TTGlyphPen(None)
            if n not in blank:
                box(pen)
            glyphs[n] = pen.glyph()
        fb.setupGlyf(glyphs)
    fb.setupHorizontalMetrics({n: (1000 if n.startswith("uni") and int(n[3:], 16) > 0x2E80 else 600, 0) for n in names})
    fb.setupHorizontalHeader(ascent=800, descent=-200)
    fb.setupNameTable({"familyName": family, "styleName": "Regular"})
    fb.setupOS2(sTypoAscender=800, sTypoDescender=-200, usWinAscent=800, usWinDescent=200)
    fb.setupPost()
    fb.save(path)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    ascii_ = list(range(0x20, 0x7F))
    build(os.path.join(out, "dcp_test_cjk.ttf"), [0, 13] + ascii_ + sorted(ord(c) for c in CJK), family="DCP Test CJK")
    build(os.path.join(out, "dcp_test_latin.ttf"), ascii_, family="DCP Test Latin")
    build(os.path.join(out, "dcp_test_cff.otf"), ascii_, cff=True, family="DCP Test CFF")


if __name__ == "__main__":
    main()
