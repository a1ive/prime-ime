#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Check that every function a DLL imports exists on Windows 7.

PrimeTsf.dll runs on Windows 7 with the YY-Thunks import libraries
(platform/tsf/CMakeLists.txt): what Windows 7 lacks must be thunked, never
imported. The export lists come from the YY-Thunks package
(Config/<arch>/6.1.7600.txt: one [name.dll] section per DLL, then
ordinal=name lines). Delay-load imports are not checked.

Example:

    check_win7_imports.py ref/YY-Thunks-1.2.3/Config/x64/6.1.7600.txt PrimeTsf.dll
"""

import argparse
import re
import struct
import sys


def read_exports(path):
    """{dll (lower case): (set of ordinals, set of names)}"""
    exports = {}
    current = None
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.strip()
            m = re.fullmatch(r"\[(.+)\]", line)
            if m:
                current = exports.setdefault(m.group(1).lower(), (set(), set()))
            elif current is not None and "=" in line:
                ordinal, name = line.split("=", 1)
                if ordinal.strip().isdigit():
                    current[0].add(int(ordinal))
                current[1].add(name.strip())
    return exports


def read_imports(path):
    """[(dll, name or ordinal)] of the import directory of a PE file."""
    with open(path, "rb") as f:
        data = f.read()

    def u16(off):
        return struct.unpack_from("<H", data, off)[0]

    def u32(off):
        return struct.unpack_from("<I", data, off)[0]

    def cstr(off):
        return data[off:data.index(b"\0", off)].decode("ascii")

    if data[:2] != b"MZ":
        raise ValueError("not a PE file")
    pe = u32(0x3C)
    if data[pe:pe + 4] != b"PE\0\0":
        raise ValueError("not a PE file")
    coff = pe + 4
    nsections = u16(coff + 2)
    opt = coff + 20
    magic = u16(opt)
    if magic == 0x20B:  # PE32+
        thunk_size, ordinal_flag, dirs = 8, 1 << 63, opt + 112
    elif magic == 0x10B:  # PE32
        thunk_size, ordinal_flag, dirs = 4, 1 << 31, opt + 96
    else:
        raise ValueError("unknown optional header")
    sections = []
    sec = opt + u16(coff + 16)
    for i in range(nsections):
        s = sec + 40 * i
        vsize, va, rawsize, raw = struct.unpack_from("<IIII", data, s + 8)
        sections.append((va, max(vsize, rawsize), raw))

    def offset(rva):
        for va, size, raw in sections:
            if va <= rva < va + size:
                return rva - va + raw
        raise ValueError(f"RVA {rva:#x} outside the sections")

    import_rva = u32(dirs + 8)
    if not import_rva:
        return []
    result = []
    desc = offset(import_rva)
    while True:
        lookup, _, _, name_rva, iat = struct.unpack_from("<IIIII", data, desc)
        if not name_rva:
            break
        dll = cstr(offset(name_rva))
        t = offset(lookup or iat)
        while True:
            value = int.from_bytes(data[t:t + thunk_size], "little")
            if not value:
                break
            if value & ordinal_flag:
                result.append((dll, value & 0xFFFF))
            else:
                result.append((dll, cstr(offset(value & 0x7FFFFFFF) + 2)))
            t += thunk_size
        desc += 20
    return result


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("exports", help="YY-Thunks Config/<arch>/6.1.7600.txt")
    ap.add_argument("dll", help="the PE file to check")
    args = ap.parse_args()

    exports = read_exports(args.exports)
    imports = read_imports(args.dll)
    missing = []
    for dll, what in imports:
        ordinals, names = exports.get(dll.lower(), (set(), set()))
        if what not in (ordinals if isinstance(what, int) else names):
            missing.append(f"{dll}!{'#' if isinstance(what, int) else ''}{what}")
    if missing:
        print(f"{args.dll}: not on Windows 7 (thunk it, or load it with GetProcAddress):",
              file=sys.stderr)
        for m in missing:
            print(f"  {m}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
