#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Sample pictures for the user's Pictures folder.

The wallpaper artwork (assets/sources/wallpapers) rendered at 640x360 and
saved as 24-bit BMP files, the format the Image Viewer opens:
build/generated/pictures/<name>.bmp
"""
import io
import os
import sys

SRC_DIR = "assets/sources/wallpapers"
OUT_DIR = "build/generated/pictures"
SIZE = (640, 360)


def main():
    from PIL import Image
    import cairosvg
    os.makedirs(OUT_DIR, exist_ok=True)
    for name in sorted(os.listdir(SRC_DIR)):
        if not name.lower().endswith(".svg"):
            continue
        png = cairosvg.svg2png(url=os.path.join(SRC_DIR, name),
                               output_width=SIZE[0], output_height=SIZE[1])
        img = Image.open(io.BytesIO(png)).convert("RGB")
        # "01-bloom.svg" -> "Bloom.bmp"
        title = os.path.splitext(name)[0].split("-", 1)[-1].capitalize()
        img.save(os.path.join(OUT_DIR, title + ".bmp"))
        print("Generated", os.path.join(OUT_DIR, title + ".bmp"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
