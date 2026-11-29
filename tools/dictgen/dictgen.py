#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""dictgen: PRIME dictionary front end (plan.md section 5.2).

Parses upstream dictionaries, normalizes codes, turns weights into integer
costs and writes the source text read by tools/dicttool (format:
tools/dicttool/dictbuild.h), carrying the upstream project, version and
license into the dictionary's INFO section (plan.md section 5.3).

    dictgen.py rime-table wubi86.dict.yaml -o wubi86.tsv \
        --source rime-wubi --license LGPL-3.0-only

Sub-commands:

  rime-table   A Rime table dictionary (*.dict.yaml with text / code /
               weight columns), e.g. rime-wubi, rime-cangjie, rime-quick.
               Lines commented out with '#' are skipped, as Rime does.
               import_tables are read from the input's directory (and
               --import-dir). --vocabulary weighs unweighted entries by
               their text (use_preset_vocabulary, characters only: the
               phrase encoder is not implemented); --xform rewrites codes
               (Quick: the first and last Cangjie codes).

  rime-pinyin  A Rime script dictionary with space-separated syllable codes
               (luna_pinyin.dict.yaml) plus a preset vocabulary without
               readings (rime-essay essay.txt), optionally converted to
               Simplified Chinese with OpenCC's t2s tables. Builds the input
               of a phonetic dictionary (dicttool build -k phonetic):

    dictgen.py rime-pinyin luna_pinyin.dict.yaml --vocabulary essay.txt \
        --opencc OpenCC/data/dictionary -o pinyin.tsv

               The same path builds other script dictionaries: import_tables
               are followed; --strip-tones drops tone digits (jyut6ping3);
               --spelling zhuyin-dachen respells each pinyin syllable as the
               Dachen keys of its Zhuyin (rime-bopomofo zhuyin.yaml);
               --corrections none omits the pinyin spelling aliases.

               Reading assignment follows librime's EntryCollector /
               ScriptEncoder (src/rime/dict/entry_collector.cc,
               src/rime/algo/encoder.cc):
                 * an entry without a weight, or with a percentage, takes
                   its weight from the vocabulary (times the percentage);
                 * vocabulary phrases not listed in the dictionary are
                   encoded from the readings of their characters: readings
                   below 5% of a character's total weight are skipped, every
                   combination of the rest is generated (at most 32 per
                   phrase), each with the phrase's full weight.
               Encoding happens on the Traditional text (luna_pinyin and
               essay are Traditional); t2s conversion comes after, and
               entries that become identical (乾 / 幹 -> 干 gan) have their
               weights added up. A single character with several t2s
               targets is converted per reading: the first target that has
               the same reading is used (乾 qian stays 乾, 乾 gan -> 干).
               Spelling corrections (lue -> lve, jv -> ju, guen -> gun...)
               are written as syllable aliases.

