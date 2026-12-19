# SPDX-License-Identifier: MPL-2.0
"""Check Smart ordering and Wubi hints against the two source dictionaries."""
import argparse
from pathlib import Path
import re
import subprocess


def rows(path):
    with path.open(encoding="utf-8") as f:
        for line in f:
            if not line.startswith("#"):
                key, text, cost = line.rstrip("\n").split("\t")
                yield key, text, int(cost)


def pages(exe, data, method, codes):
    # Bound the command line when evaluating the entire vocabulary.
    if len(codes) > 500:
        out = {}
        for start in range(0, len(codes), 500):
            out.update(pages(exe, data, method, codes[start:start + 500]))
        return out
    result = subprocess.run([exe, "--data", data, "--method", method, *codes],
                            check=True, stdout=subprocess.PIPE, encoding="utf-8")
    out = {}
    for trace in result.stdout.split("== ")[1:]:
        lines = trace.splitlines()
        key = lines[0]
        assert lines[-1] == 'output ""', (key, lines[-1])
        page = re.findall(r" \d+\.\*?([^ ]+)", lines[-2])
        assert page, (key, lines[-2])
        out[key] = [item.partition("~")[::2] for item in page]
    assert set(codes) == out.keys()
    return out


def evaluate(exe, data, tsv, exhaustive):
    best, shortest = {}, {}
    for key, text, cost in rows(tsv / "wubi86.tsv"):
        if key not in best or cost < best[key][0]:
            best[key] = cost, text
        if text not in shortest or len(key) < len(shortest[text]):
            shortest[text] = key
    syllables, abbreviations = set(), set()
    for key, _, _ in rows(tsv / "pinyin.tsv"):
        parts = key.split()
        syllables.update(parts)
        if exhaustive and len(parts) >= 5:
            code = "".join(s[0] for s in parts)
            if code[:4] in best:
                abbreviations.add(code)
    collisions = sorted(best.keys() & syllables)
    # Each abbreviation also has a four-letter exact Wubi prefix.
    long_codes = sorted(abbreviations) if exhaustive else [
        "ysmqb", "dbfds", "ssmys", "ddssm", "tshhw", "wsmhy", "rcshz", "jsjkx", "ycyyc", "ygyyg"]

    assert all(k[:4] in best for k in long_codes)
    codes = collisions + long_codes
    pure = pages(exe, data, "pinyin", codes)
    mixed = pages(exe, data, "wubi_pinyin", codes)
    errors = []
    for key in codes:
        page = [text for text, _ in mixed[key]]
        py = pure[key][0][0]
        first = best[key][1] if len(key) == 1 else py
        if page[0] != first or py not in page or (key in best and best[key][1] not in page):
            errors.append((key, first, py, best.get(key), page))
    print(f"{len(collisions)} syllable collisions, {len(long_codes)} long abbreviations, "
          f"{len(errors)} ranking failures")
    assert collisions and long_codes and not errors, errors[:10]

    samples = ["ni", "shi", "nihao", "zhongguo", "shijie", "jsj", "nihao{PageDown}"]
    hints = pages(exe, data, "wubi_pinyin", samples)
    for key in samples:
        text, hint = hints[key][0]
        assert hint == shortest[text], (key, text, hint, shortest[text])
    assert hints["nihao"][0] == ("你好", "wqvb")
    assert hints["jsj"][0][0] == "计算机"
    assert hints["ni"][1] == ("悄", "")
    assert hints["nihao"][1] == ("妳好", "")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("data", type=Path)
    parser.add_argument("tsv", type=Path)
    parser.add_argument("--exhaustive", action="store_true",
                        help="check every long initialism colliding with a Wubi code")
    evaluate(**vars(parser.parse_args()))
