#!/usr/bin/env python3
"""The sftp:// package in a real pane, against the stand-in server of tests/vfs_fakes.py.

VU1 Ctrl+G opens sftp://ok/home/me;  Enter goes into a folder, ".." back;  F3 shows the content of a file (it used to hand the provider a wrong address)
VU2 a file that cannot be read and a folder that does not answer say so; the pane stays where it was, and what ssh prints never reaches the screen
VU3 above the root ".." leads back to the folder the pane came from
"""

import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_pty import PtySession  # noqa: E402
from test_vfs_packages import DUOP, Box, build_vfs_pkgs, put  # noqa: E402

DOWN, HOME, ENTER, ESC, F3, GOTO = b"\x1b[B", b"\x1b[H", b"\r", b"\x1b", b"\x1bOR", b"\x07"


class Ui:
    def __init__(self, b: Box) -> None:
        self.dir = b.t / "local"
        put(self.dir / "at_home.txt", b"local")
        env = {k: v for k, v in b.env.items() if k != "LC_ALL"}
        self.s = PtySession(DUOP, ["--lang", "en", str(self.dir), str(self.dir)], cols=120, rows=35, extra_env=env)
        self.wait("at_home.txt")

    def wait(self, text: str, gone: str = "", timeout: float = 12) -> None:
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            self.s.drain(0.08)
            screen = self.s.vt.full_text()
            if text in screen and not (gone and gone in screen):
                return
        raise AssertionError(f"timed out waiting for {text!r} (gone: {gone!r}):\n{self.s.vt.full_text()}")

    def keys(self, *keys: bytes) -> None:
        for k in keys:
            os.write(self.s.master, k)
            self.s.drain(0.1)

    def goto(self, uri: str) -> None:
        self.keys(GOTO)
        self.wait("Go To Directory")
        self.keys(b"\x7f" * 200, uri.encode(), ENTER)


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="duop_vu_") as d:
        b = Box(Path(d).resolve())
        subprocess.run([DUOP, "pkg", "install", str(build_vfs_pkgs.build("duop-vfs-sftp", b.t / "dist"))], env=b.env, check=True, capture_output=True)
        put(b.root / "home/me/deep/inner.txt", b"INNER CONTENT\n")
        put(b.root / "home/me/hello.txt", b"HELLO FROM THE SERVER\n")
        put(b.root / "home/me/locked.txt", b"secret")
        (b.root / "home/me/locked.txt").chmod(0)
        ui = Ui(b)
        ui.goto("sftp://ok/home/me")
        ui.wait("hello.txt")
        ui.keys(HOME, DOWN, ENTER)
        ui.wait("inner.txt", "hello.txt")
        ui.keys(HOME, ENTER)
        ui.wait("hello.txt", "inner.txt")
        ui.keys(HOME, DOWN, DOWN, F3)
        ui.wait("HELLO FROM THE SERVER")
        ui.keys(ESC)
        ui.wait("locked.txt", "HELLO FROM THE SERVER")
        print("[PASS] VU1. a folder of the server, a folder in it and back, a file in the viewer")
        if os.geteuid():
            ui.keys(DOWN, F3)
            ui.wait("The provider gave no answer")
        (b.bin / "ssh").rename(b.bin / "ssh_")
        (b.bin / "ssh").write_text("#!/bin/sh\necho NOISE FROM SSH >&2\nexit 255\n")
        (b.bin / "ssh").chmod(0o755)
        ui.keys(HOME, ENTER)
        ui.wait("The provider gave no answer")
        assert "hello.txt" in ui.s.vt.full_text() and "NOISE" not in ui.s.vt.full_text(), ui.s.vt.full_text()
        (b.bin / "ssh_").rename(b.bin / "ssh")
        print("[PASS] VU2. a failure is said and the pane stays")
        for gone in ("hello.txt", ""):                                 # /home/me -> /home -> /
            ui.keys(HOME, ENTER)
            ui.wait("sftp://ok", gone)
            ui.s.drain(0.6)
        for _ in range(3):                                             # / -> the hosts -> the folder of before
            ui.keys(HOME, ENTER)
            ui.s.drain(0.8)
            if "sftp://" not in ui.s.vt.full_text():
                break
        assert "sftp://" not in ui.s.vt.full_text() and "at_home.txt" in ui.s.vt.full_text(), ui.s.vt.full_text()
        print("[PASS] VU3. above the root the pane is back in its folder")
        os.kill(ui.s.pid, 9)
        os.waitpid(ui.s.pid, 0)
    print("ALL VFS UI TESTS PASSED.")


if __name__ == "__main__":
    main()
