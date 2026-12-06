#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Bakes Bengali text support for the kernel text engine.

Bengali needs shaping: vowel signs move around consonants, consonants join
into conjuncts, ra (U+09B0) becomes a reph or a ra-phala. A full shaper is far too big
for the kernel, so the shaping is done here at build time with HarfBuzz, and
the kernel gets ready-made pictures for

  * every Bengali character on its own (marks drawn as zero-width glyphs),
  * every consonant with every vowel sign,
  * every consonant with hasanta, ya-phala, ra-phala and reph,
  * a list of common conjuncts.

At run time the kernel looks for the longest prepared sequence and puts
anything left over together from single glyphs (fb_draw_text).

Needs: pip install uharfbuzz freetype-py
Font: Noto Sans Bengali (SIL Open Font License), assets/sources/fonts.
"""
import os, sys

FONT_DIR = "assets/sources/fonts/Noto_Sans_Bengali"
LATIN_DIR = "assets/sources/fonts/Inter"
OUT_PATH = "assets/generated/bengali_font.h"

# Bengali faces, each paired with the Latin face whose baseline it follows.
# The kernel maps every RITOS_FONT_* id onto one of these (see
# bengali_face() in kernel/drivers/framebuffer.c).
FACES = [
    ("NotoSansBengali-Regular.ttf", 13, "Inter-Regular.otf"),    # small
    ("NotoSansBengali-Regular.ttf", 15, "Inter-Regular.otf"),    # body
    ("NotoSansBengali-Bold.ttf",    15, "Inter-SemiBold.otf"),   # body bold
    ("NotoSansBengali-Regular.ttf", 14, "Inter-Medium.otf"),     # title
    ("NotoSansBengali-Bold.ttf",    22, "Inter-SemiBold.otf"),   # h2
    ("NotoSansBengali-Bold.ttf",    18, "Inter-SemiBold.otf"),   # subtitle
    ("NotoSansBengali-Regular.ttf", 12, "Inter-Regular.otf"),    # caption
]

HASANTA = "\u09CD"
CONSONANTS = [chr(c) for c in range(0x0995, 0x09BA)
              if c not in (0x09A9, 0x09B1, 0x09B3, 0x09B4, 0x09B5)]
CONSONANTS += ["\u09DC", "\u09DD", "\u09DF"]                  # \u09A1\u09BC \u09A2\u09BC \u09AF\u09BC
VOWELS = [chr(c) for c in range(0x0985, 0x0995)
          if c not in (0x098D, 0x098E, 0x0991, 0x0992)]
VOWEL_SIGNS = ["\u09BE", "\u09BF", "\u09C0", "\u09C1", "\u09C2", "\u09C3",
               "\u09C7", "\u09C8", "\u09CB", "\u09CC"]
OTHER = ["\u0981", "\u0982", "\u0983", "\u09BC", "\u09CD", "\u09D7", "\u09CE",
         "\u09F3", "।", "॥"] + [chr(c) for c in range(0x09E6, 0x09F0)]

# Common conjuncts (two and three consonants)
CONJUNCTS = """
\u0995\u09CD\u0995 \u0995\u09CD\u099F \u0995\u09CD\u09A4 \u0995\u09CD\u09AC \u0995\u09CD\u09AE \u0995\u09CD\u09B2 \u0995\u09CD\u09B7 \u0995\u09CD\u09B8 \u0997\u09CD\u0997 \u0997\u09CD\u09A7 \u0997\u09CD\u09A8 \u0997\u09CD\u09AC \u0997\u09CD\u09AE \u0997\u09CD\u09B2 \u0998\u09CD\u09A8 \u0999\u09CD\u0995 \u0999\u09CD\u0996 \u0999\u09CD\u0997 \u0999\u09CD\u0998
\u099A\u09CD\u099A \u099A\u09CD\u099B \u099A\u09CD\u099E \u099C\u09CD\u099C \u099C\u09CD\u099D \u099C\u09CD\u099E \u099C\u09CD\u09AC \u099E\u09CD\u099A \u099E\u09CD\u099B \u099E\u09CD\u099C \u099E\u09CD\u099D \u099F\u09CD\u099F \u099F\u09CD\u09AC \u09A1\u09CD\u09A1 \u09A3\u09CD\u099F \u09A3\u09CD\u09A0 \u09A3\u09CD\u09A1 \u09A3\u09CD\u09A3 \u09A3\u09CD\u09AC
\u09A4\u09CD\u09A4 \u09A4\u09CD\u09A5 \u09A4\u09CD\u09A8 \u09A4\u09CD\u09AC \u09A4\u09CD\u09AE \u09A6\u09CD\u09A6 \u09A6\u09CD\u09A7 \u09A6\u09CD\u09AC \u09A6\u09CD\u09AD \u09A6\u09CD\u09AE \u09A7\u09CD\u09A8 \u09A7\u09CD\u09AC \u09A8\u09CD\u099F \u09A8\u09CD\u09A0 \u09A8\u09CD\u09A1 \u09A8\u09CD\u09A4 \u09A8\u09CD\u09A5 \u09A8\u09CD\u09A6 \u09A8\u09CD\u09A7 \u09A8\u09CD\u09A8
\u09A8\u09CD\u09AC \u09A8\u09CD\u09AE \u09A8\u09CD\u09B8 \u09AA\u09CD\u099F \u09AA\u09CD\u09A4 \u09AA\u09CD\u09A8 \u09AA\u09CD\u09AA \u09AA\u09CD\u09B2 \u09AA\u09CD\u09B8 \u09AB\u09CD\u09B2 \u09AC\u09CD\u099C \u09AC\u09CD\u09A6 \u09AC\u09CD\u09A7 \u09AC\u09CD\u09AC \u09AC\u09CD\u09B2 \u09AD\u09CD\u09B2 \u09AE\u09CD\u09A8 \u09AE\u09CD\u09AA \u09AE\u09CD\u09AB
\u09AE\u09CD\u09AC \u09AE\u09CD\u09AD \u09AE\u09CD\u09AE \u09AE\u09CD\u09B2 \u09B2\u09CD\u0995 \u09B2\u09CD\u0997 \u09B2\u09CD\u099F \u09B2\u09CD\u09A1 \u09B2\u09CD\u09AA \u09B2\u09CD\u09AB \u09B2\u09CD\u09AC \u09B2\u09CD\u09AE \u09B2\u09CD\u09B2 \u09B6\u09CD\u099A \u09B6\u09CD\u099B \u09B6\u09CD\u09A8 \u09B6\u09CD\u09AC \u09B6\u09CD\u09AE \u09B6\u09CD\u09B2
\u09B7\u09CD\u0995 \u09B7\u09CD\u099F \u09B7\u09CD\u09A0 \u09B7\u09CD\u09A3 \u09B7\u09CD\u09AA \u09B7\u09CD\u09AB \u09B7\u09CD\u09AE \u09B8\u09CD\u0995 \u09B8\u09CD\u0996 \u09B8\u09CD\u099F \u09B8\u09CD\u09A4 \u09B8\u09CD\u09A5 \u09B8\u09CD\u09A8 \u09B8\u09CD\u09AA \u09B8\u09CD\u09AB \u09B8\u09CD\u09AC \u09B8\u09CD\u09AE \u09B8\u09CD\u09B2 \u09B9\u09CD\u09A3
\u09B9\u09CD\u09A8 \u09B9\u09CD\u09AC \u09B9\u09CD\u09AE \u09B9\u09CD\u09B2 \u0995\u09CD\u09B7\u09CD\u09AE \u0995\u09CD\u09B7\u09CD\u09A3 \u0995\u09CD\u09B7\u09CD\u09AF \u0999\u09CD\u0995\u09CD\u09B7 \u09A8\u09CD\u09A4\u09CD\u09B0 \u09A8\u09CD\u09A4\u09CD\u09AC \u09A8\u09CD\u09A6\u09CD\u09B0 \u09A8\u09CD\u09A7\u09CD\u09B0 \u09B8\u09CD\u09A4\u09CD\u09B0 \u09AE\u09CD\u09AA\u09CD\u09B0 \u09B8\u09CD\u09AA\u09CD\u09B0
\u09B7\u09CD\u099F\u09CD\u09B0 \u09A4\u09CD\u09A4\u09CD\u09AC \u09A8\u09CD\u09A4\u09CD\u09AF \u09B8\u09CD\u09A5\u09CD\u09AF \u0995\u09CD\u09A4\u09CD\u09B0 \u099C\u09CD\u099C\u09CD\u09AC \u09A6\u09CD\u09AC\u09CD\u09AF \u0995\u09CD\u09B8\u09CD\u099F
""".split()


def sequences():
    out = []
    seen = set()
    def add(s):
        if s not in seen:
            seen.add(s)
            out.append(s)
    for c in CONSONANTS + VOWELS + VOWEL_SIGNS + OTHER:
        add(c)
    for c in CONSONANTS:
        for v in VOWEL_SIGNS:
            add(c + v)
        add(c + HASANTA)
        add(c + HASANTA + "\u09AF")          # ya-phala
        add(c + HASANTA + "\u09B0")          # ra-phala
        add("\u09B0" + HASANTA + c)          # reph
    for j in CONJUNCTS:
        add(j)
    return out


def main():
    try:
        import uharfbuzz as hb
        import freetype
    except ImportError:
        print("ERROR: needs uharfbuzz and freetype-py "
              "(pip install uharfbuzz freetype-py)", file=sys.stderr)
        sys.exit(1)

    seqs = sequences()
    faces = []
    for ttf, px, latin in FACES:
        path = os.path.join(FONT_DIR, ttf)
        latin_face = freetype.Face(os.path.join(LATIN_DIR, latin))
        latin_face.set_pixel_sizes(0, px)
        ascent = (latin_face.size.ascender + 63) >> 6

        blob = hb.Blob.from_file_path(path)
        hb_face = hb.Face(blob)
        hb_font = hb.Font(hb_face)
        hb_font.scale = (px * 64, px * 64)
        ft = freetype.Face(path)
        ft.set_pixel_sizes(0, px)

        def render_glyphs(glyphs):
            """glyphs: list of (glyph id, x 26.6, y 26.6). Returns entry."""
            layers = []
            for gid, gx, gy in glyphs:
                ft.load_glyph(gid, freetype.FT_LOAD_RENDER | freetype.FT_LOAD_TARGET_NORMAL)
                bm = ft.glyph.bitmap
                if bm.width == 0 or bm.rows == 0:
                    continue
                left = round(gx / 64) + ft.glyph.bitmap_left
                top = ascent - round(gy / 64) - ft.glyph.bitmap_top
                layers.append((left, top, bm.width, bm.rows, bytes(bm.buffer), bm.pitch))
            if not layers:
                return (0, 0, 0, 0, b"")
            x0 = min(l[0] for l in layers); y0 = min(l[1] for l in layers)
            x1 = max(l[0] + l[2] for l in layers); y1 = max(l[1] + l[3] for l in layers)
            w, h = x1 - x0, y1 - y0
            canvas = bytearray(w * h)
            for left, top, gw, gh, buf, pitch in layers:
                for yy in range(gh):
                    for xx in range(gw):
                        v = buf[yy * pitch + xx]
                        i = (top - y0 + yy) * w + (left - x0 + xx)
                        if v > canvas[i]:
                            canvas[i] = v
            return (x0, y0, w, h, bytes(canvas))

        entries = []
        bitmap = bytearray()
        for s in seqs:
            if len(s) == 1:
                # Single characters: the plain glyph, no shaping (a lone
                # vowel sign must not get a dotted circle)
                gid = ft.get_char_index(ord(s))
                if gid == 0:
                    continue
                ft.load_glyph(gid, freetype.FT_LOAD_DEFAULT)
                adv = round(ft.glyph.advance.x / 64)
                bx, by, w, h, pix = render_glyphs([(gid, 0, 0)])
            else:
                buf = hb.Buffer()
                buf.add_str(s)
                buf.guess_segment_properties()
                hb.shape(hb_font, buf, {})
                pen = 0
                glyphs = []
                for info, pos in zip(buf.glyph_infos, buf.glyph_positions):
                    if info.codepoint == 0:
                        glyphs = None
                        break
                    glyphs.append((info.codepoint, pen + pos.x_offset, pos.y_offset))
                    pen += pos.x_advance
                if glyphs is None:
                    continue
                adv = round(pen / 64)
                bx, by, w, h, pix = render_glyphs(glyphs)
            entries.append(([ord(c) for c in s], adv, bx, by, w, h, len(bitmap)))
            bitmap += pix
        # Sorted by first code point, longest sequence first, for lookup
        entries.sort(key=lambda e: (e[0][0], -len(e[0]), e[0]))
        faces.append((px, ascent, entries, bytes(bitmap)))

    os.makedirs(os.path.dirname(OUT_PATH), exist_ok=True)
    with open(OUT_PATH, "w") as f:
        f.write("/* Generated by tools/generate_bengali_font.py - do not edit.\n"
                " * Noto Sans Bengali, SIL Open Font License 1.1. */\n")
        f.write("#ifndef BENGALI_FONT_H\n#define BENGALI_FONT_H\n#include <stdint.h>\n\n")
        f.write("#define BFONT_MAX_SEQUENCE 6\n\n")
        f.write("typedef struct {\n")
        f.write("    uint16_t cp[BFONT_MAX_SEQUENCE];  /* code points          */\n")
        f.write("    uint8_t  len;\n")
        f.write("    int8_t   adv;                     /* pen advance, px      */\n")
        f.write("    int8_t   bx, by;                  /* offset from pen/top  */\n")
        f.write("    uint8_t  w, h;\n")
        f.write("    uint32_t off;                     /* into face bitmap     */\n")
        f.write("} bfont_entry_t;\n\n")
        f.write("typedef struct {\n    const bfont_entry_t* entries;\n    uint16_t count;\n"
                "    const uint8_t* bitmap;\n    uint8_t ascent;   /* baseline below the line top */\n"
                "} bfont_face_t;\n\n")
        for i, (px, ascent, entries, bitmap) in enumerate(faces):
            f.write(f"/* face {i}: {px}px, {len(entries)} sequences */\n")
            f.write(f"static const bfont_entry_t g_bf{i}_entries[{len(entries)}] = {{\n")
            for cps, adv, bx, by, w, h, off in entries:
                cp = ",".join(f"0x{c:04X}" for c in cps + [0] * (6 - len(cps)))
                f.write(f"    {{{{{cp}}},{len(cps)},{adv},{bx},{by},{w},{h},{off}u}},\n")
            f.write("};\n")
            f.write(f"static const uint8_t g_bf{i}_bitmap[{max(1, len(bitmap))}] = {{\n")
            for k in range(0, len(bitmap), 24):
                f.write("    " + ",".join(str(b) for b in bitmap[k:k + 24]) + ",\n")
            if not bitmap:
                f.write("    0\n")
            f.write("};\n\n")
        f.write(f"#define BFONT_FACE_COUNT {len(faces)}\n")
        f.write("static const bfont_face_t g_bfonts[BFONT_FACE_COUNT] = {\n")
        for i, (_, ascent, entries, _) in enumerate(faces):
            f.write(f"    {{ g_bf{i}_entries, {len(entries)}, g_bf{i}_bitmap, {ascent} }},\n")
        f.write("};\n\n#endif\n")
    total = sum(len(b) for _, _, _, b in faces)
    print(f"Generated {OUT_PATH}: {len(faces)} faces, {total // 1024} KiB of glyphs")


if __name__ == "__main__":
    main()
