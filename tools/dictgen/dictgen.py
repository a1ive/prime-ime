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
        m = re.match(r"^(\w+):\s*(.*?)\s*$", s)
        if not m:
            continue
        key, value = m.group(1), m.group(2)
        if key == "columns":
            header["columns"] = []
            in_columns = True
        elif key == "import_tables":
            raise SystemExit("dictgen: import_tables is not supported")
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


def write_tsv(path, info, entries):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8", newline="\n") as f:
        f.write("# Generated by PRIME dictgen. Input of tools/dicttool.\n")
        for k, v in info:
            f.write("#! %s = %s\n" % (k, v))
        for code, text, cost in entries:
            f.write("%s\t%s\t%d\n" % (code, text, cost))
    os.replace(tmp, path)


def cmd_rime_table(args):
    header, entries = load_rime_table(args.input)
    if args.lowercase:
        entries = [(c.lower(), t, w) for c, t, w in entries]
    if args.exclude:
        rx = re.compile(args.exclude)
        entries = [e for e in entries if not rx.search(e[0])]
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
    info.append(("generator", "PRIME dictgen (tools/dictgen/dictgen.py)"))
    write_tsv(args.output, info, entries)
    print("dictgen: %s: %d entries" % (args.output, len(entries)))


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
    rt.set_defaults(func=cmd_rime_table)
    args = ap.parse_args(argv)
    args.func(args)


if __name__ == "__main__":
    sys.exit(main())
