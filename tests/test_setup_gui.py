# SPDX-License-Identifier: MPL-2.0
"""Exercise the native setup dialog with real Win32 control messages."""
from contextlib import contextmanager
import ctypes as c
from ctypes import wintypes as w
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
from uuid import UUID

user = c.WinDLL("user32")
user.SendMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
user.SendMessageW.restype = w.LPARAM
user.GetDlgItem.argtypes = [w.HWND, c.c_int]
user.GetDlgItem.restype = w.HWND
send = user.SendMessageW
item = user.GetDlgItem


def wait_for(proc, condition):
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        value = condition()
        if value:
            return value
        if proc.poll() is not None:
            raise RuntimeError(f"Setup exited early ({proc.returncode})")
        time.sleep(.03)
    raise TimeoutError("Native setup dialog did not respond")


def dialog(proc, control, exclude=None):
    found = []

    @c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
    def visit(hwnd, unused):
        pid = w.DWORD()
        user.GetWindowThreadProcessId(hwnd, c.byref(pid))
        if (pid.value == proc.pid and hwnd != exclude and user.IsWindowVisible(hwnd)
                and item(hwnd, control)):
            found.append(hwnd)
        return True

    user.EnumWindows(visit, 0)
    return found[0] if found else None


def label(hwnd, control):
    buf = c.create_unicode_buffer(2048)
    send(item(hwnd, control), 0x0D, len(buf), c.addressof(buf))  # WM_GETTEXT
    return buf.value


def click(hwnd, control):
    assert user.IsWindowEnabled(item(hwnd, control)), (control, label(hwnd, 109))
    user.PostMessageW(item(hwnd, control), 0xF5, 0, 0)  # BM_CLICK


class Variant(c.Structure):
    _fields_ = [("vt", w.WORD), ("reserved", w.WORD * 3), ("child", w.LONG),
                ("padding", c.c_byte * (2 * c.sizeof(c.c_void_p) - 4))]


def row_names(listing):
    # Read the list view's first column through IAccessible::get_accName.
    iid = UUID("618736E0-3C3D-11CF-810C-00AA00389B71").bytes_le
    acc = c.c_void_p()
    c.OleDLL("ole32").CoInitialize(None)
    c.OleDLL("oleacc").AccessibleObjectFromWindow(w.HWND(listing), w.DWORD(-4), iid, c.byref(acc))
    table = c.cast(acc, c.POINTER(c.POINTER(c.c_void_p))).contents
    release = c.WINFUNCTYPE(w.ULONG, c.c_void_p)(table[2])
    get_name = c.WINFUNCTYPE(c.HRESULT, c.c_void_p, Variant, c.POINTER(c.c_void_p))(table[10])
    names = []
    try:
        for i in range(send(listing, 0x1004, 0, 0)):
            child = Variant(vt=3, child=i + 1)  # VT_I4, child IDs start at 1
            value = c.c_void_p()
            result = get_name(acc, child, c.byref(value))
            assert result == 0 and value.value, (i, result)
            names.append(c.wstring_at(value))
            c.windll.oleaut32.SysFreeString(value)
    finally:
        release(acc)
        c.windll.ole32.CoUninitialize()
    return names


def checked(listing):
    return [i for i in range(send(listing, 0x1004, 0, 0))
            if send(listing, 0x102C, i, 0xF000) == 0x2000]  # LVM_GETITEMSTATE


def toggle(listing, index):
    for key in [0x24] + [0x28] * index + [0x20]:
        send(listing, 0x100, key, 1)  # WM_KEYDOWN: Home, Down, Space
        send(listing, 0x101, key, 1)


@contextmanager
def window(setup, target=None, expected=0):
    args = [setup, "--gui"]
    if target:
        args.append(target)
    with subprocess.Popen(args, stdin=subprocess.DEVNULL) as proc:
        try:
            hwnd = wait_for(proc, lambda: dialog(proc, 104))
            yield proc, hwnd, item(hwnd, 104)
            code = proc.wait(10)
            assert code == expected, (code, expected, target)
        finally:
            if proc.poll() is None:
                proc.kill()


def finish(proc, hwnd, *, expect_error=False):
    # The modal completion message has its own OK button.
    message = wait_for(proc, lambda: dialog(proc, 2, hwnd) or dialog(proc, 1, hwnd))
    # Keep the installer diagnostic if an operation failed unexpectedly.
    @c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
    def report(child, unused):
        text = c.create_unicode_buffer(2048)
        send(child, 0x0D, len(text), c.addressof(text))
        if text.value.startswith("Error:"):
            print(ascii(text.value), file=sys.stderr)
        return True

    if not expect_error:
        user.EnumChildWindows(message, report, 0)
    user.PostMessageW(message, 0x10, 0, 0)  # WM_CLOSE


