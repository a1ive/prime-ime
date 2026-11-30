#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
r"""Boot a PRIME staging directory in QEMU/OVMF and drive it via the monitor.

Builds a throw-away ESP (shell + EFI/PRIME + startup.nsh) in --work, starts
QEMU headless, then runs a step script: sleep, send keys (through the
emulated USB keyboard), take screenshots. The firmware console is written
to <out>/serial.log.

    python tools/qemu/qemu_smoke.py --arch x64 --stage build/uefi-x64/stage \
        --steps "wait:25;key:f12;key:ctrl-k;type:hello;shot:inspector;key:ctrl-q;wait:3"

Shell: startup.nsh changes to fs0:\EFI\PRIME and runs each --run line in
order (default: the --app image), e.g. --run "load PrimeDxe.efi" --run
Notepad.efi --run KeyInspector.efi. --set SECTION.KEY=VALUE overrides a
prime.ini entry in the staged copy (--set ime.learning=true). --copy FILE
puts an extra file into EFI\PRIME (--copy tests/markdown/sample.md
--app "Notepad.efi sample.md").

Steps (separated by ';'):
    wait:SECONDS    sleep
    key:KEY         HMP sendkey (f12, ctrl-k, shift-left, pgup, esc, ...)
    type:TEXT       sendkey per character (a-z, 0-9, space)
    shot:NAME       screendump to <out>/NAME.ppm (+ NAME.png if Pillow is installed)

Expects the layout of plan.md section 5.4: qemu/ holds the QEMU binaries,
X64_EFI.fd / AA64_EFI.qcow2, and qemu/uefi/EFI/BOOT/BOOT{X64,AA64}.EFI
(the UEFI shell).
"""

import argparse
import os
import shutil
import socket
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


class Monitor:
    def __init__(self, port):
        self.sock = None
        for _ in range(100):
            try:
                self.sock = socket.create_connection(("127.0.0.1", port))
                break
            except OSError:
                time.sleep(0.2)
        if not self.sock:
            raise SystemExit("cannot connect to the QEMU monitor")
        self._read()

    def _read(self, timeout=10):
        buf = b""
        self.sock.settimeout(timeout)
        try:
            while not buf.endswith(b"(qemu) "):
                chunk = self.sock.recv(4096)
                if not chunk:
                    break
                buf += chunk
        except (socket.timeout, ConnectionError):
            pass
        return buf.decode(errors="replace")

    def cmd(self, line):
        try:
            self.sock.sendall(line.encode() + b"\n")
        except ConnectionError:
            return ""
        return self._read()


def override_ini(path, settings):
    """Set SECTION.KEY=VALUE entries in an INI file (added when missing)."""
    with open(path, encoding="utf-8") as f:
        lines = f.read().splitlines()
    for item in settings:
        name, _, value = item.partition("=")
        section, _, key = name.partition(".")
        current, done, end = None, False, None
        for i, line in enumerate(lines):
            t = line.strip()
            if t.startswith("[") and t.endswith("]"):
                if current == section and end is None:
                    end = i
                current = t[1:-1].strip()
            elif current == section and not t.startswith(";") and t.split("=")[0].strip() == key:
                lines[i] = f"{key} = {value}"
                done = True
        if done:
            continue
        if current == section and end is None:
            end = len(lines)
        if end is None:
            lines += ["", f"[{section}]"]
            end = len(lines)
        lines.insert(end, f"{key} = {value}")
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


def make_esp(work, arch, stage, runs, settings, copies=()):
    esp = os.path.join(work, "esp-" + arch)
    shutil.rmtree(esp, ignore_errors=True)
    boot = "BOOTX64.EFI" if arch == "x64" else "BOOTAA64.EFI"
    shell = None
    for d in ("EFI/BOOT", "EFI/boot"):
        p = os.path.join(ROOT, "qemu", "uefi", d, boot)
        if os.path.exists(p):
            shell = p
    if not shell:
        raise SystemExit(f"UEFI shell {boot} not found under qemu/uefi/EFI/BOOT")
    os.makedirs(os.path.join(esp, "EFI", "BOOT"))
    shutil.copy(shell, os.path.join(esp, "EFI", "BOOT", boot))
    shutil.copytree(stage, os.path.join(esp, "EFI", "PRIME"))
    if settings:
        override_ini(os.path.join(esp, "EFI", "PRIME", "prime.ini"), settings)
    for path in copies:
        shutil.copy(path, os.path.join(esp, "EFI", "PRIME", os.path.basename(path)))
    with open(os.path.join(esp, "startup.nsh"), "w", newline="") as f:
        f.write("fs0:\r\ncd \\EFI\\PRIME\r\n")
        for line in runs:
            f.write(line + "\r\n")
    return esp


