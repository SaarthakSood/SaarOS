#!/usr/bin/env python3
"""8x16 bitmap fallback font (DejaVu Sans Mono, Bitstream Vera license) for UEFI boots where there is no VGA font RAM.
Run: python3 tools/mkfont8.py   (needs Pillow). Output: assets/font8x16.bin (256 glyphs x 16 bytes, CP437-agnostic: 32..126 only)."""
from PIL import Image, ImageDraw, ImageFont
f = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", 13)
out = bytearray(256 * 16)
for c in range(32, 127):
    im = Image.new("L", (32, 32), 0); ImageDraw.Draw(im).text((0, 0), chr(c), font=f, fill=255)
    bb = im.getbbox()
    for r in range(16):
        b = 0
        for x in range(8):
            if im.getpixel((x, r + 1)) > 110: b |= 0x80 >> x
        out[c * 16 + r] = b
open("assets/font8x16.bin", "wb").write(out)
