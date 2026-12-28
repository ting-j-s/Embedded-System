#!/usr/bin/env python3
"""Generate compact CJK (GB2312) + Japanese (Kana + JIS L1 Kanji) + Punctuation TTF subset."""
import os
import sys
from fontTools.subset import Options, Subsetter
from fontTools.ttLib import TTFont


def main() -> int:
    src_font = sys.argv[1] if len(sys.argv) > 1 else r"C:\Windows\Fonts\msyh.ttc"
    out_path = sys.argv[2] if len(sys.argv) > 2 else os.path.join(
        os.path.dirname(__file__), "..", "src", "ui", "paitune_cjk_jp.ttf"
    )
    chars = set()
    for a, b in [(0x0020, 0x00FF), (0x2000, 0x206F), (0x3000, 0x30FF), (0xFF00, 0xFFEF)]:
        for cp in range(a, b + 1):
            chars.add(chr(cp))
    for b1 in range(0xA1, 0xF8):
        for b2 in range(0xA1, 0xFF):
            try:
                chars.add(bytes([b1, b2]).decode("gb2312"))
            except Exception:
                pass
    for b1 in range(0x88, 0x99):
        for b2 in range(0x40, 0xFD):
            if b2 == 0x7F:
                continue
            try:
                chars.add(bytes([b1, b2]).decode("shift_jis"))
            except Exception:
                pass
    chars.update("乌篷谣呢喃殇樱桜恋梦风花雪月晴天♪♫★☆")

    font = TTFont(src_font, fontNumber=0)
    opts = Options()
    opts.layout_features = []
    opts.drop_tables += ["GPOS", "GSUB", "kern"]
    opts.hinting = False
    opts.desubroutinize = True
    subsetter = Subsetter(options=opts)
    subsetter.populate(text="".join(chars))
    subsetter.subset(font)
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    font.save(out_path)
    print(f"Generated {out_path} ({os.path.getsize(out_path)} bytes, {len(font.getGlyphOrder())} glyphs)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