def qemu_cmd(arch, qemu_dir, esp, out, port):
    exe = ".exe" if os.name == "nt" else ""
    if arch == "x64":
        cmd = [os.path.join(qemu_dir, "qemu-system-x86_64" + exe),
               "-bios", os.path.join(qemu_dir, "X64_EFI.fd"),
               "-M", "q35", "-m", "2048", "-smp", "2", "-accel", "tcg,thread=multi",
               "-device", "vmware-svga", "-device", "usb-ehci",
               "-device", "usb-kbd", "-device", "usb-tablet",
               "-drive", f"file=fat:rw:{esp},format=raw"]
    else:
        cmd = [os.path.join(qemu_dir, "qemu-system-aarch64" + exe),
               "-M", "virt", "-cpu", "cortex-a72", "-m", "2048",
               "-drive", "if=pflash,format=qcow2,readonly=on,file="
               + os.path.join(qemu_dir, "AA64_EFI.qcow2"),
               "-device", "virtio-gpu-pci", "-device", "qemu-xhci",
               "-device", "usb-kbd", "-device", "usb-tablet",
               "-drive", f"file=fat:rw:{esp},format=raw,if=virtio"]
    return cmd + ["-nic", "none", "-display", "none",
                  "-serial", "file:" + os.path.join(out, "serial.log"),
                  "-monitor", f"tcp:127.0.0.1:{port},server,nowait"]


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--arch", choices=("x64", "aa64"), default="x64")
    ap.add_argument("--stage", help="staging dir (default build/uefi-<arch>/stage)")
    ap.add_argument("--app", default="KeyInspector.efi")
    ap.add_argument("--run", action="append", default=[],
                    help="UEFI Shell line for startup.nsh (repeatable; default: --app)")
    ap.add_argument("--set", action="append", default=[], metavar="SECTION.KEY=VALUE",
                    help="override a prime.ini entry in the staged copy (repeatable)")
    ap.add_argument("--copy", action="append", default=[], metavar="FILE",
                    help="copy a file into EFI/PRIME of the ESP (repeatable)")
    ap.add_argument("--qemu-dir", default=os.path.join(ROOT, "qemu"))
    ap.add_argument("--work", default=os.path.join(ROOT, "build", "qemu-smoke"))
    ap.add_argument("--out", help="screenshots and serial log (default <work>/out-<arch>)")
    ap.add_argument("--port", type=int, default=45454)
    ap.add_argument("--steps", required=True)
    args = ap.parse_args()

    stage = args.stage or os.path.join(ROOT, "build", "uefi-" + args.arch, "stage")
    out = args.out or os.path.join(args.work, "out-" + args.arch)
    os.makedirs(out, exist_ok=True)
    esp = make_esp(args.work, args.arch, stage, args.run or [args.app], args.set,
                   args.copy)

    proc = subprocess.Popen(qemu_cmd(args.arch, args.qemu_dir, esp, out, args.port),
                            cwd=args.qemu_dir)
    try:
        mon = Monitor(args.port)
        for step in filter(None, (s.strip() for s in args.steps.split(";"))):
            kind, _, arg = step.partition(":")
            if kind == "wait":
                time.sleep(float(arg))
            elif kind == "key":
                mon.cmd("sendkey " + arg)
                time.sleep(0.4)
            elif kind == "type":
                for ch in arg:
                    mon.cmd("sendkey " + ("spc" if ch == " " else ch))
                    time.sleep(0.25)
            elif kind == "shot":
                ppm = os.path.join(out, arg + ".ppm")
                mon.cmd("screendump " + ppm.replace("\\", "/"))
                time.sleep(0.5)
                try:
                    from PIL import Image
                    Image.open(ppm).save(os.path.join(out, arg + ".png"))
                except ImportError:
                    pass
                print("screenshot:", ppm)
            else:
                raise SystemExit(f"unknown step '{step}'")
        mon.cmd("quit")
        proc.wait(15)
    finally:
        if proc.poll() is None:
            proc.kill()
    print("serial log:", os.path.join(out, "serial.log"))


if __name__ == "__main__":
    sys.exit(main())
