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
        result = subprocess.run([setup, action, target], stdin=subprocess.DEVNULL)
        if result.returncode != expected:
            raise RuntimeError(f"{action} returned {result.returncode}, expected {expected}")

    def check_blocked():
        blocker = target / "methods"
        blocker.write_bytes(b"unowned")
        before = snapshot(target)
        run("install", 1)
        if snapshot(target) != before:
            raise RuntimeError("A blocked directory left a partial install")
        blocker.unlink()

    target.mkdir()
    (package / "prime.ini").write_bytes(b"test")
    # An earlier data file makes a partial upgrade observable on NTFS.
    (package / "layouts").mkdir()
    layout = package / "layouts" / "test.ini"
    layout.write_bytes(b"original")
    (package / "methods").mkdir()
    method = package / "methods" / "test.ini"
    method.write_bytes(b"method")
    check_blocked()
    method.unlink()
    run("install")
    layout.write_bytes(b"updated")
    method.write_bytes(b"method")
    check_blocked()
    run("install")
    for source in (layout, method):
        if (target / source.relative_to(package)).read_bytes() != source.read_bytes():
            raise RuntimeError(f"Upgrade did not install {source}")
    run("uninstall")
    if target.exists():
        raise RuntimeError("Uninstall left files behind")


if __name__ == "__main__":
    os.environ.update(PRIME_SETUP_TEST="1", __COMPAT_LAYER="RunAsInvoker")
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as temp:
        package = Path(temp) / "package"
        package.mkdir()
        check_parent_conflict(package, Path(temp) / "target")
