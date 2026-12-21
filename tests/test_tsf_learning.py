# SPDX-License-Identifier: MPL-2.0
"""Two live TSF hosts sharing an isolated per-user dictionary."""
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
import ctypes
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib


def entries(path):
    data = path.read_bytes()
    magic, version, count, clock, size, crc, reserved = struct.unpack_from("<8s6I", data)
    assert (magic, version, reserved, size) == (b"PRIMEUSR", 1, 0, len(data) - 32)
    assert zlib.crc32(data[:24] + data[32:]) == crc
    pos = 32
    result = {}
    for _ in range(count):
        tick, uses, k, t = struct.unpack_from("<IIBB", data, pos)
        pos += 10
        key = data[pos:pos + k].decode()
        text = data[pos + k:pos + k + t].decode()
        pos += k + t
        result[key, text] = (tick, uses)
    assert pos == len(data) and len(result) == count
    return clock, result


def test(exe, dll, root):
    home = root / "profile"
    home.mkdir()
    users = home / "PRIME" / "user"
    path = users / "pinyin.dict"
    for name in ("PrimeTsf.dll", "methods/pinyin.ini", "dict/pinyin.dict"):
        dest = root / name
        dest.parent.mkdir(exist_ok=True)
        shutil.copyfile(dll.parent / name, dest)
    ini = root / "prime.ini"
    # The firmware option must not opt Windows in.
    config = "[ime]\nlearning = true\n[windows]\nzh_CN = pinyin\n"
    ini.write_text(config, encoding="utf-8")

    @contextmanager
    def host():
        env = dict(os.environ, LOCALAPPDATA=str(home), PRIME_TSF_LOG="")
        with subprocess.Popen([exe, root / "PrimeTsf.dll"], env=env, text=True,
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE) as p:
            def send(keys, scope=0):
                p.stdin.write(f"{scope} {keys}\n")
                p.stdin.flush()
                response = p.stdout.readline().split()
                assert response, "TSF host exited before reporting document text"
                return int(response[0]), "".join(chr(int(x, 16)) for x in response[1:])
            try:
                yield send
            finally:
                p.stdin.close()
                assert p.wait(timeout=5) == 0

    with host() as send:
        assert send("SHI3") == (0, "事")
    assert not users.exists()
    # The TIP declines personalization in high-integrity processes.
    if ctypes.windll.shell32.IsUserAnAdmin():
        return 77
    ini.write_text(config + "learning = true\n", encoding="utf-8")
    with host() as send:
        for scope in (31, 61, 63, 64, 65, 66, -4):
            queries, text = send("SHI3", scope)
            assert queries and text.endswith("事")
        send("SH", 61)
        assert send("I2")[1].endswith("时")  # finish a private composition
    assert not users.exists()
    # Password style, no HWND, dynamic mask, failed window lookup, malformed
    # value, failed scope provider, explicit IS_PRIVATE and failed attribute.
    # Even an attempt to load the dictionary would create its lock directory.
    blocked = (-101, -102, -104, -105, -106, -107, -108, -109)
    for scope in blocked:
        with host() as send:
            assert send("SHI3", scope)[1] == "事"
        assert not users.exists(), scope

    # No scope at a caret in a native Edit and an editor unknown to the DLL.
    for scope in (-100, -103):
        with host() as send:
            assert send("SHI3SHI1", scope)[1] == "事事", scope
        assert entries(path) == (2, {("shi", "事"): (2, 2)})
        path.unlink()

    # Blocked fields must not see or update an existing learned preference.
    with host() as send:
        assert send("SHI3", -103)[1] == "事"
        old = path.read_bytes()
        for scope in blocked:
            assert send("SHI1", scope)[1].endswith("是"), scope
        send("SH", -108)
        assert send("I1", -103)[1].endswith("是")
        send("SH", -103)
        assert send("I1", -108)[1].endswith("是")
        # VT_EMPTY can mean multiple scopes over a nonempty selection.
        send(":select", -103)
        assert send("SHI1", -103)[1] == "是"
        assert path.read_bytes() == old
        assert send("SHI1", -103)[1] == "是事"
    path.unlink()
    with host() as a, host() as b:
        # Both build a candidate list from the same empty snapshot.
        a("SHI")
        b("SHI")
        assert a("3")[1] == "事"
        assert b("3")[1] == "事"
        assert entries(path) == (2, {("shi", "事"): (2, 2)})
        old = path.read_bytes()
        assert a("SHI1", 61)[1].endswith("是")
        assert b("SHI2", 31)[1].endswith("时")
        assert path.read_bytes() == old
        assert a("SHI1")[1].endswith("事")
        assert b("SHI2")[1].endswith("是")
        assert a("SHI1")[1].endswith("事")  # frequency beats a single correction
        assert entries(path) == (5, {("shi", "事"): (5, 4), ("shi", "是"): (4, 1)})
        # Deny replacement, then retry without double counting.
        old = path.read_bytes()
        with path.open("rb"):
            assert a("SHI2")[1].endswith("是")
            assert path.read_bytes() == old
        a(":blur")
        a(":focus")
        assert entries(path) == (6, {("shi", "事"): (5, 4), ("shi", "是"): (6, 2)})
        # Both writers lose the file lock, then retry in parallel.
        a("SHI")
        b("SHI")
        with (users / "pinyin.dict.lock").open("rb"):
            assert a("2")[1].endswith("是")
            assert b("2")[1].endswith("是")
            assert entries(path)[0] == 6
        with ThreadPoolExecutor(max_workers=2) as pool:
            list(pool.map(lambda send: send(":blur"), (a, b)))
        for send in (a, b):
            send(":blur")  # retry a contended lock without another selection
            send(":focus")
        assert entries(path) == (8, {("shi", "事"): (5, 4), ("shi", "是"): (8, 4)})
        assert b("SHI1")[1].endswith("是")  # ties favour the latest across processes
        path.unlink()
        assert b("SHI3")[1].endswith("事")
        assert entries(path) == (1, {("shi", "事"): (1, 1)})
        path.unlink()
        assert b("SHI1")[1].endswith("是")
    assert entries(path) == (1, {("shi", "是"): (1, 1)})
    path.write_bytes(b"damaged")
    with host() as send:
        send("SHI3")
    assert path.read_bytes() == b"damaged"

    # Identical key sequences learn independently despite the shared dictionary.
    for method, digit, picked in (("flypy", "3", "事"), ("mspy", "2", "时"),
                                  ("zrm", "2", "时"), ("sogou", "3", "事"), ("abc", "2", "时")):
        code = "VI" if method == "abc" else "UI"
        name = f"methods/{method}.ini"
        shutil.copyfile(dll.parent / name, root / name)
        ini.write_text(f"[windows]\nzh_CN={method}\nlearning=true\n", encoding="utf-8")
        with host() as send:
            assert send(code + "1" + code + digit)[1] == "是" + picked
        with host() as send:
            assert send(code + "1")[1] == picked
            assert send(code + "1", 61)[1] == picked + "是"
        assert entries(users / (method + ".dict")) == (
            3, {(code.lower(), "是"): (1, 1), (code.lower(), picked): (3, 2)})
    assert path.read_bytes() == b"damaged"

    # An exact mixed pick survives a process restart without touching the
    # pure Pinyin file. A Wubi completion must not become a learned code.
    if (dll.parent / "methods/wubi_pinyin.ini").is_file():
        for name in ("methods/wubi_pinyin.ini", "dict/wubi86.dict"):
            shutil.copyfile(dll.parent / name, root / name)
        ini.write_text("[windows]\nzh_CN=wubi_pinyin\nlearning=true\n", encoding="utf-8")
        with host() as send:
            assert send("NI2WQV4")[1] == "悄你好"
        with host() as send:
            assert send("NI1")[1] == "悄"
            assert send("NI1", 61)[1] == "悄你"
        assert entries(users / "wubi_pinyin.dict") == (2, {("ni", "悄"): (2, 2)})
        with host() as send:
            assert send("SHI2WO2")[1] == "椒伙"
        with host() as send:
            assert send("HAO1")[1] == "虚"
            assert send("HAO1", 61)[1] == "虚好"
            assert send("WQVBKHLGNIHAO1")[1] == "虚好你好中国你好"
        method = root / "methods/wubi_pinyin.ini"
        method.write_text(method.read_text(encoding="utf-8") + "\n[mixed]\nadaptive=false\n",
                          encoding="utf-8")
        with host() as send:
            assert send("HAO1NI1")[1] == "好悄"  # exact picks still apply
        assert path.read_bytes() == b"damaged" and not (users / "wubi86.dict").exists()
    return 0


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(dir=Path(sys.argv[1]).parent) as work:
        sys.exit(test(Path(sys.argv[1]), Path(sys.argv[2]), Path(work)))