Costs follow Mozc's scale: cost = 500 * -ln(weight / total weight), clamped
to 0..65535. Entries without a weight get the worst cost of the table
plus COST_UNWEIGHTED_PENALTY.
"""

import argparse
import math
import os
import re
import sys

COST_SCALE = 500.0
COST_MAX = 65535
COST_UNWEIGHTED_PENALTY = 500


def git_commit(path):
    """Best-effort commit id of the git checkout containing path."""
    d = os.path.abspath(path if os.path.isdir(path) else os.path.dirname(path))
    while True:
        git = os.path.join(d, ".git")
        if os.path.isdir(git):
            break
        parent = os.path.dirname(d)
        if parent == d:
            return None
        d = parent
    try:
        with open(os.path.join(git, "HEAD"), encoding="ascii") as f:
            head = f.read().strip()
        if not head.startswith("ref: "):
            return head
        ref = head[5:]
        ref_file = os.path.join(git, *ref.split("/"))
        if os.path.isfile(ref_file):
            with open(ref_file, encoding="ascii") as f:
                return f.read().strip()
        packed = os.path.join(git, "packed-refs")
        if os.path.isfile(packed):
            with open(packed, encoding="ascii") as f:
                for line in f:
                    parts = line.split()
                    if len(parts) == 2 and parts[1] == ref:
                        return parts[0]
    except OSError:
        pass
    return None


def parse_rime_header(lines):
    """Split a Rime dict.yaml into (header dict, body start line index)."""
    header = {"columns": ["text", "code", "weight"]}
    start = None
    in_header = False
    in_columns = False
    in_imports = False
    for i, line in enumerate(lines):
        s = line.rstrip("\r\n")
        if not in_header:
            if s.strip() == "---":
                in_header = True
            continue
        if s.strip() == "...":
            start = i + 1
            break
        if in_columns:
            m = re.match(r"^\s+-\s*(\w+)", s)
            if m:
                header["columns"].append(m.group(1))
                continue
            in_columns = False
        if in_imports:
            m = re.match(r"^\s+-\s*([\w.]+)", s)
            if m:
                header["import_tables"].append(m.group(1))
                continue
            in_imports = False
        m = re.match(r"^(\w+):\s*(.*?)\s*$", s)
        if not m:
            continue
        key, value = m.group(1), m.group(2)
        if key == "columns":
            header["columns"] = []
            in_columns = True
        elif key == "import_tables":
            header["import_tables"] = []
            in_imports = True
        else:
            header[key] = value.strip("\"'")
    if start is None:
        raise SystemExit("dictgen: no YAML header (--- ... ...) found")
    return header, start


def load_rime_table(path):
    with open(path, encoding="utf-8-sig") as f:
        lines = f.readlines()
    header, start = parse_rime_header(lines)
    cols = header["columns"]
    for need in ("text", "code"):
        if need not in cols:
            raise SystemExit("dictgen: %s: no '%s' column" % (path, need))
    ti, ci = cols.index("text"), cols.index("code")
    wi = cols.index("weight") if "weight" in cols else None

    entries = []  # (code, text, weight or None)
    for n, line in enumerate(lines[start:], start + 1):
        line = line.rstrip("\r\n")
        if not line.strip() or line.startswith("#"):
            continue
        f = line.split("\t")
        if len(f) <= max(ti, ci):
            raise SystemExit("dictgen: %s:%d: too few columns" % (path, n))
        text = f[ti].strip()
        # Rime codes are space-separated syllables; a table code has none.
        code = f[ci].strip().replace(" ", "")
        weight = None
        if wi is not None and wi < len(f) and f[wi].strip():
            w = f[wi].strip()
            try:
                weight = float(w[:-1]) if w.endswith("%") else float(w)
            except ValueError:
                raise SystemExit("dictgen: %s:%d: bad weight '%s'" % (path, n, w))
        if not text or not code:
            continue
        if "\t" in text or "\n" in text:
            raise SystemExit("dictgen: %s:%d: bad text" % (path, n))
        entries.append((code, text, weight))
    return header, entries


def weights_to_costs(entries):
    total = sum(w for _, _, w in entries if w and w > 0)
    out = []
    worst = 0
    for code, text, w in entries:
        if w and w > 0 and total > 0:
            cost = int(round(-COST_SCALE * math.log(w / total)))
            cost = max(0, min(COST_MAX, cost))
            worst = max(worst, cost)
        else:
            cost = None
        out.append((code, text, cost))
    unweighted = min(COST_MAX, worst + COST_UNWEIGHTED_PENALTY)
    return [(c, t, unweighted if k is None else k) for c, t, k in out]


def write_tsv(path, info, entries, aliases=()):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8", newline="\n") as f:
        f.write("# Generated by PRIME dictgen. Input of tools/dicttool.\n")
        for k, v in info:
            f.write("#! %s = %s\n" % (k, v))
        for alias, syllable in aliases:
            f.write("#~ %s\t%s\n" % (alias, syllable))
        for code, text, cost in entries:
            f.write("%s\t%s\t%d\n" % (code, text, cost))
    os.replace(tmp, path)


def find_rime_dict(name, dirs):
    for d in dirs:
        path = os.path.join(d, name + ".dict.yaml")
        if os.path.exists(path):
            return path
    raise SystemExit("dictgen: import_tables: %s.dict.yaml not found in %s" % (name, dirs))


def load_rime_tables(path, dirs):
    """A dictionary and its import_tables (recursively), in Rime's order:
    the dictionary's own entries first, then each imported table."""
    header, entries = load_rime_table(path)
    for name in header.get("import_tables", []):
        entries += load_rime_tables(find_rime_dict(name, dirs), dirs)[1]
    return header, entries


