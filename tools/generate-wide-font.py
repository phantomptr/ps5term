#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The terminal's wide glyphs (Chinese, Japanese, Korean): assets/fonts/wide.bin.

    python3 tools/generate-wide-font.py            write the file (needs .deps/fonts, from
                                                   tools/fetch-ui-fonts.py, and Pillow)
    python3 tools/generate-wide-font.py --check    only verify the header and the index

A wide character fills two terminal cells: 20x20 pixels at the normal text size. The file is
an index of code points and one 4-bit coverage bitmap per glyph, which the app reads a glyph
at a time (src/wide_font.cpp). Han characters are drawn from Noto Sans SC, kana from Noto
Sans JP and Hangul from Noto Sans KR (OFL 1.1, third_party/noto): one shape per character,
whatever the language.

Layout, little-endian:
    8 bytes   "PS5TWF1\\0"
    u32       glyph count
    u32, u32  cell width and height in pixels (20, 20)
    u32[n]    code points, ascending
    n * 200   glyphs: row by row, two pixels a byte, the left pixel in the high four bits
"""
import argparse
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUTPUT = ROOT / 'assets' / 'fonts' / 'wide.bin'
MAGIC = b'PS5TWF1\0'
CELL = 20
OVERSAMPLE = 4
SIZE = 18          # pixels per em in the 20-pixel cell
BASELINE = 16.5    # from the cell's top, matching the Latin font's
# (first, last, font): what the terminal treats as wide and people actually meet.
RANGES = [
    (0x2E80, 0x2FDF, 'SC'),   # CJK and Kangxi radicals
    (0x3000, 0x303F, 'SC'),   # CJK symbols and punctuation
    (0x3040, 0x30FF, 'JP'),   # hiragana, katakana
    (0x3100, 0x312F, 'TC'),   # bopomofo
    (0x3130, 0x318F, 'KR'),   # Hangul compatibility jamo
    (0x31A0, 0x31FF, 'JP'),   # bopomofo extended, strokes, katakana extensions
    (0x3200, 0x33FF, 'SC'),   # enclosed letters, compatibility
    (0x4E00, 0x9FFF, 'SC'),   # CJK unified ideographs
    (0xAC00, 0xD7A3, 'KR'),   # Hangul syllables
    (0xF900, 0xFAFF, 'SC'),   # compatibility ideographs
    (0xFE30, 0xFE4F, 'SC'),   # compatibility forms
    (0xFF01, 0xFF60, 'SC'),   # fullwidth forms
    (0xFFE0, 0xFFE6, 'SC'),
]
FONTS = {
    'SC': '.deps/fonts/NotoSansSC[wght].ttf',
    'TC': '.deps/fonts/NotoSansTC[wght].ttf',
    'JP': '.deps/fonts/NotoSansJP[wght].ttf',
    'KR': '.deps/fonts/NotoSansKR[wght].ttf',
}


def check(path):
    data = path.read_bytes()
    if data[:8] != MAGIC:
        sys.exit(f'{path}: not a wide font file')
    count, width, height = struct.unpack_from('<III', data, 8)
    if (width, height) != (CELL, CELL) or len(data) != 20 + count * 4 + count * (CELL * CELL // 2):
        sys.exit(f'{path}: size does not match its header')
    codes = struct.unpack_from(f'<{count}I', data, 20)
    if any(a >= b for a, b in zip(codes, codes[1:])):
        sys.exit(f'{path}: code points are not ascending')
    for needed in (0x4E2D, 0x6587, 0x3042, 0x30A2, 0xD55C, 0xFF01):
        if needed not in codes:
            sys.exit(f'{path}: U+{needed:04X} is missing')
    print(f'{path.relative_to(ROOT)}: {count} glyphs, {len(data)} bytes')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--check', action='store_true')
    arguments = parser.parse_args()
    if arguments.check:
        check(OUTPUT)
        return
    from fontTools.ttLib import TTFont
    from PIL import Image, ImageDraw, ImageFont

    fonts, maps = {}, {}
    for key, path in FONTS.items():
        full = ROOT / path
        if not full.exists():
            sys.exit(f'{path} is missing: run python3 tools/fetch-ui-fonts.py')
        font = ImageFont.truetype(str(full), SIZE * OVERSAMPLE)
        try:
            font.set_variation_by_axes([400])  # Regular, whatever the file's default
        except OSError:
            pass
        fonts[key] = font
        maps[key] = set(TTFont(str(full), lazy=True).getBestCmap())
    order = ['SC', 'TC', 'JP', 'KR']
    glyphs = {}
    side = CELL * OVERSAMPLE
    for first, last, preferred in RANGES:
        for code in range(first, last + 1):
            key = next((k for k in [preferred] + order if code in maps[k]), None)
            if key is None:
                continue
            image = Image.new('L', (side, side))
            font = fonts[key]
            advance = font.getlength(chr(code))
            ImageDraw.Draw(image).text(((side - advance) / 2, BASELINE * OVERSAMPLE), chr(code),
                                       font=font, fill=255, anchor='ls')
            small = image.resize((CELL, CELL), Image.Resampling.BOX).tobytes()
            if not any(small) and code != 0x3000:
                continue  # in the font's map but without a drawing
            levels = [(value * 15 + 127) // 255 for value in small]
            glyphs[code] = bytes(levels[i] << 4 | levels[i + 1] for i in range(0, len(levels), 2))
    codes = sorted(glyphs)
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    with OUTPUT.open('wb') as out:
        out.write(MAGIC)
        out.write(struct.pack('<III', len(codes), CELL, CELL))
        out.write(struct.pack(f'<{len(codes)}I', *codes))
        for code in codes:
            out.write(glyphs[code])
    check(OUTPUT)


if __name__ == '__main__':
    main()
