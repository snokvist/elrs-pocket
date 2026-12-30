#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""frame.py SCREEN.png OUT.png: a picture of the app's screen (Fn+P, 320x170) in a plain frame, for the README. Needs Pillow.
The frame is made up, and no drawing of the board. The screen's own pixels are only made three times as large, not smoothed."""
import sys

from PIL import Image, ImageChops, ImageDraw, ImageFilter

K, S = 3, 4  # how much larger the screen gets; the frame is drawn so many times finer, then made smaller
ORANGE = (255, 90, 31)

screen = Image.open(sys.argv[1]).convert("RGB")
if screen.size != (320, 170):
    sys.exit(f"{sys.argv[1]}: {screen.size[0]}x{screen.size[1]}, not 320x170")
sw, sh = screen.width * K, screen.height * K
side, top, bottom, glass, shadow = 44, 44, 64, 16, 36
bw, bh = sw + 2 * side, sh + top + bottom
W, H = bw + 2 * shadow, bh + 2 * shadow


def shape(x, y, w, h, r):
    m = Image.new("L", (W * S, H * S), 0)
    ImageDraw.Draw(m).rounded_rectangle((x * S, y * S, (x + w) * S - 1, (y + h) * S - 1), r * S, fill=255)
    return m.resize((W, H), Image.LANCZOS)


def down(a, b, y0, h):
    g = Image.new("RGB", (1, H))
    for y in range(H):
        t = min(max((y - y0) / h, 0), 1)
        g.putpixel((0, y), tuple(round(p + (q - p) * t) for p, q in zip(a, b)))
    return g.resize((W, H))


out = Image.new("RGBA", (W, H), (0, 0, 0, 0))
body = shape(shadow, shadow, bw, bh, 40)
dark = ImageChops.offset(body, 0, 10).filter(ImageFilter.GaussianBlur(14)).point(lambda v: v * 90 // 255)
out.putalpha(dark)
layer = lambda colours, mask: out.alpha_composite(Image.merge("RGBA", (*colours.split(), mask)))
layer(down((92, 99, 112), (34, 38, 46), shadow, bh), body)  # the edge
layer(down((50, 55, 65), (27, 30, 37), shadow, bh), shape(shadow + 2, shadow + 2, bw - 4, bh - 4, 38))
sx, sy = shadow + side, shadow + top
layer(Image.new("RGB", (W, H), (5, 6, 8)), shape(sx - glass, sy - glass, sw + 2 * glass, sh + 2 * glass, 20))
out.paste(screen.resize((sw, sh), Image.NEAREST), (sx, sy))
layer(Image.new("RGB", (W, H), ORANGE), shape(W // 2 - 60, sy + sh + glass + 14, 120, 6, 3))
out.save(sys.argv[2], optimize=True)