def cmd_rime_table(args):
    dirs = [os.path.dirname(os.path.abspath(args.input))] + (args.import_dir or [])
    header, entries = load_rime_tables(args.input, dirs)
    if args.lowercase:
        entries = [(c.lower(), t, w) for c, t, w in entries]
    for pattern, repl in args.xform or []:
        rx = re.compile(pattern)
        entries = [(rx.sub(repl, c), t, w) for c, t, w in entries]
    if args.exclude:
        rx = re.compile(args.exclude)
        entries = [e for e in entries if not rx.search(e[0])]
    if args.vocabulary:
        # use_preset_vocabulary: unweighted entries take the vocabulary weight
        # of their text (librime EntryCollector). Phrases are not encoded.
        vocab = load_vocabulary(args.vocabulary)
        entries = [(c, t, vocab.get(t) if w is None else w) for c, t, w in entries]
    # Keep the first spelling of a repeated code/text pair (dicttool does too),
    # but with the best weight any of its sources gave.
    best = {}
    for c, t, w in entries:
        k = (c, t)
        if k not in best or (w or 0) > (best[k] or 0):
            best[k] = w
    seen = set()
    entries = [(c, t, best[(c, t)]) for c, t, _ in entries
               if (c, t) not in seen and not seen.add((c, t))]
    entries = weights_to_costs(entries)

    name = args.name or header.get("name") or os.path.basename(args.input).split(".")[0]
    info = [("name", name), ("format", "rime-table")]
    if args.source:
        info.append(("source", args.source))
    if header.get("version"):
        info.append(("upstream_version", header["version"]))
    commit = git_commit(args.input)
    if commit:
        info.append(("upstream_commit", commit))
    if args.license:
        info.append(("license", args.license))
    if args.vocabulary_source:
        info.append(("vocabulary", args.vocabulary_source))
    info.append(("generator", "PRIME dictgen (tools/dictgen/dictgen.py)"))
    write_tsv(args.output, info, entries)
    print("dictgen: %s: %d entries" % (args.output, len(entries)))


# ------------------------------------------------------------ rime-pinyin

# librime: kMinSignificantWeightRatio, kEncoderDfsLimit, kMaxPhraseLength.
MIN_SIGNIFICANT_WEIGHT_RATIO = 0.05
ENCODER_DFS_LIMIT = 32
MAX_PHRASE_LENGTH = 32

# Spelling corrections accepted as aliases of a syllable (Rime pinyin.yaml
# "spelling_correction"): canonical syllable pattern -> typed form.
PINYIN_CORRECTIONS = [
    (r"^([nl])ve$", r"\1ue"),     # nüe = nue, lüe = lue
    (r"^([jqxy])u", r"\1v"),      # ju = jü
    (r"un$", r"uen"),             # gun = guen
    (r"ui$", r"uei"),             # gui = guei
    (r"iu$", r"iou"),             # jiu = jiou
]


