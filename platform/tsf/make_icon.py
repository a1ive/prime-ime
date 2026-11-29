# SPDX-License-Identifier: MPL-2.0
"""Write prime.ico: the PRIME profile icon (white "P" on a blue square).

Run after changing the drawing: python platform/tsf/make_icon.py
"""
import struct
import sys
from pathlib import Path

BLUE = (0, 103, 192)
WHITE = (255, 255, 255)
SIZES = (16, 20, 24, 32, 48)

# The "P" as rectangles in a unit square: (x0, y0, x1, y1).
GLYPH = (
    (0.28, 0.18, 0.42, 0.82),  # stem
    (0.28, 0.18, 0.66, 0.31),  # top bar
    (0.28, 0.48, 0.66, 0.61),  # middle bar
    (0.60, 0.24, 0.73, 0.55),  # bowl
)


def pixel(n, x, y):
    # Rounded corners: radius n/6, transparent outside.
    r = n / 6
    cx = min(max(x + 0.5, r), n - r)
    cy = min(max(y + 0.5, r), n - r)
    if (x + 0.5 - cx) ** 2 + (y + 0.5 - cy) ** 2 > r * r:
        return (0, 0, 0, 0)
    u, v = (x + 0.5) / n, (y + 0.5) / n
    for x0, y0, x1, y1 in GLYPH:
        if x0 <= u < x1 and y0 <= v < y1:
            return WHITE + (255,)
    return BLUE + (255,)


def image(n):
    rows = []
    for y in range(n - 1, -1, -1):  # bottom-up
        row = b""
        for x in range(n):
            r, g, b, a = pixel(n, x, y)
            row += bytes((b, g, r, a))
        rows.append(row)
    mask_row = ((n + 31) // 32) * 4
    header = struct.pack("<IiiHHIIiiII", 40, n, 2 * n, 1, 32, 0, 0, 0, 0, 0, 0)
    return header + b"".join(rows) + bytes(mask_row * n)


def main():
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).with_name("prime.ico")
    images = [image(n) for n in SIZES]
    data = struct.pack("<HHH", 0, 1, len(images))
    offset = 6 + 16 * len(images)
    for n, img in zip(SIZES, images):
        data += struct.pack("<BBBBHHII", n % 256, n % 256, 0, 0, 1, 32, len(img), offset)
        offset += len(img)
    out.write_bytes(data + b"".join(images))


if __name__ == "__main__":
    main()
