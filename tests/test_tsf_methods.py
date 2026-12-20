# SPDX-License-Identifier: MPL-2.0
"""Check actual committed text in independent TSF processes with a shared test HKCU."""
from contextlib import contextmanager
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import uuid
import winreg


def test(exe, dll, root, key, prefs):
    for name in ("PrimeTsf.dll", "methods/pinyin.ini", "dict/pinyin.dict",
                 "methods/wubi86.ini", "dict/wubi86.dict", "methods/wubi_pinyin.ini"):
        dest = root / name
        dest.parent.mkdir(exist_ok=True)
        shutil.copyfile(dll.parent / name, dest)
    ini = root / "prime.ini"
    ini.write_text("[windows]\nzh_CN = pinyin, wubi86\n", encoding="utf-8")

    @contextmanager
    def host():
        with subprocess.Popen([exe, root / "PrimeTsf.dll", key], text=True,
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE) as p:
            def send(keys):
                print(0, keys, file=p.stdin, flush=True)
                response = p.stdout.readline().split()
                assert response, "host exited before reporting document text"
                return "".join(chr(int(x, 16)) for x in response[1:])
            try:
                yield send
            finally:
                p.stdin.close()
                assert p.wait(timeout=5) == 0

    def selected():
        return winreg.QueryValueEx(prefs, "zh_CN")[0]

    winreg.SetValueEx(prefs, "zh_TW", 0, winreg.REG_SZ, "cangjie5")
    with host() as a, host() as b:
        assert b("SHI1") == "是"
        b(":blur")
        a(":next")
        assert selected() == "wubi86"
        a(":blur")
        b(":focus")
        assert b("WQVB1") == "是你好"
        with host() as fresh:
            assert fresh("WQ1") == "你"
        # The original Wubi composition survives a preference change.
        b("WQ")
        b(":blur")
        a(":focus")
        a(":next")
        assert selected() == "pinyin"
        a(":blur")
        b(":focus")
        assert b("1") == "是你好你"
        assert b("SHI1") == "是你好你是"
        b(":toggle")
        b(":blur")
        a(":focus")
        a(":next")
        a(":blur")
        b(":focus")
        b(":next")  # direct input -> enabled, no method change
        assert selected() == "wubi86"
        assert b("WQ1") == "是你好你是你"
    assert winreg.QueryValueEx(prefs, "zh_TW")[0] == "cangjie5"
    # Missing dictionary and selective installation both fall back locally.
    installed = root / "installed.ini"
    installed.write_text("[installation]\nmethods = pinyin\n", encoding="utf-8")
    with host() as single:
        single(":next")
        assert single("SHI1") == "是"
    ini.write_text("[windows]\nzh_CN = pinyin, wubi86, wubi_pinyin\n", encoding="utf-8")
    installed.write_text("[installation]\nmethods = wubi_pinyin\n", encoding="utf-8")
    with host() as mixed:
        assert mixed("WQVB1NIHAO1") == "你好你好"
        assert mixed("RUANJIANKAIFA1") == "你好你好软件开发"
        assert mixed("NI2SHI1") == "你好你好软件开发悄是"
    installed.unlink()
    (root / "dict/wubi86.dict").unlink()
    with host() as fallback:
        assert fallback("SHI1") == "是"
    assert selected() == "wubi86"

    for method in ("flypy", "mspy", "zrm", "sogou", "abc"):
        name = f"methods/{method}.ini"
        shutil.copyfile(dll.parent / name, root / name)
    # Verify a custom fallback in a real TSF host, then the compiled profile defaults.
    ini.write_text("[windows]\nzh_CN=custom\n[method_fallbacks]\ncustom=abc\n", encoding="utf-8")
    installed.write_text("[installation]\nmethods = flypy, abc\n", encoding="utf-8")
    with host() as send:
        assert send("ASGORF1") == "中国人"
    ini.write_text("[windows]\n", encoding="utf-8")
    installed.write_text("[installation]\nmethods = flypy, mspy, zrm, sogou, abc\n", encoding="utf-8")
    with host() as send:
        assert send("NIHC1") == "你好"
        send(":next")
        assert selected() == "mspy"
        assert send("NIHK1BZJ;;") == "你好你好北京；"
    with host() as send:
        assert send("XIOJ1") == "西安"
        send(":next")
        assert selected() == "zrm"
        assert send("BZJY1") == "西安北京"
        send(":next")
        assert selected() == "sogou"
        assert send("M;TMJM;") == "西安北京明天见；"
        send(":next")
        assert selected() == "abc"
        assert send("ASGORF1") == "西安北京明天见；中国人"
        send(":next")
        assert selected() == "flypy"


if __name__ == "__main__":
    key = rf"Software\PRIME-test-{uuid.uuid4()}"
    with tempfile.TemporaryDirectory(dir=Path(sys.argv[1]).parent) as work:
        try:
            with winreg.CreateKey(winreg.HKEY_CURRENT_USER, key + r"\Software\PRIME\Methods") as prefs:
                test(Path(sys.argv[1]), Path(sys.argv[2]), Path(work), key, prefs)
        finally:
            for suffix in (r"\Software\PRIME\Methods", r"\Software\PRIME", r"\Software", ""):
                winreg.DeleteKey(winreg.HKEY_CURRENT_USER, key + suffix)
