#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
r"""Regenerate docs/images/notepad-ime.png, the README screenshot.

Types the opening of the Thousand Character Classic (pinyin), the preface of
the Hunminjeongeum in modern Korean (two-set Hangul) and the first lines of
"I Am a Cat" (Japanese) into Notepad.efi under QEMU, and takes the
screenshot while the candidate window shows the conjugated 生れたか.

    python tools/qemu/readme_demo.py [--arch x64] [--stage build/uefi-x64/stage]

Needs the QEMU setup of tools/qemu/qemu_smoke.py, Pillow, and the
Noto Sans CJK font in the stage (scripts/fetch-deps.ps1 -NotoCJK).
The candidate positions depend on the dictionaries: if they change, check
the keys below with build/sdl/prime_harness.exe first.
"""

import argparse
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

# Pinyin, page size 5: 2 = 日月, then 盈 and 昃 on later pages; 辰, then 宿 (xiù)
# on page 11; '.' commits the highlighted candidate and the rest.
CHINESE = ("tiandixuanhuang,yuzhouhonghuang.{ret}"
           "riyueyingze2{pgdn}{pgdn}2{pgdn}{pgdn}4,"
           "chenxiuliezhang{pgdn}3" + "{pgdn}" * 10 + "31.{ret}"
           "hanlaishuwang,qiushoudongcang.{ret}{ret}")

KOREAN = """\
나라의 말이 중국과 달라 문자와 서로 통하지 아니하므로
이런 까닭으로 어리석은 백성이 이르고자 하는 바가 있어도
마침내 제 뜻을 능히 펴지 못하는 사람이 많으니라.
내가 이를 위하여 가엾게 여겨 새로 스물여덟 글자를 만드니
사람마다 하여금 쉬이 익혀 날마다 씀에 편안케 하고자 할 따름이니라.
"""

# Space converts; → moves to the next segment; 2 = 無い; ↓↓↓ = 生れたか.
JAPANESE = ("wagahaihanekodearu. {ret}"
            "namaehamadanai. {right}{right}2{ret}"
            "dokodeumaretakatontokentougatukanu. {right}{down}{down}{down}")

# Two-set (dubeolsik) keys, as in methods/hangul/hangul2.ini.
JAMO_KEY = {
    "ㅂ": "q", "ㅈ": "w", "ㄷ": "e", "ㄱ": "r", "ㅅ": "t", "ㅛ": "y", "ㅕ": "u", "ㅑ": "i",
    "ㅐ": "o", "ㅔ": "p", "ㅁ": "a", "ㄴ": "s", "ㅇ": "d", "ㄹ": "f", "ㅎ": "g", "ㅗ": "h",
    "ㅓ": "j", "ㅏ": "k", "ㅣ": "l", "ㅋ": "z", "ㅌ": "x", "ㅊ": "c", "ㅍ": "v", "ㅠ": "b",
    "ㅜ": "n", "ㅡ": "m", "ㅃ": "Q", "ㅉ": "W", "ㄸ": "E", "ㄲ": "R", "ㅆ": "T", "ㅒ": "O",
    "ㅖ": "P", "ㅘ": "hk", "ㅙ": "ho", "ㅚ": "hl", "ㅝ": "nj", "ㅞ": "np", "ㅟ": "nl",
    "ㅢ": "ml", "ㄳ": "rt", "ㄵ": "sw", "ㄶ": "sg", "ㄺ": "fr", "ㄻ": "fa", "ㄼ": "fq",
    "ㄽ": "ft", "ㄾ": "fx", "ㄿ": "fv", "ㅀ": "fg", "ㅄ": "qt",
}
INITIALS = "ㄱㄲㄴㄷㄸㄹㅁㅂㅃㅅㅆㅇㅈㅉㅊㅋㅌㅍㅎ"
MEDIALS = "ㅏㅐㅑㅒㅓㅔㅕㅖㅗㅘㅙㅚㅛㅜㅝㅞㅟㅠㅡㅢㅣ"
FINALS = " ㄱㄲㄳㄴㄵㄶㄷㄹㄺㄻㄼㄽㄾㄿㅀㅁㅂㅄㅅㅆㅇㅈㅊㅋㅌㅍㅎ"

PUNCT = {".": "dot", ",": "comma", "'": "apostrophe", " ": "spc", "\n": "ret"}


def hangul_keys(text):
    out = []
    for ch in text:
        o = ord(ch) - 0xAC00
        if 0 <= o < 11172:
            ini, med, fin = o // 588, o % 588 // 28, o % 28
            out.append(JAMO_KEY[INITIALS[ini]] + JAMO_KEY[MEDIALS[med]]
                       + (JAMO_KEY[FINALS[fin]] if fin else ""))
        else:
            out.append(ch)
    return "".join(out)


def steps(keys):
    """qemu_smoke.py steps: runs of a-z / 0-9 are typed, {name} is a sendkey."""
    out, i = [], 0
    while i < len(keys):
        c = keys[i]
        if c == "{":
            j = keys.index("}", i)
            out.append("key:" + keys[i + 1:j])
            i = j + 1
        elif c.islower() or c.isdigit():
            j = i
            while j < len(keys) and (keys[j].islower() or keys[j].isdigit()):
                j += 1
            out.append("type:" + keys[i:j])
            i = j
        else:
            out.append("key:" + (f"shift-{c.lower()}" if c.isupper() else PUNCT[c]))
            i += 1
    return ";".join(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--arch", choices=("x64", "aa64"), default="x64")
    ap.add_argument("--stage", help="staging dir (default build/uefi-<arch>/stage)")
    ap.add_argument("--output", default=os.path.join(ROOT, "docs", "images", "notepad-ime.png"))
    args = ap.parse_args()

    out = os.path.join(ROOT, "build", "qemu-smoke", "readme-demo")
    script = ";".join([
        "wait:30", "key:f12", "wait:2", steps(CHINESE),
        "key:f11", "wait:2", steps(hangul_keys(KOREAN) + "\n"),
        "key:f11", "wait:15", steps(JAPANESE), "wait:2", "shot:demo",
        "key:ret", "key:ctrl-q", "wait:2"])
    cmd = [sys.executable, os.path.join(ROOT, "tools", "qemu", "qemu_smoke.py"),
           "--arch", args.arch, "--out", out, "--app", "Notepad.efi demo.txt",
           "--set", "display.resolution=800x600",
           "--set", "ime.methods=pinyin, hangul2, japanese", "--steps", script]
    if args.stage:
        cmd += ["--stage", args.stage]
    subprocess.run(cmd, check=True)

    from PIL import Image
    im = Image.open(os.path.join(out, "demo.ppm")).convert("RGB")
    im.quantize(colors=256, method=Image.Quantize.MEDIANCUT).save(args.output, optimize=True)
    print("wrote", args.output)


if __name__ == "__main__":
    sys.exit(main())
