#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Packs the wallpapers for embedding into the kernel image.

Every file in assets/sources/wallpapers/ (SVG vector art, or PNG/JPG) is
rendered in name order. The first one is the default and is kept at full
1920x1080; the others are stored at half size to keep the kernel small
(the kernel scales smoothly to the real screen, and the vector designs are
soft gradients that scale well).

Writes build/generated/wallpaperN.argb (uint32 width, uint32 height, then
little-endian ARGB pixels) and build/generated/wallpaper.s, which exports

    g_wallpaper_count   number of wallpapers
    g_wallpaper_table   pointers to the blobs

If there is no source at all one empty blob is emitted so the kernel still
links and falls back to a flat colour desktop.
"""
import io, os, struct, sys

FULL = (1920, 1080)
HALF = (960, 540)
SRC_DIR = "assets/sources/wallpapers"
OUT_DIR = "build/generated"


def sources():
    if not os.path.isdir(SRC_DIR):
        return []
    return [os.path.join(SRC_DIR, n) for n in sorted(os.listdir(SRC_DIR))
            if n.lower().endswith((".svg", ".png", ".jpg", ".jpeg", ".bmp"))]


def render(path, size):
    from PIL import Image
    if path.lower().endswith(".svg"):
        import cairosvg
        png = cairosvg.svg2png(url=path, output_width=size[0], output_height=size[1])
        return Image.open(io.BytesIO(png)).convert("RGB")
    img = Image.open(path).convert("RGB")
    sw, sh = img.size
    tw, th = size
    if sw * th >= tw * sh:                     # cover-crop to the aspect
        nw = sh * tw // th
        img = img.crop(((sw - nw) // 2, 0, (sw - nw) // 2 + nw, sh))
    else:
        nh = sw * th // tw
        img = img.crop((0, (sh - nh) // 2, sw, (sh - nh) // 2 + nh))
    return img.resize(size, Image.LANCZOS)


def write_blob(path, img):
    w, h = img.size
    raw = img.tobytes()                        # RGB
    data = bytearray(w * h * 4)
    data[0::4] = raw[2::3]                     # B
    data[1::4] = raw[1::3]                     # G
    data[2::4] = raw[0::3]                     # R
    data[3::4] = b"\xff" * (w * h)             # A
    with open(path, "wb") as f:
        f.write(struct.pack("<II", w, h))
        f.write(data)


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    blobs = []
    for i, src in enumerate(sources()):
        size = FULL if i == 0 else HALF
        out = os.path.join(OUT_DIR, f"wallpaper{i}.argb")
        write_blob(out, render(src, size))
        blobs.append(out)
        print(f"Packed {src} -> {out} ({size[0]}x{size[1]})")
    if not blobs:
        out = os.path.join(OUT_DIR, "wallpaper0.argb")
        with open(out, "wb") as f:
            f.write(struct.pack("<II", 0, 0))
        blobs.append(out)
        print("No wallpaper source found; embedded empty blob")

    with open(os.path.join(OUT_DIR, "wallpaper.s"), "w") as f:
        f.write(".section .rodata\n.align 4\n")
        f.write(".global g_wallpaper_count\ng_wallpaper_count:\n")
        f.write(f"\t.long {len(blobs)}\n")
        f.write(".global g_wallpaper_table\ng_wallpaper_table:\n")
        for i in range(len(blobs)):
            f.write(f"\t.long g_wallpaper_{i}\n")
        for i, path in enumerate(blobs):
            f.write(f".align 4\ng_wallpaper_{i}:\n\t.incbin \"{path}\"\n")
        f.write(".section .note.GNU-stack,\"\",@progbits\n")
    print("Generated build/generated/wallpaper.s")


if __name__ == "__main__":
    sys.exit(main())
