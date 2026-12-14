#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: MIT
#
# An image (PNG) as an overlay picture for the demo: "OV32", width and height
# (u32 little endian), then ARGB8888 pixels as little-endian u32 0xAARRGGBB,
# the layout of the PPA's ARGB8888 mode.
#
#   tools/img2ov.py in.png out.ov [width]
import struct
import sys

from PIL import Image


def main():
    src, out = sys.argv[1], sys.argv[2]
    img = Image.open(src).convert("RGBA")
    if len(sys.argv) > 3:
        w = int(sys.argv[3])
        img = img.resize((w, round(img.height * w / img.width)), Image.LANCZOS)
    w, h = img.size
    data = bytearray(b"OV32" + struct.pack("<II", w, h))
    for r, g, b, a in img.get_flattened_data() if hasattr(img, "get_flattened_data") else img.getdata():
        data += struct.pack("<I", a << 24 | r << 16 | g << 8 | b)
    open(out, "wb").write(data)
    print(f"{out}: {w}x{h}, {len(data)} bytes")


if __name__ == "__main__":
    main()
