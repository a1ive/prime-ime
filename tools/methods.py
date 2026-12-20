# SPDX-License-Identifier: MPL-2.0
"""Check source method IDs and resolve the dictionaries built by CMake."""
import argparse
from pathlib import Path
import re
import sys


def read_method(path):
    # Match core/ini.c for the four fields needed before the host tools exist.
    fields = {}
    section = ""
    for num, line in enumerate(path.read_text(encoding="utf-8-sig").split("\n"), 1):
        line = line.strip(" \t\r")
        if not line or line.startswith((";", "#")):
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1].strip(" \t").lower()
            continue
        if section != "method":
            continue
        key, sep, value = line.partition("=")
        key = key.rstrip(" \t").lower()
        if not sep or not key:
            raise ValueError(f"{path}:{num}: malformed [method] entry")
        if key not in ("id", "engine", "dictionary", "table_dictionary"):
            continue
        value = value.strip(" \t")
        if len(value) >= 2 and value[0] == value[-1] == '"':
            value = value[1:-1]
        else:
            value = re.split(r"[ \t]+[;#]", value, maxsplit=1)[0]
        if not value or key in fields:
            raise ValueError(f"{path}:{num}: empty or repeated {key}")
        fields[key] = value
    return fields


def discover(files, built, unavailable):
    seen = {}
    for path in files:
        fields = read_method(path)
        mid = fields.get("id", "")
        if not re.fullmatch(r"[a-z0-9_][a-z0-9_-]{0,30}", mid) or mid + ".ini" != path.name:
            raise ValueError(f"{path}: expected a lowercase method ID matching the filename")
        if mid in seen:
            raise ValueError(f"{path}: duplicate method ID {mid} in {seen[mid]}")
        seen[mid] = path
        engine = fields.get("engine", "").lower()
        if not engine:
            raise ValueError(f"{path}: missing engine")
        if engine != "hangul" and "dictionary" not in fields:
            raise ValueError(f"{path}: missing dictionary")
        if (engine == "mixed") != ("table_dictionary" in fields):
            raise ValueError(f"{path}: table_dictionary is required only for mixed methods")
        deps = [fields[k] for k in ("dictionary", "table_dictionary") if k in fields]
        if len(deps) != len(set(deps)):
            raise ValueError(f"{path}: dictionaries must be distinct")
        for dep in deps:
            if dep not in built and dep not in unavailable:
                raise ValueError(f"{path}: no build rule for {dep}")
        if all(dep in built for dep in deps):
            yield mid
        else:
            print(f"Skipping {mid}: missing {', '.join(sorted(set(deps) - built))}", file=sys.stderr)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--built", nargs="*", default=[])
    parser.add_argument("--unavailable", nargs="*", default=[])
    parser.add_argument("--files", nargs="*", type=Path, required=True)
    args = parser.parse_args()
    try:
        print(";".join(discover(args.files, set(args.built), set(args.unavailable))))
    except ValueError as exc:
        sys.exit(str(exc))
