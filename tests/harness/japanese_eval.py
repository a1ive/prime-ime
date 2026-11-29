# SPDX-License-Identifier: MPL-2.0
"""Run plan.md §4.2 against the host reference and both shipped dictionaries."""
import argparse
from collections import Counter
import csv
import hashlib
from pathlib import Path
import re
import subprocess

EXPECTED = {"Conversion Expected": 233, "Conversion Match": 40, "Conversion Not Match": 35}


def passes(command, argument, result):
    if command == "Conversion Expected":
        return result == argument
    # The pinned subset uses only literals and .*. These have the same
    # full-match semantics in RE2 and Python. Reject new regex syntax.
    for part in argument.split(".*"):
        if any(c in r"\.^$*+?{}[]|()" for c in part):
            raise ValueError(f"pattern requires RE2: {argument}")
    match = re.fullmatch(argument, result) is not None
    return match if command == "Conversion Match" else not match


def run(args):
    args.out.mkdir(parents=True, exist_ok=True)
    selected = []
    corpus = args.source.read_text(encoding="utf-8")
    if hashlib.sha256(corpus.encode()).hexdigest() != "72bf79c5a92ba2a61958dc902d3e7730cbd3dccdb79997ac1b753099eee02670":
        raise ValueError("expected Mozc evaluation.tsv from add20269d1d3")
    with (args.out / "excluded.tsv").open("w", encoding="utf-8", newline="") as skipped:
        writer = csv.writer(skipped, delimiter="\t")
        writer.writerow(("line", "status", "input", "command", "argument", "reason"))
        for line, fields in enumerate(corpus.splitlines()[1:], 2):
            status, reading, _, command, argument, _ = fields.split("\t")
            if status == "OK:" and command in EXPECTED:
                selected.append((line, reading, command, argument))
            else:
                writer.writerow((line, status, reading, command, argument,
                                 "upstream failure" if status == "FAILED:" else "unsupported command"))
    if Counter(row[2] for row in selected) != EXPECTED:
        raise ValueError("regression subset changed; review the Mozc revision and commands")
    inputs = "".join(row[1] + "\n" for row in selected)
    previous = None
    for name, dictionary in zip(("reference", "full", "lite"), args.dictionaries, strict=True):
        proc = subprocess.run([args.harness, "--data", args.stage, "--eval-dict", dictionary],
                              input=inputs, stdout=subprocess.PIPE, encoding="utf-8", check=True)
        scores = Counter()
        results = []
        for row, output in zip(selected, proc.stdout.splitlines(), strict=True):
            text, spans = output.split("\t")
            ok = passes(row[2], row[3], text)
            scores[row[2]] += ok
            results.append((text, spans, ok))
        with (args.out / f"{name}.tsv").open("w", encoding="utf-8", newline="") as f:
            writer = csv.writer(f, delimiter="\t")
            writer.writerow(("line", "input", "command", "argument", "top", "reading_ranges", "pass"))
            writer.writerows(row + result for row, result in zip(selected, results))
        print(name, ", ".join(f"{cmd}: {scores[cmd]}/{n}" for cmd, n in EXPECTED.items()))
        if previous is not None:
            changes = Counter()
            with (args.out / f"{name}-changes.tsv").open("w", encoding="utf-8", newline="") as f:
                writer = csv.writer(f, delimiter="\t")
                writer.writerow(("line", "input", "command", "argument", "old_top", "old_ranges",
                                 "old_pass", "new_top", "new_ranges", "new_pass"))
                for row, old, new in zip(selected, previous, results):
                    if old != new:
                        writer.writerow(row + old + new)
                    changes["text"] += old[0] != new[0]
                    changes["boundaries"] += old[1] != new[1]
                    changes["new failures"] += old[2] and not new[2]
            print("  changes", dict(changes))
        previous = results


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    for arg in ("source", "harness", "stage", "out"):
        parser.add_argument(arg, type=Path)
    parser.add_argument("dictionaries", type=Path, nargs=3)
    run(parser.parse_args())
