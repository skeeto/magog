#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.11"
# dependencies = ["pillow"]
# ///
"""Draw magog's icon and build assets/magog.ico from it.

  uv run tools/icons.py [--out assets] [--offsets]

The artwork is drawn here, at 1024 pixels: a rounded tile in the accent
blue, with a stack of three installer boxes and a downward arrow over
them. From it, magog.ico (src/gui_win32.cpp): 32-bit BMPs from 16 to 64
pixels, then a 256-pixel PNG, in that order, as the .incbin slices
there expect (rerun with --offsets to print them). After prospero's
tools/icons.py, whose ICO writer this is.

This is free and unencumbered software released into the public domain.
"""

import argparse
import io
import struct

from PIL import Image, ImageDraw, ImageFilter

BMPS = [16, 20, 24, 32, 40, 48, 64]
PNG = 256
S = 1024


def art():
    im = Image.new("RGBA", (S, S))
    d = ImageDraw.Draw(im)
    # The tile, its top a lighter blue than its bottom
    grad = Image.new("RGBA", (S, S))
    top, bot = (40, 132, 230), (0, 84, 166)
    for y in range(S):
        f = y/(S - 1)
        grad.paste(tuple(round(a + (b - a)*f) for a, b in zip(top, bot)) + (255,),
                   (0, y, S, y + 1))
    mask = Image.new("L", (S, S))
    ImageDraw.Draw(mask).rounded_rectangle((40, 40, S - 41, S - 41), 190, fill=255)
    im.paste(grad, (0, 0), mask)
    # Three boxes, stacked
    white = (255, 255, 255, 255)
    shade = (214, 230, 248, 255)
    for i, y in enumerate((650, 520, 390)):
        x0, x1 = 230 + 20*i, 794 - 20*i
        d.rounded_rectangle((x0, y, x1, y + 110), 26, fill=white if i == 0 else shade)
        d.rectangle((x0 + 40, y + 46, x1 - 40, y + 64), fill=(0, 84, 166, 255))
    # The arrow, down into them
    cx = S//2
    d.rectangle((cx - 52, 130, cx + 52, 300), fill=white)
    d.polygon([(cx - 140, 280), (cx + 140, 280), (cx, 400)], fill=white)
    return im


def scaled(im, n):
    im = im.resize((n, n), Image.LANCZOS)
    if n <= 32:
        rgb = im.convert("RGB").filter(ImageFilter.UnsharpMask(1, 60, 2))
        rgb.putalpha(im.getchannel("A"))
        im = rgb
    return im


def dib(im):
    """A 32-bit BMP icon image: header, bottom-up BGRA, then AND mask."""
    n = im.width
    hdr = struct.pack("<IiiHHIIiiII", 40, n, 2*n, 1, 32, 0, 0, 0, 0, 0, 0)
    px = im.tobytes("raw", "BGRA", 0, -1)
    stride = (n + 31)//32*4
    mask = bytearray()
    a = im.getchannel("A").transpose(Image.FLIP_TOP_BOTTOM).tobytes()
    for y in range(n):
        row = bytearray(stride)
        for x in range(n):
            if a[y*n + x] == 0:
                row[x//8] |= 0x80 >> (x % 8)
        mask += row
    return hdr + px + bytes(mask)


def png(im):
    b = io.BytesIO()
    im.save(b, "PNG", optimize=True)
    return b.getvalue()


def ico(im):
    images = [dib(scaled(im, n)) for n in BMPS] + [png(scaled(im, PNG))]
    sizes = BMPS + [PNG]
    out = struct.pack("<HHH", 0, 1, len(images))
    off = 6 + 16*len(images)
    for n, d in zip(sizes, images):
        out += struct.pack("<BBBBHHII", n % 256, n % 256, 0, 0, 1, 32, len(d), off)
        off += len(d)
    return out + b"".join(images)


def offsets(path):
    with open(path, "rb") as f:
        data = f.read()
    _, _, count = struct.unpack_from("<HHH", data)
    for i in range(count):
        e = 6 + 16*i
        w = data[e] or 256
        size, off = struct.unpack_from("<II", data, e + 8)
        print(f"entry {e}, 12; {w}x{w} at {off}, {size} bytes")


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--out", default="assets")
    p.add_argument("--offsets", action="store_true",
                   help="print magog.ico's layout, build nothing")
    args = p.parse_args()
    if not args.offsets:
        with open(f"{args.out}/magog.ico", "wb") as f:
            f.write(ico(art()))
    offsets(f"{args.out}/magog.ico")


if __name__ == "__main__":
    main()