def load_rime_script(path):
    """Rows (text, code, weight string) of a Rime dict.yaml; code may be ''."""
    with open(path, encoding="utf-8-sig") as f:
        lines = f.readlines()
    header, start = parse_rime_header(lines)
    cols = header["columns"]
    if "text" not in cols:
        raise SystemExit("dictgen: %s: no 'text' column" % path)
    ti = cols.index("text")
    ci = cols.index("code") if "code" in cols else None
    wi = cols.index("weight") if "weight" in cols else None
    rows = []
    comments = True
    for line in lines[start:]:
        line = line.rstrip()
        if not line:
            continue
        if comments and line.startswith("#"):
            if line == "# no comment":
                comments = False
            continue
        f = line.split("\t")
        if len(f) <= ti or not f[ti]:
            continue
        code = " ".join(f[ci].split()) if ci is not None and ci < len(f) else ""
        weight = f[wi].strip() if wi is not None and wi < len(f) else ""
        rows.append((f[ti], code, weight))
    return header, rows


def load_vocabulary(path):
    """Rime preset vocabulary (essay.txt): text<TAB>weight, in file order."""
    vocab = {}
    with open(path, encoding="utf-8-sig") as f:
        for n, line in enumerate(f, 1):
            line = line.rstrip("\r\n")
            if not line or line.startswith("#"):
                continue
            parts = line.split("\t")
            if len(parts) < 2:
                raise SystemExit("dictgen: %s:%d: expected text<TAB>weight" % (path, n))
            try:
                w = float(parts[1])
            except ValueError:
                raise SystemExit("dictgen: %s:%d: bad weight" % (path, n))
            vocab.setdefault(parts[0], w)
    return vocab


def parse_weight(text, wstr, vocab):
    """librime EntryCollector::CreateEntryImpl weight rules."""
    scaled = wstr.endswith("%")
    if not wstr or scaled:
        w = vocab.get(text, 0.0)
        if scaled:
            try:
                w *= float(wstr[:-1]) / 100.0
            except ValueError:
                pass
        return w
    try:
        return float(wstr)
    except ValueError:
        return 0.0


def collect_readings(rows, vocab):
    """Entries (text, code, weight) of a script dictionary plus its preset
    vocabulary, encoded as librime does. A repeated single-syllable entry
    keeps its largest weight."""
    entries = []
    single = {}  # (text, code) -> index in entries
    collection = set()
    queue = []
    for text, code, wstr in rows:
        collection.add(text)
        if not code:
            queue.append((text, wstr))
            continue
        w = parse_weight(text, wstr, vocab)
        if " " not in code:
            i = single.get((text, code))
            if i is not None:
                if w > entries[i][2]:
                    entries[i] = (text, code, w)
                continue
            single[(text, code)] = len(entries)
        entries.append((text, code, w))

    # Readings of words with a single syllable (EntryCollector::BuildWords).
    words = {}
    for text, code, w in entries:
        if " " not in code:
            words.setdefault(text, []).append((code, w))

    def translate(word):
        enc = words.get(word)
        if enc is None:
            return None
        if len(enc) == 1:
            return [enc[0][0]]
        total = sum(w for _, w in enc)
        return [c for c, w in sorted(enc) if not w < total * MIN_SIGNIFICANT_WEIGHT_RATIO]

    def encode(phrase, wstr):
        if len(phrase) > MAX_PHRASE_LENGTH:
            return
        weight = parse_weight(phrase, wstr, vocab)
        limit = [ENCODER_DFS_LIMIT]
        code = []

        def dfs(pos):
            if pos == len(phrase):
                limit[0] -= 1
                entries.append((phrase, " ".join(code), weight))
                return
            for k in range(len(phrase) - pos, 0, -1):
                tr = translate(phrase[pos:pos + k])
                if tr is None:
                    continue
                for x in tr:
                    code.append(x)
                    dfs(pos + k)
                    code.pop()
                    if limit[0] <= 0:
                        return

        dfs(0)

    for text, wstr in queue:
        encode(text, wstr)
    for text, w in vocab.items():
        if text not in collection:
            encode(text, repr(w))
    return entries