def footprint(target):
    total = sum(p.stat().st_size for p in target.rglob("*") if p.is_file())
    return f"{(total * 10 + 524288) // 1048576 / 10:.1f} MiB"


def exercise(setup, target):
    # Sorted method IDs: cangjie5, japanese, pinyin, quick5.
    with window(setup, target) as (proc, hwnd, listing):
        assert checked(listing) == [0, 1, 2, 3]
        assert row_names(listing) == ["cangjie5", "日本語 テスト", "测试全拼", "quick5"]
        assert not user.IsWindowVisible(item(hwnd, 110))
        click(hwnd, 106)
        wait_for(proc, lambda: not checked(listing))
        assert not user.IsWindowEnabled(item(hwnd, 1))
        toggle(listing, 1)
        toggle(listing, 2)
        assert checked(listing) == [1, 2]
        assert not send(item(hwnd, 114), 0xF0, 0, 0)  # BM_GETCHECK
        click(hwnd, 114)
        wait_for(proc, lambda: send(item(hwnd, 114), 0xF0, 0, 0))
        initial = label(hwnd, 108)
        assert not target.exists()
        click(hwnd, 1)
        finish(proc, hwnd)
    assert footprint(target) in initial, initial
    assert {p.name for p in (target / "dict").iterdir()} == {"japanese.dict", "pinyin.dict"}
    manifest = target / ".prime-tsf-files"
    config = target / "prime.ini"
    assert b"learning = true" in config.read_bytes()
    assert (setup.parent / "prime.ini").read_bytes() == b"[windows]\n"
    timestamp = manifest.stat().st_mtime_ns
    with window(target / "PrimeSetup.exe") as (proc, hwnd, listing):
        assert send(item(hwnd, 114), 0xF0, 0, 0)
        click(hwnd, 114)
        wait_for(proc, lambda: not send(item(hwnd, 114), 0xF0, 0, 0))
        click(hwnd, 113)
        wait_for(proc, lambda: send(item(hwnd, 114), 0xF0, 0, 0))
        click(hwnd, 114)
        wait_for(proc, lambda: not send(item(hwnd, 114), 0xF0, 0, 0))
        config.write_bytes(config.read_bytes() + b"; preserve unrelated edits\n")
        click(hwnd, 1)
        finish(proc, hwnd)
    assert config.read_bytes().endswith(b"learning = false\n; preserve unrelated edits\n")
    assert manifest.stat().st_mtime_ns == timestamp
    before = manifest.read_bytes()
    # A second installation changed the manifest while the picker was open.
    with window(setup, target, expected=1) as (proc, hwnd, listing):
        toggle(listing, 1)
        stamp = manifest.stat().st_mtime + 10
        os.utime(manifest, (stamp, stamp))
        click(hwnd, 1)
        finish(proc, hwnd, expect_error=True)
    assert manifest.read_bytes() == before
    assert (target / "dict" / "japanese.dict").exists()
    # A smaller package must not silently drop an installed method.
    missing = setup.parent / "methods" / "japanese.ini"
    original = missing.read_bytes()
    missing.unlink()
    with window(setup, target) as (proc, hwnd, listing):
        assert row_names(listing)[1] == "日本語 テスト"
        assert checked(listing) == [1, 2]
        assert not user.IsWindowEnabled(item(hwnd, 1))
        # Learning alone needs neither the missing method nor an upgrade.
        click(hwnd, 114)
        wait_for(proc, lambda: user.IsWindowEnabled(item(hwnd, 1)))
        click(hwnd, 114)
        wait_for(proc, lambda: not user.IsWindowEnabled(item(hwnd, 1)))
        click(hwnd, 105)
        wait_for(proc, lambda: len(checked(listing)) == 4)
        assert not user.IsWindowEnabled(item(hwnd, 1))
        click(hwnd, 2)
    missing.write_bytes(original)
    with window(setup, target) as (proc, hwnd, listing):
        assert checked(listing) == [1, 2]
        click(hwnd, 105)
        wait_for(proc, lambda: len(checked(listing)) == 4)
        click(hwnd, 113)
        wait_for(proc, lambda: checked(listing) == [1, 2])
        click(hwnd, 110)
        question = wait_for(proc, lambda: dialog(proc, 7))
        click(question, 7)  # IDNO
        wait_for(proc, lambda: user.IsWindowEnabled(hwnd))
        click(hwnd, 2)
    assert (target / ".prime-tsf-files").read_bytes() == before
    (target / "prime.ini").write_bytes(b"[windows]\nlearning=true\n")
    with window(setup, target) as (proc, hwnd, listing):
        toggle(listing, 1)
        toggle(listing, 0)
        toggle(listing, 3)
        assert checked(listing) == [0, 2, 3]
        changed = label(hwnd, 108)
        assert footprint(target) in changed
        click(hwnd, 1)
        finish(proc, hwnd)
    assert changed.endswith(footprint(target)), changed
    assert (target / "prime.ini").read_bytes() == b"[windows]\nlearning=true\n"
    assert {p.name for p in (target / "dict").iterdir()} == {"shared.dict", "pinyin.dict"}
    # An installed copy must find its own custom directory. Never fall back
    # to the actual machine-wide installation during a test.
    with window(target / "PrimeSetup.exe") as (proc, hwnd, listing):
        assert label(hwnd, 103) == str(target)
        assert row_names(listing) == ["cangjie5", "测试全拼", "quick5"]
        assert checked(listing) == [0, 1, 2]
        toggle(listing, 0)
        click(hwnd, 1)
        finish(proc, hwnd)
    assert (target / "dict" / "shared.dict").exists()
    with window(setup, target) as (proc, hwnd, listing):
        assert checked(listing) == [2, 3]
        click(hwnd, 110)
        question = wait_for(proc, lambda: dialog(proc, 6))
        click(question, 6)  # IDYES
        finish(proc, hwnd)
    assert not target.exists()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as temp:
        root = Path(temp)
        os.environ.update(PRIME_SETUP_TEST="1", __COMPAT_LAYER="RunAsInvoker",
                          ProgramW6432=temp, ProgramFiles=temp)
        package = root / "source"
        package.mkdir()
        setup = package / "PrimeSetup.exe"
        shutil.copyfile(sys.argv[1], setup)
        (package / "PrimeTsf.dll").write_bytes(b"test")
        (package / "prime.ini").write_bytes(b"[windows]\n")
        (package / "methods").mkdir()
        (package / "dict").mkdir()
        for name in ("pinyin", "japanese", "quick5", "cangjie5"):
            stem = "shared" if name in ("quick5", "cangjie5") else name
            (package / "methods" / (name + ".ini")).write_text(
                f"[method]\nid={name}\nengine=table\ndictionary=dict/{stem}.dict\n")
            (package / "dict" / (stem + ".dict")).write_bytes(b"x" * (2 << 20))
        for name, display in (("japanese", "日本語 テスト"), ("pinyin", "测试全拼")):
            with (package / "methods" / (name + ".ini")).open("a", encoding="utf-8") as f:
                f.write(f"name = {display} ; comment\n")
        exercise(setup, root / "custom location")

        # The mixed method uses two files, both already counted if the
        # standalone methods are selected. Verify the actual GUI total.
        (package / "methods/wubi86.ini").write_text(
            "[method]\nid=wubi86\nengine=table\ndictionary=dict/wubi86.dict\n")
        (package / "methods/wubi_pinyin.ini").write_text(
            "[method]\nid=wubi_pinyin\nengine=mixed\ndictionary=dict/pinyin.dict\n"
            "table_dictionary=dict/wubi86.dict\n")
        (package / "dict/wubi86.dict").write_bytes(b"w" * (2 << 20))
        target = root / "mixed"
        with window(setup, target) as (proc, hwnd, listing):
            assert checked(listing) == list(range(6))
            total = label(hwnd, 108)
            click(hwnd, 1)
            finish(proc, hwnd)
        assert footprint(target) in total
        assert (target / "methods/wubi_pinyin.ini").is_file()

        # New IDs and edits must be picked up on the next launch without a rebuild.
        custom = package / "methods/custom.ini"
        for value, expected in [("自定义".encode(), "自定义"), (b"Updated", "Updated"),
                                (b"\xff", "custom"), (b"", "custom")]:
            custom.write_bytes(b"[method]\nid=custom\nengine=hangul\nname=" + value)
            with window(setup, target) as (proc, hwnd, listing):
                assert row_names(listing)[1] == expected
                click(hwnd, 2)
