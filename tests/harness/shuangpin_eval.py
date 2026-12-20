# SPDX-License-Identifier: MPL-2.0
"""Check double pinyin layouts against a dictionary that returns the original SYLL names."""
from collections import defaultdict
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


# Reference key charts, in QWERTY order. Columns are finals on the same key.
# Based on the Rime and Rime Ice layouts referenced in methods/shuangpin/.
# PRIME pairs lvan with luan and uses eh for the rare standalone vowel.
MICROSOFT = ("iu ia/ua e uan/van ue/ve v/uai u i uo/o un",
             "a ong/iong iang/uang en eng ang an ao ai ing",
             "ei ie iao ui ou in ian")
CHARTS = {
    "flypy": ("iu ei e uan/van ue/ve un u i uo/o ie",
              "a ong/iong ai en eng ang an ing/uai iang/uang -",
              "ou ia/ua ao v/ui in iao ian"),
    "mspy": MICROSOFT,
    "zrm": ("iu ia/ua e uan/van ue/ve ing/uai u i uo/o un",
            "a ong/iong iang/uang en eng ang an ao ai -",
            "ei ie iao v/ui ou in ian"),
    "sogou": MICROSOFT,  # Same finals, without the extra ue/ve spelling on v.
    "abc": ("ei ian e iu iang/uang ing u i uo/o uan/van",
            "a ong/iong ia/ua en eng ang an ao ai -",
            "iao ie in/uai v ou un ue/ve/ui"),
}
O_PREFIX = "oa/aa ol/al oj/aj oh/ah ok/ak oe/ee eh oz/ez of/ef og/eg or/er oo ob/ou"
ZERO = {
    "flypy": "aa ai/ad an/aj ah ao/ac ee eh ei/ew en/ef eg er oo ou/oz",
    "mspy": O_PREFIX,
    "zrm": "aa ai/al an/aj ah ao/ak ee eh ei/ez en/ef eg er oo ou/ob",
    "sogou": O_PREFIX,
    "abc": "oa ol oj oh ok oe eh oq of og or oo ob",
}


def chart(method, syllables):
    finals = {}
    for keys, row in zip(("qwertyuiop", "asdfghjkl;", "zxcvbnm"), CHARTS[method]):
        assert len(keys) == len(row.split())
        for key, names in zip(keys, row.split()):
            for final in names.split("/"):
                finals[final] = key
    zero = dict(zip("a ai an ang ao e eh ei en eng er o ou".split(), ZERO[method].split()))
    initials = dict(zip(("zh", "ch", "sh"), "aev" if method == "abc" else "viu"))
    codes = defaultdict(list)
    for s in sorted(syllables):
        if s in zero:
            variants = zero[s].split("/")
        else:
            initial = s[:2] if s.startswith(("zh", "ch", "sh")) else s[0]
            first = initials.get(initial, initial)
            variants = [first + finals[s[len(initial):]]]
            if s in ("ju", "qu", "xu", "yu"):
                variants.append(first + finals["v"])
            if method == "mspy" and s.endswith(("ue", "ve")):
                variants.append(first + "v")
        for pair in variants:
            codes[pair].append(s)
    return codes


def check(harness, tool, stage, tsv):
    with tsv.open(encoding="utf-8") as f:
        syllables = {s for line in f if not line.startswith("#")
                     for s in line.partition("\t")[0].split()}
    assert syllables
    with tempfile.TemporaryDirectory(dir=harness.parent) as tmp:
        root = Path(tmp)
        (root / "dict").mkdir()
        (root / "methods").mkdir()
        src = root / "reference.tsv"
        src.write_text("".join(f"{s}\t{s}\t{i}\n" for i, s in enumerate(sorted(syllables), 1)),
                       encoding="utf-8")
        subprocess.run([tool, "build", "-k", "phonetic", "-o", root / "dict/pinyin.dict", src],
                       check=True)
        for method in CHARTS:
            shutil.copy(stage / "methods" / (method + ".ini"), root / "methods")
            cases = root / (method + ".txt")
            codes = chart(method, syllables)
            cases.write_text("".join(f"{pair} -> | {pair} | {' '.join(names)}\n"
                                     for pair, names in codes.items()), encoding="utf-8")
            subprocess.run([harness, "--data", root, "--method", method, "--cases", cases],
                           check=True)


if __name__ == "__main__":
    check(*map(Path, sys.argv[1:]))
