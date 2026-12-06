#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Turn a picture into a RitOS program icon (64x64 ARGB, as stored in .rbx).

    python3 png_to_icon.py icon.png icon.argb

Needs Pillow (pip install pillow). Any size works; the picture is fitted
into a square with transparent edges.
"""
import struct
import sys

from PIL import Image

SIZE = 64


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 1
    img = Image.open(sys.argv[1]).convert("RGBA")
    img.thumbnail((SIZE, SIZE), Image.LANCZOS)
    canvas = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    canvas.paste(img, ((SIZE - img.width) // 2, (SIZE - img.height) // 2), img)
    with open(sys.argv[2], "wb") as f:
        for r, g, b, a in canvas.getdata():
            f.write(struct.pack("<I", (a << 24) | (r << 16) | (g << 8) | b))
    return 0


if __name__ == "__main__":
    sys.exit(main())
