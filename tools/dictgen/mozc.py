# SPDX-License-Identifier: MPL-2.0
"""Normalize the Mozc OSS lexicon and grammar for dicttool."""
import argparse
from array import array
from pathlib import Path
import re
import struct
import subprocess
import sys


def lines(path):
    return path.read_text(encoding="utf-8").splitlines()


def rules(path):
    return [line.split() for line in lines(path) if line.strip() and not line.startswith("#")]


def boundary_rows(features, definitions):
    # Integer bitsets make a whole row update cheap. Earlier rules win.
    n = len(features)
    all_bits = (1 << n) - 1
    rows = [all_bits] * n
    for left, right, decision in reversed(definitions):
        def ids(pattern):
            if pattern == "*":
                return range(n)
            match = re.compile(pattern.replace("*", "[^,]+")).match
            return [i for i, feature in enumerate(features) if match(feature)]
        mask = sum(1 << i for i in ids(right))
        for i in ids(left):
            if decision == "true":
                rows[i] |= mask
            else:
                rows[i] &= ~mask
    rows[0] = all_bits
    return b"".join((row | 1).to_bytes((n + 7) // 8, "little") for row in rows)


def write_oracle(src, ids, special, segmenter, dest):
    # Compile the original predicate in the host test. Only its surrounding
    # C++ namespace and constants need adapting for the project's C compiler.
    code = subprocess.check_output([sys.executable, "-B",
                                    "-Wignore:codecs.open() is deprecated:DeprecationWarning",
                                    src / "converter/gen_segmenter_code.py",
                                    ids, special, segmenter]).decode("utf-8")
    code = code.strip().removeprefix("namespace  {").removesuffix("}   // namespace")
    dest.write_text(code.replace("constexpr int ", "static const int "), encoding="utf-8")


def grammar(src, dest):
    data = src / "data"
    oss, rule = data / "dictionary_oss", data / "rules"
    ids, special = oss / "id.def", rule / "special_pos.def"
    features = [feature for i, feature in rules(ids)]
    base = len(features)
    features.extend(row[0] for row in rules(special))
    n = len(features)
    segmenter = rule / "segmenter.def"
    bits = boundary_rows(features, rules(segmenter))
    write_oracle(src, ids, special, segmenter, dest / "mozc_segmenter.inc")
    (dest / "boundaries").write_bytes(bits)

    patterns = [(side, re.compile("^" + pat.replace("*", "[^,]+") +
                                  ("" if pat.endswith(",") else "(?:,|$)")), int(cost))
                for side, pat, cost in rules(rule / "boundary.def")]
    penalties = bytearray()
    for i, feature in enumerate(features):
        for end in ("PREFIX", "SUFFIX"):
            cost = next((c for side, pat, c in patterns if side == end and pat.match(feature)), 0)
            penalties.extend(struct.pack("<H", cost if i < base else 0))
    subprocess.check_call([sys.executable, "-B", src / "converter/gen_boundary_data.py",
                                      "--boundary_def", rule / "boundary.def", "--id_def", ids,
                                      "--special_pos", special, "--output", dest / "mozc-penalties"])
    if (dest / "mozc-penalties").read_bytes() != penalties:
        raise ValueError("prefix/suffix cost mismatch")
    (dest / "penalties").write_bytes(penalties)
    print(f"Generated {n*n} boundary decisions; verified {2*n} POS penalties")

    with (oss / "connection_single_column.txt").open() as f:
        if int(next(f)) != base:
            raise ValueError("connection matrix dimension")
        raw = array("H", map(int, f))
    if len(raw) != base*base:
        raise ValueError("truncated connection matrix")
    matrix = array("H")
    for r in range(n):
        if r < base:
            matrix.extend(raw[r*base:(r+1)*base])
            matrix.extend([30000 if r else 0] * (n-base))
        else:
            matrix.extend([0] + [30000] * (n-1))
    if sys.byteorder != "little":
        matrix.byteswap()
    (dest / "reference").write_bytes(matrix.tobytes())

    for out, name in [("romaji", "romanji-hiragana"), ("halfwidth", "fullwidthkatakana-halfwidthkatakana")]:
        (dest / out).write_bytes(("\n".join(lines(data / f"preedit/{name}.tsv")) + "\n").encode())


def lexicon(src, dest):
    oss = src / "data/dictionary_oss"
    matcher = dict(rules(src / "data/rules/pos_matcher_rule.def"))
    ids = rules(oss / "id.def")
    proper = {int(i) for i, pos in ids if re.match(matcher["UniqueNoun"], pos)}
    unknown = next(i for i, pos in ids if re.match(matcher["Unknown"], pos))
    revision = "source archive"
    if (src.parent / ".git").exists():
        revision = subprocess.check_output(["git", "-C", src, "rev-parse", "HEAD"], text=True).strip()
    with (dest / "full.tsv").open("w", encoding="utf-8", newline="\n") as full, \
         (dest / "lite.tsv").open("w", encoding="utf-8", newline="\n") as lite:
        for out, profile in [(full, "full"), (lite, "lite")]:
            out.write(f"#! name=japanese-{profile}\n#! unknown_pos={unknown}\n#! source=Mozc dictionary_oss\n"
                      f"#! version={revision}\n#! license=BSD-3-Clause, IPAdic, Okinawa Dictionary\n")
        for path in sorted(oss.glob("dictionary0*.txt")):
            with path.open(encoding="utf-8") as f:
                for line in f:
                    key, left, right, cost, text, *_ = line.rstrip("\n").split("\t")
                    entry = f"{key}\t{text}\t{cost}\t{left}\t{right}\n"
                    full.write(entry)
                    if int(cost) <= (5500 if int(left) in proper else 8500):
                        lite.write(entry)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("src", type=Path)
    parser.add_argument("dest", type=Path)
    args = parser.parse_args()
    args.dest.mkdir(parents=True, exist_ok=True)
    grammar(args.src, args.dest)
    lexicon(args.src, args.dest)
