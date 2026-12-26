#!/usr/bin/env python3
"""Packs Japanese, Chinese, and Korean glyphs into MediaDeck/WideFonts.h.

The glyphs come from the /efont/ bitmaps in M5GFX, which are read from .build/libraries. M5GFX's own
tables hold one language each, and all of them together don't fit an update slot. This keeps the
common characters of every language once per size, as plain bitmaps in code order.

Usage: python3 scripts/generate-wide-fonts.py
"""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FONTS = next((ROOT / ".build/libraries").glob("M5GFX*")) / "src/lgfx/Fonts/efont"
ESCAPE = re.compile(rb'\\([0-7]{1,3}|x[0-9a-fA-F]+|.)', re.S)
NAMED = {b"n": 10, b"t": 9, b"r": 13, b"a": 7, b"b": 8, b"f": 12, b"v": 11}


def load(language, name):
    """Returns the bytes of a U8g2 font array from its C source."""
    source = (FONTS / f"lgfx_efont_{language}.c").read_bytes()
    start = source.index(b"lgfx_efont_%s_%s[" % (language.encode(), name.encode()))
    data = bytearray()

    def unescape(match):
        value = match.group(1)
        if value[:1] in b"01234567":
            return bytes([int(value, 8)])
        if value[:1] == b"x":
            return bytes([int(value[1:], 16)])
        return bytes([NAMED[value]]) if value in NAMED else value

    literal = re.compile(rb'\s*"((?:[^"\\]|\\.)*)"', re.S)
    position = source.index(b"=", start) + 1
    while match := literal.match(source, position):
        data += ESCAPE.sub(unescape, match.group(1))
        position = match.end()
    return bytes(data) + b"\0\0"


class Bits:
    def __init__(self, data):
        self.value, self.position = int.from_bytes(data, "little"), 0

    def take(self, count):
        result = self.value >> self.position & ((1 << count) - 1)
        self.position += count
        return result

    def signed(self, count):
        return self.take(count) - (1 << (count - 1))


def glyphs(font, cell):
    """Yields (code, advance, rows) with each glyph placed in a cell x cell box."""
    zero, one, bits_w, bits_h, bits_x, bits_y, bits_dx = font[2:9]
    ascent = font[10] + int.from_bytes(font[12:13], "big", signed=True)
    table = 23 + int.from_bytes(font[21:23], "big")
    at = table + int.from_bytes(font[table:table + 2], "big")
    while code := int.from_bytes(font[at:at + 2], "big"):
        size = font[at + 2]
        bits = Bits(font[at + 3:at + size])
        at += size
        width, height = bits.take(bits_w), bits.take(bits_h)
        left, bottom, advance = bits.signed(bits_x), bits.signed(bits_y), bits.signed(bits_dx)
        pixels = []
        while len(pixels) < width * height:
            run = [0] * bits.take(zero) + [1] * bits.take(one)
            pixels += run
            while bits.take(1):
                pixels += run
        rows = [0] * cell
        for index, pixel in enumerate(pixels[:width * height]):
            x, y = left + index % width, ascent - bottom - height + index // width
            if pixel and 0 <= x < cell and 0 <= y < cell:
                rows[y] |= 1 << (cell - 1 - x)
        yield code, advance, rows


def charset(codec, first, last):
    """Characters in the given lead-byte rows of a double-byte character set."""
    result = set()
    for lead in range(first, last + 1):
        for trail in range(0x40, 0xFF):
            try:
                text = bytes([lead, trail]).decode(codec)
            except UnicodeDecodeError:
                continue
            if len(text) == 1:
                result.add(ord(text))
    return result


def symbol(code):
    # Punctuation, kana, and full-width forms. Fonts.h supplies the scripts below U+2000.
    return 0x2000 <= code < 0x4E00 or 0xF900 <= code


COMMON = charset("euc_jp", 0xB0, 0xCF) | charset("gb2312", 0xB0, 0xD7)
ALL = charset("euc_jp", 0xB0, 0xF4) | charset("gb2312", 0xB0, 0xF7) | charset("big5", 0xA4, 0xC6)
HANGUL = charset("euc_kr", 0xB0, 0xC8)


def pack(name, cell, style, han):
    chosen = {}
    # Japanese shapes win where the languages share a code point.
    for language in ("ja", "cn", "tw", "kr"):
        for code, advance, rows in glyphs(load(language, style), cell):
            if code in chosen or not (code in han or code in HANGUL or symbol(code)):
                continue
            half = 0xFF61 <= code <= 0xFFDC
            if advance != (cell // 2 if half else cell):
                continue
            chosen[code] = rows
    missing = (han | HANGUL) - chosen.keys()
    data = b"".join(row.to_bytes(cell // 8, "big") for code in sorted(chosen) for row in chosen[code])
    print(f"{name}: {len(chosen)} glyphs, {len(data) + 2 * len(chosen)} bytes, {len(missing)} not in the source")
    codes = [str(code) for code in sorted(chosen)]
    lines = [f"\ninline constexpr uint16_t {name}Codes[] = {{"]
    lines += ["  " + ", ".join(codes[i:i + 16]) + "," for i in range(0, len(codes), 16)]
    lines += ["};", f"inline constexpr uint8_t {name}Bits[] = {{"]
    lines += ["  " + ",".join(map(str, data[i:i + 32])) + "," for i in range(0, len(data), 32)]
    return "\n".join(lines) + "\n};\n"


HEADER = """// Japanese, Chinese, and Korean bitmaps from the /efont/ project. See fonts/EFONT.txt.
// Generated by scripts/generate-wide-fonts.py. Each glyph is a square of 1-bit rows.
#pragma once
#include <stdint.h>
"""

if __name__ == "__main__":
    output = HEADER + pack("WideTitle", 24, "24_b", COMMON) + pack("WideLabel", 16, "16", ALL)
    (ROOT / "MediaDeck/WideFonts.h").write_text(output)