def load_opencc_table(path):
    table = {}
    with open(path, encoding="utf-8-sig") as f:
        for line in f:
            line = line.rstrip("\r\n")
            if not line or line.startswith("#"):
                continue
            k, _, v = line.partition("\t")
            if k and v:
                table[k] = v.split(" ")
    return table


class T2S:
    """OpenCC t2s: compatibility-ideograph normalization, then maximum
    forward matching over TSPhrases and TSCharacters (first target).
    TSCharactersExt (targets Unifont mostly lacks) is not used."""

    def __init__(self, opencc_dir):
        def path(name):
            return os.path.join(opencc_dir, name)
        self.norm = {}
        if os.path.isfile(path("CJK_Compatibility_Ideographs.txt")):
            self.norm = {k: v[0] for k, v in
                         load_opencc_table(path("CJK_Compatibility_Ideographs.txt")).items()}
        self.chars = load_opencc_table(path("TSCharacters.txt"))
        self.phrases = {k: v[0] for k, v in load_opencc_table(path("TSPhrases.txt")).items()}
        self.max_phrase = max((len(k) for k in self.phrases), default=1)

    def normalize(self, text):
        return "".join(self.norm.get(ch, ch) for ch in text)

    def convert(self, text):
        text = self.normalize(text)
        out = []
        i = 0
        while i < len(text):
            for n in range(min(self.max_phrase, len(text) - i), 1, -1):
                v = self.phrases.get(text[i:i + n])
                if v is not None:
                    out.append(v)
                    i += n
                    break
            else:
                ch = text[i]
                out.append(self.chars[ch][0] if ch in self.chars else ch)
                i += 1
        return "".join(out)

    def convert_entry(self, text, code, readings):
        """Convert an entry. A single character with several targets takes
        the first target that has the same reading with a weight, else the
        first that has it at all (readings: text -> {code: weighted})."""
        if len(text) == 1 and " " not in code:
            targets = self.chars.get(self.normalize(text))
            if targets and len(targets) > 1:
                for want in (True, False):
                    for t in targets:
                        r = readings.get(t, {})
                        if code in r and (r[code] or not want):
                            return t
                return targets[0]
        return self.convert(text)


def to_simplified(entries, t2s):
    """Convert entry texts; entries that become identical add up."""
    readings = {}
    for text, code, w in entries:
        if " " not in code:
            r = readings.setdefault(text, {})
            r[code] = r.get(code, False) or w > 0
    merged = {}
    for text, code, w in entries:
        key = (t2s.convert_entry(text, code, readings), code)
        merged[key] = merged.get(key, 0.0) + w
    return [(t, c, w) for (t, c), w in merged.items()]


def rows_to_simplified(rows, t2s):
    """Convert dictionary rows before encoding (Simplified vocabulary)."""
    readings = {}
    for text, code, wstr in rows:
        if code and " " not in code:
            r = readings.setdefault(text, {})
            r[code] = r.get(code, False) or wstr not in ("0", "0%")
    return [(t2s.convert_entry(t, c, readings), c, w) for t, c, w in rows]


def pinyin_aliases(syllables):
    out = []
    seen = set()
    for s in sorted(syllables):
        for rx, rep in PINYIN_CORRECTIONS:
            a = re.sub(rx, rep, s)
            if a != s and a not in syllables and a not in seen:
                seen.add(a)
                out.append((a, s))
    return out


