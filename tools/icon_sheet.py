"""Packs the menu background's icons into one small texture sheet.

    python tools/icon_sheet.py <folder with the icon PNGs> assets/editor_icons.png

The icons (white, 500 px high) are scaled to 176 px, enough for 4K, coloured,
and laid out in two rows. Prints the table src/ve/vui.cpp uses (kIcons).
"""
import glob
import os
import sys

from PIL import Image

NAMES = ["Stop", "Next", "Rewind", "Previous", "Pause", "Play", "Forward"]  # in file-name order
ROWS = [[0, 1, 2, 4], [3, 5, 6]]
HEIGHT, PAD = 176, 4
COLOUR = (0xA6, 0xA8, 0xC8)  # the menu ink's blue, lightened; drawn faintly
LEVELS = 16                  # steps of coverage: indistinguishable here, much smaller


def main(folder, out):
    files = sorted(glob.glob(os.path.join(folder, "*.png")))
    assert len(files) == len(NAMES), "expected %d icons, found %d" % (len(NAMES), len(files))
    icons = []
    for f in files:
        a = Image.open(f).convert("RGBA").getchannel("A")
        icons.append(a.resize((round(a.width * HEIGHT / a.height), HEIGHT), Image.LANCZOS))
    width = max(sum(icons[i].width + PAD for i in r) + PAD for r in ROWS)
    sheet = Image.new("L", (width, len(ROWS) * (HEIGHT + PAD) + PAD))
    place, y = {}, PAD
    for r in ROWS:
        x = PAD
        for i in r:
            sheet.paste(icons[i], (x, y))
            place[i] = (x, y, icons[i].width)
            x += icons[i].width + PAD
        y += HEIGHT + PAD
    # One colour, its coverage in the palette's transparency.
    p = sheet.point(lambda v: (v * (LEVELS - 1) + 127) // 255).convert("L")
    img = Image.frombytes("P", p.size, p.tobytes())
    img.putpalette(list(COLOUR) * LEVELS)
    img.save(out, optimize=True, bits=4, transparency=bytes(v * 255 // (LEVELS - 1) for v in range(LEVELS)))
    print("%s: %d x %d, %d bytes" % (out, *sheet.size, os.path.getsize(out)))
    for i, n in enumerate(NAMES):
        print("    {%d, %d, %d}, // %s" % (*place[i], n))


main(*sys.argv[1:3])
