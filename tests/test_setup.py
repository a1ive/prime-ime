# SPDX-License-Identifier: MPL-2.0
"""Exercise PrimeSetup's file handling without elevation or registration."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def snapshot(root):
    return {p.relative_to(root): p.read_bytes() if p.is_file() else None
            for p in root.rglob("*")}


def check_parent_conflict(package, target):
    setup = package / "PrimeSetup.exe"
    shutil.copyfile(sys.argv[1], setup)
    for arch in ("", "x86", "arm64"):
        (package / arch).mkdir(exist_ok=True)
        (package / arch / "PrimeTsf.dll").write_bytes(b"test")

    def run(action, expected=0):
        args = [setup, action, target]
        if action == "install" and (package / "dict" / "pinyin.dict").exists():
            args.append("--methods=pinyin,hangul2")
        result = subprocess.run(args, stdin=subprocess.DEVNULL)
        if result.returncode != expected:
            raise RuntimeError(f"{action} returned {result.returncode}, expected {expected}")

    def check_blocked():
        blocker = target / "dict"
        blocker.write_bytes(b"unowned")
        before = snapshot(target)
        run("install", 1)
        if snapshot(target) != before:
            raise RuntimeError("A blocked directory left a partial install")
        blocker.unlink()

    target.mkdir()
    (package / "prime.ini").write_bytes(b"[windows]\n")
    # An earlier data file makes a partial upgrade observable on NTFS.
    (package / "layouts").mkdir()
    layout = package / "layouts" / "test.ini"
    layout.write_bytes(b"original")
    (package / "methods").mkdir()
    (package / "methods" / "hangul2.ini").write_bytes(b"[method]\nid=hangul2\nengine=hangul\n")
    (package / "dict").mkdir()
    method = package / "dict" / "pinyin.dict"
    config = package / "methods" / "pinyin.ini"
    config.write_bytes(b"[method]\nid=pinyin\nengine=phonetic\ndictionary=dict/pinyin.dict\n")
    method.write_bytes(b"dictionary")
    check_blocked()
    method.unlink()
    config.unlink()
    run("install")
    layout.write_bytes(b"updated")
    config.write_bytes(b"[method]\nid=pinyin\nengine=phonetic\ndictionary=dict/pinyin.dict\n")
    method.write_bytes(b"dictionary")
    check_blocked()
    run("install")
    for source in (layout, method):
        if (target / source.relative_to(package)).read_bytes() != source.read_bytes():
            raise RuntimeError(f"Upgrade did not install {source}")
    run("uninstall")
    if target.exists():
        raise RuntimeError("Uninstall left files behind")


def check_selection(package, target):
    setup = package / "PrimeSetup.exe"
    manifest = target / ".prime-tsf-files"
    state = target / "installed.ini"
    config = target / "prime.ini"
    shared = {"cangjie5": "shared", "quick5": "shared"}
    ids = {"pinyin", "japanese", "japanese-lite", "hangul2", "wubi86", *shared}
    for name in ids - {"hangul2", "pinyin"}:
        stem = shared.get(name, name)
        (package / "methods" / (name + ".ini")).write_text(
            f"[method]\nid={name}\nengine=table\ndictionary=dict/{stem}.dict\n")
        (package / "dict" / (stem + ".dict")).write_bytes(b"test")
    ids.add("wubi_pinyin")
    (package / "methods" / "wubi_pinyin.ini").write_text(
        "[method]\nid=wubi_pinyin\nengine=mixed\ndictionary=dict/pinyin.dict\n"
        "table_dictionary=dict/wubi86.dict\n")
    (package / "installed.ini").write_bytes(b"not package data")

    def run(*args, expected=0, exe=setup):
        before = snapshot(target)
        p = subprocess.run([exe, *args, target], stdin=subprocess.DEVNULL,
                           capture_output=True, encoding="utf-8")
        if p.returncode != expected:
            raise RuntimeError(f"{args}: {p.returncode}: {p.stdout} {p.stderr}")
        if (expected or args[0] == "list") and snapshot(target) != before:
            raise RuntimeError(f"{args} changed the installation")
        return p.stdout.splitlines()

    def check(names):
        assert set(run("list")) == names
        assert {p.stem for p in (target / "methods").glob("*.ini")} == names
        dictionaries = {shared.get(i, i) for i in names - {"hangul2", "wubi_pinyin"}}
        if "wubi_pinyin" in names:
            dictionaries.update(("pinyin", "wubi86"))
        assert {p.stem for p in (target / "dict").glob("*.dict")} == dictionaries
        assert set(manifest.read_text().splitlines()) == {
            str(p.relative_to(target)) for p in target.rglob("*")
            if p.is_file() and p != manifest and p.name != "keep.me"}

    target.mkdir()
    keep = target / "keep.me"
    keep.write_bytes(b"foreign")
    state.write_bytes(b"foreign")
    run("install", "--methods=pinyin", expected=1)
    state.unlink()
    for option in ("--methods=", "--methods=pinyin,", "--add=../bad"):
        run("install", option, expected=2)
    run("list", "--add=pinyin", expected=2)
    run("install", "--methods=pinyin", "--add=wubi86", expected=2)
    run("uninstall", "--add=pinyin", expected=2)
    run("install", "--methods=unknown", expected=1)
    # A byte-identical but unselected file is not evidence of an old install.
    (target / "dict").mkdir()
    foreign = target / "dict" / "wubi86.dict"
    shutil.copyfile(package / "dict" / foreign.name, foreign)
    run("--learning=on", expected=1)
    run("uninstall", "--learning=off", expected=2)
    run("list", "--learning=on", expected=2)
    run("--learning=bad", expected=2)
    run("--learning=on", "--learning=off", expected=2)
    result = run("install", "--methods=pinyin,japanese", "--learning=on")
    assert foreign.read_bytes() == b"test"
    assert r"dict\wubi86.dict" not in manifest.read_text().splitlines()
    foreign.unlink()
    assert {s for s in result if s.startswith("Profile:")} == {"Profile: zh_CN", "Profile: ja_JP"}
    check({"pinyin", "japanese"})
    assert b"learning = true" in config.read_bytes()
    before = {p: p.stat().st_mtime_ns for p in target.rglob("*") if p.is_file() and p != config}
    original = b"\xef\xbb\xbf[ime]\r\nlearning=true\r\n[windows]\r\nlearning = yes ; keep\r\n"
    config.write_bytes(original)
    # Deny replacement. Neither the original nor any temporary file may change the snapshot.
    with config.open("rb"):
        run("--learning=off", expected=1)
    run("--learning=off", exe=target / "PrimeSetup.exe")
    assert config.read_bytes() == original.replace(b"yes", b"false")
    run("--learning=on")
    assert config.read_bytes() == original.replace(b"yes", b"true")
    assert all(p.stat().st_mtime_ns == tick for p, tick in before.items())
    config.write_bytes(b"[windows]\nzh_CN=wubi86\n")
    run("install", "--methods=pinyin", expected=1)
    config.write_bytes(b"[windows]\nzh_CN=custom\n[method_fallbacks]\ncustom=pinyin\n")
    run("install", "--methods=pinyin")
    check({"pinyin"})
    config.write_bytes(b"[windows]\nzh_CN=\n")
    run("install", "--methods=pinyin", expected=1)
    config.write_bytes(b"[windows]\n")
    run("install", "--methods=pinyin,japanese")
    custom = b"[windows]\nlearning=true\n"
    config.write_bytes(custom)
    run("install")
    check({"pinyin", "japanese"})
    run("install", "--add=wubi86,pinyin")
    check({"pinyin", "japanese", "wubi86"})
    assert config.read_bytes() == custom
    run("uninstall", "--methods=wubi86,unknown", expected=1)
    # Use the installed EXE instead of the package copy.
    run("uninstall", "--methods=wubi86,pinyin", exe=target / "PrimeSetup.exe")
    check({"japanese"})
    (package / "dict" / "pinyin.dict").unlink()
    run("install", "--add=pinyin", expected=1)
    (package / "dict" / "pinyin.dict").write_bytes(b"repaired")
    (package / "dict" / "wubi86.dict").unlink()
    run("install", "--methods=wubi_pinyin", expected=1)
    (package / "dict" / "wubi86.dict").write_bytes(b"restored")
    run("install", "--methods=wubi_pinyin")
    check({"wubi_pinyin"})
    run("install")
    check({"wubi_pinyin"})
    run("install", "--add=pinyin,wubi86")
    check({"wubi_pinyin", "pinyin", "wubi86"})
    run("uninstall", "--methods=wubi86", exe=target / "PrimeSetup.exe")
    check({"wubi_pinyin", "pinyin"})
    run("uninstall", "--methods=wubi_pinyin")
    check({"pinyin"})
    run("install", "--methods=hangul2")
    check({"hangul2"})
    state.write_bytes(b"[installation]\nmethods=pinyin")
    run("uninstall", "--methods=pinyin", expected=1)
    state.write_bytes(b"[installation]\nmethods=../bad")
    run("install", expected=1)
    run("install", "--methods=japanese-lite,cangjie5,quick5")
    check({"japanese-lite", "cangjie5", "quick5"})
    run("uninstall", "--methods=quick5")
    check({"japanese-lite", "cangjie5"})
    run("uninstall", "--methods=cangjie5,japanese-lite")
    assert snapshot(target) == {Path("keep.me"): b"foreign"}
    run("install")
    check(ids)
    # Simulate the older, path-only manifest and no separate selection.
    state.unlink()
    manifest.write_text(manifest.read_text().replace("installed.ini\n", ""))
    assert set(run("list")) == ids
    run("uninstall", "--methods=japanese")
    check(ids - {"japanese"})
    state.unlink()
    manifest.write_text(manifest.read_text().replace("installed.ini\n", ""))
    run("install")
    check(ids - {"japanese"})
    run("uninstall")
    assert snapshot(target) == {Path("keep.me"): b"foreign"}


def check_product(setup, target, uiless, mode):
    # Run the actual TSF DLL from the selected installation without touching
    # the machine's COM registration, installed profiles or default IME.
    def run(*args):
        subprocess.run([setup, *args, target], check=True, stdin=subprocess.DEVNULL)

    dll = target / "PrimeTsf.dll"
    layouts = {"flypy", "mspy", "zrm", "sogou", "abc"}
    run("install", "--methods=pinyin," + ",".join(sorted(layouts)))
    run("uninstall", "--methods=pinyin")
    run("install")
    assert {p.stem for p in (target / "methods").glob("*.ini")} == layouts
    assert {p.name for p in (target / "dict").glob("*.dict")} == {"pinyin.dict"}
    run("uninstall", "--methods=flypy,mspy,zrm,sogou")
    assert {p.stem for p in (target / "methods").glob("*.ini")} == {"abc"}
    assert (target / "dict/pinyin.dict").is_file()
    run("uninstall")
    assert not target.exists()
    for japanese in ("japanese", "japanese-lite"):
        run("install", f"--methods=pinyin,{japanese}")
        assert {p.stem for p in (target / "dict").glob("*.dict")} == {"pinyin", japanese}
        subprocess.run([uiless, dll], check=True)
        run("uninstall", "--methods=pinyin")
        subprocess.run([mode, dll, "--japanese-only"], check=True)
        run("uninstall", "--methods=" + japanese)
        assert not target.exists()


if __name__ == "__main__":
    os.environ.update(PRIME_SETUP_TEST="1", __COMPAT_LAYER="RunAsInvoker")
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as temp:
        package = Path(temp) / "package"
        package.mkdir()
        if len(sys.argv) == 2:
            check_parent_conflict(package, Path(temp) / "target")
            check_selection(package, Path(temp) / "selected target")
        else:
            check_product(sys.argv[1], Path(temp) / "real", *sys.argv[2:])