# rime-bopomofo zhuyin.yaml pinyin_to_zhuyin (toneless subset, in order):
# Zhuyin as one ASCII letter per symbol, then the Dachen keyboard
# (keymap_bopomofo). Z C S = zh ch sh; A I O U = ai ei ao ou; M N K G R =
# an en ang eng er; E = ê; v = ü.
ZHUYIN_XFORMS = [
    (r"iu", "iou"), (r"ui", "uei"), (r"ong", "ung"), (r"^yi?", "i"), (r"^wu?", "u"),
    (r"iu", "v"), (r"^([jqx])u", r"\1v"), (r"([iuv])n", r"\1en"),
    (r"^zhi?", "Z"), (r"^chi?", "C"), (r"^shi?", "S"), (r"^([zcsr])i", r"\1"),
    (r"ai", "A"), (r"ei", "I"), (r"ao", "O"), (r"ou", "U"), (r"ang", "K"), (r"eng", "G"),
    (r"an", "M"), (r"en", "N"), (r"er", "R"), (r"eh", "E"), (r"([iv])e", r"\1E"),
]
ZHUYIN_DACHEN = str.maketrans("bpmfdtnlgkhjqxZCSrzcsiuvaoeEAIOUMNKGR",
                              "1qaz2wsxedcrfv5tgbyhnujm8ik,9ol.0p;/-")


def zhuyin_dachen(syllable):
    """Dachen keys of a toneless pinyin syllable (ni -> su, zhong -> 5j/)."""
    s = syllable
    for rx, rep in ZHUYIN_XFORMS:
        s = re.sub(rx, rep, s)
    if not re.fullmatch(r"[bpmfdtnlgkhjqxZCSrzcsiuvaoeEAIOUMNKGR]+", s):
        raise SystemExit("dictgen: no Zhuyin for pinyin '%s' (%s)" % (syllable, s))
    return s.translate(ZHUYIN_DACHEN)


def load_rime_scripts(path, dirs):
    """A script dictionary and its import_tables, the dictionary first."""
    header, rows = load_rime_script(path)
    for name in header.get("import_tables", []):
        rows += load_rime_scripts(find_rime_dict(name, dirs), dirs)[1]
    return header, rows


def strip_tones(rows):
    """Drop tone digits (jyutping nei5 hou2 -> nei hou); tones are optional."""
    return [(t, " ".join(re.sub(r"[0-9]+$", "", s) for s in c.split()), w) for t, c, w in rows]


def best_weights(entries):
    """One entry per (text, code), with the largest weight, in first order."""
    best = {}
    for text, code, w in entries:
        k = (text, code)
        if k not in best or w > best[k]:
            best[k] = w
    out = []
    for text, code, _ in entries:
        w = best.pop((text, code), None)
        if w is not None:
            out.append((text, code, w))
    return out


