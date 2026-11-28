#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Convert GNU Unifont .hex files into PRIME's unifont*.bin format.

The format is documented in widgets/font/prime_unifont_format.h; keep the
two in sync.

Example (plan.md section 9.2):

    fontgen.py -o unifont.bin \
        unifont-18.0.01.hex unifont_upper-18.0.01.hex \
        --combining unifont-combining-18.0.01.txt

Later input files override glyphs from earlier ones, so for the Japanese
variant list unifont_upper first and unifont_jp last.
"""

import argparse
import os
import re
import struct
import sys

MAGIC = b"PRIMEFNT"
VERSION = 1
HEADER_SIZE = 64
RANGE_SIZE = 16
HEIGHT = 16
DESCENT = 2
RANGE_COMBINING = 0x0001
MAX_RANGE_COUNT = 0xFFFF

HEADER_FMT = "<8sHHHHIIIIIIIII12s"
RANGE_FMT = "<IHBbII"
assert struct.calcsize(HEADER_FMT) == HEADER_SIZE
assert struct.calcsize(RANGE_FMT) == RANGE_SIZE


def parse_hex(path, glyphs):
    with open(path, "r", encoding="ascii") as f:
        for lineno, line in enumerate(f, 1):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            cp_s, sep, data = line.partition(":")
            if not sep:
                raise SystemExit(f"{path}:{lineno}: missing ':'")
            cp = int(cp_s, 16)
            if len(data) % (HEIGHT * 2) != 0 or not re.fullmatch(r"[0-9A-Fa-f]+", data):
                raise SystemExit(f"{path}:{lineno}: bad glyph data length {len(data)}")
            width = len(data) * 4 // HEIGHT
            if width not in (8, 16, 24, 32):
                raise SystemExit(f"{path}:{lineno}: unsupported width {width}")
            glyphs[cp] = (width, bytes.fromhex(data))


def parse_combining(path):
    offsets = {}
    with open(path, "r", encoding="ascii") as f:
        for lineno, line in enumerate(f, 1):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            cp_s, _, off_s = line.partition(":")
            off = int(off_s) if off_s else 0
            if not -128 <= off <= 127:
                raise SystemExit(f"{path}:{lineno}: offset out of range")
            offsets[int(cp_s, 16)] = off
    return offsets


def parse_ranges(specs):
    out = []
    for spec in specs:
        lo, _, hi = spec.partition("-")
        lo = int(lo, 16)
        hi = int(hi, 16) if hi else lo
        out.append((lo, hi))
    return out


def build(glyphs, combining, info):
    ranges = []
    bitmaps = bytearray()
    cur = None  # [first, count, width, x_offset, bitmap, flags]
    for cp in sorted(glyphs):
        width, data = glyphs[cp]
        comb = cp in combining
        xoff = combining.get(cp, 0)
        flags = RANGE_COMBINING if comb else 0
        if (cur is not None and cur[0] + cur[1] == cp and cur[2] == width
                and cur[3] == xoff and cur[5] == flags and cur[1] < MAX_RANGE_COUNT):
            cur[1] += 1
        else:
            if cur is not None:
                ranges.append(cur)
            cur = [cp, 1, width, xoff, len(bitmaps), flags]
        bitmaps += data
    if cur is not None:
        ranges.append(cur)

    info_bytes = info.encode("utf-8") + b"\0"
    range_offset = HEADER_SIZE
    bitmap_offset = range_offset + len(ranges) * RANGE_SIZE
    info_offset = bitmap_offset + len(bitmaps)
    file_size = info_offset + len(info_bytes)

    out = bytearray()
    out += struct.pack(HEADER_FMT, MAGIC, VERSION, HEADER_SIZE, HEIGHT, DESCENT, 0,
                       len(ranges), range_offset, len(glyphs), bitmap_offset,
                       len(bitmaps), info_offset, len(info_bytes), file_size, b"\0" * 8)
    for r in ranges:
        out += struct.pack(RANGE_FMT, *r)
    out += bitmaps
    out += info_bytes
    assert len(out) == file_size
    return bytes(out), len(ranges)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("inputs", nargs="+", help="Unifont .hex files (later override earlier)")
    ap.add_argument("-o", "--output", required=True)
    ap.add_argument("--combining", action="append", default=[],
                    help="unifont-combining.txt (code point:x offset)")
    ap.add_argument("--exclude", action="append", default=[],
                    help="hex code point range to drop, e.g. E000-F8FF")
    ap.add_argument("--info", default="",
                    help="text stored in the info block (source, version, license)")
    args = ap.parse_args(argv)

    glyphs = {}
    for path in args.inputs:
        parse_hex(path, glyphs)
    for lo, hi in parse_ranges(args.exclude):
        for cp in [c for c in glyphs if lo <= c <= hi]:
            del glyphs[cp]

    combining = {}
    for path in args.combining:
        combining.update(parse_combining(path))

    info = args.info or "GNU Unifont, converted by PRIME fontgen. License: SIL OFL-1.1."
    data, nranges = build(glyphs, combining, info)

    os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
    tmp = args.output + ".tmp"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, args.output)
    print(f"fontgen: {args.output}: {len(glyphs)} glyphs, {nranges} ranges, "
          f"{len(data)} bytes", file=sys.stderr)


if __name__ == "__main__":
    main()