def cmd_rime_pinyin(args):
    dirs = [os.path.dirname(os.path.abspath(args.input))]
    header, rows = load_rime_scripts(args.input, dirs)
    if args.strip_tones:
        rows = strip_tones(rows)
    vocab = load_vocabulary(args.vocabulary) if args.vocabulary else {}
    t2s = T2S(args.opencc) if args.opencc else None
    if t2s and args.vocabulary_simplified:
        entries = collect_readings(rows_to_simplified(rows, t2s), vocab)
    else:
        entries = collect_readings(rows, vocab)
        if t2s:
            entries = to_simplified(entries, t2s)
    if args.spelling == "zhuyin-dachen":
        # Syllables with one Zhuyin spelling (wong, weng: ㄨㄥ) merge below.
        keys = {}
        entries = [(t, " ".join(keys.setdefault(s, zhuyin_dachen(s)) for s in c.split(" ")), w)
                   for t, c, w in entries]
    if args.strip_tones or args.spelling != "pinyin":
        entries = best_weights(entries)

    syllables = set()
    for text, code, _ in entries:
        for s in code.split(" "):
            # SYLL spellings: printable ASCII other than space and '.
            if not re.fullmatch(r"[!-&(-~]{1,15}", s):
                raise SystemExit("dictgen: %s: invalid syllable '%s'" % (text, s))
            syllables.add(s)
    if args.min_phrase_weight:
        entries = [e for e in entries if " " not in e[1] or e[2] >= args.min_phrase_weight]
    if args.max_phrase_length:
        entries = [e for e in entries if e[1].count(" ") < args.max_phrase_length]

    costed = weights_to_costs([(c, t, w) for t, c, w in entries])

    name = args.name or header.get("name") or os.path.basename(args.input).split(".")[0]
    info = [("name", name), ("format", "rime-pinyin")]
    if args.source:
        info.append(("source", args.source))
    if header.get("version"):
        info.append(("upstream_version", header["version"]))
    commit = git_commit(args.input)
    if commit:
        info.append(("upstream_commit", commit))
    if args.vocabulary:
        info.append(("vocabulary", args.vocabulary_source or os.path.basename(args.vocabulary)))
        c = git_commit(args.vocabulary)
        if c:
            info.append(("vocabulary_commit", c))
    if t2s:
        info.append(("conversion", "OpenCC t2s (TSPhrases, TSCharacters)"))
        c = git_commit(args.opencc)
        if c:
            info.append(("opencc_commit", c))
    if args.license:
        info.append(("license", args.license))
    info.append(("generator", "PRIME dictgen (tools/dictgen/dictgen.py)"))
    aliases = pinyin_aliases(syllables) if args.corrections == "pinyin" else []
    write_tsv(args.output, info, costed, aliases)
    print("dictgen: %s: %d entries, %d syllables" % (args.output, len(costed), len(syllables)))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    rt = sub.add_parser("rime-table", help="Rime table dictionary (*.dict.yaml)")
    rt.add_argument("input")
    rt.add_argument("-o", "--output", required=True)
    rt.add_argument("--name", help="dictionary name (default: the YAML 'name')")
    rt.add_argument("--source", help="upstream project, e.g. rime-wubi")
    rt.add_argument("--license", help="SPDX license id of the data")
    rt.add_argument("--exclude", help="drop codes matching this regular expression")
    rt.add_argument("--lowercase", action="store_true", help="fold codes to lower case")
    rt.add_argument("--xform", nargs=2, action="append", metavar=("PATTERN", "REPLACEMENT"),
                    help="rewrite codes (Python re.sub, applied before --exclude)")
    rt.add_argument("--import-dir", action="append",
                    help="more directories searched for import_tables")
    rt.add_argument("--vocabulary", help="preset vocabulary (essay.txt) for unweighted entries")
    rt.add_argument("--vocabulary-source", help="vocabulary project name for INFO")
    rt.set_defaults(func=cmd_rime_table)
    rp = sub.add_parser("rime-pinyin", help="Rime script dictionary + vocabulary")
    rp.add_argument("input", help="luna_pinyin.dict.yaml")
    rp.add_argument("-o", "--output", required=True)
    rp.add_argument("--vocabulary", help="preset vocabulary (essay.txt)")
    rp.add_argument("--vocabulary-source", help="vocabulary project name for INFO")
    rp.add_argument("--vocabulary-simplified", action="store_true",
                    help="the vocabulary is already Simplified (essay-simp)")
    rp.add_argument("--opencc", help="OpenCC data/dictionary directory: convert to Simplified")
    rp.add_argument("--min-phrase-weight", type=float, default=0.0,
                    help="drop phrases (2+ syllables) lighter than this")
    rp.add_argument("--max-phrase-length", type=int, default=0,
                    help="drop phrases longer than this many syllables")
    rp.add_argument("--strip-tones", action="store_true",
                    help="drop tone digits from syllables (jyut6ping3)")
    rp.add_argument("--corrections", choices=("pinyin", "none"), default="pinyin",
                    help="spelling corrections written as syllable aliases")
    rp.add_argument("--spelling", choices=("pinyin", "zhuyin-dachen"), default="pinyin",
                    help="how syllables are typed: as written, or as Zhuyin on the Dachen layout")
    rp.add_argument("--name")
    rp.add_argument("--source")
    rp.add_argument("--license")
    rp.set_defaults(func=cmd_rime_pinyin)
    args = ap.parse_args(argv)
    args.func(args)


if __name__ == "__main__":
    sys.exit(main())
