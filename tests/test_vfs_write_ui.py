#!/usr/bin/env python3
"""The commands of a pane whose provider package can change things (src/app/app_remote.c, app_vfs.c), against tests/vfs_box.py.

WU1 F5 there and back, F6, F7, Ctrl+N, F2, F8, F4: the pane shows the change by itself
WU2 a package without `caps` is for reading only, but files are copied out of it; one with a part of them does that part
WU3 what cannot be done is said: the words of the provider, rights, links, a server of sftp:// in the other pane
WU4 a slow copy goes to the background, the pane goes on; a copy is cancelled
"""

import os
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import vfs_box  # noqa: E402
from test_sftp_login import TAB, Case  # noqa: E402
from test_sftp_write_ui import CTRL_N, F2, F5, F6, F7, F8, WIPE, Work  # noqa: E402
from test_vfs_packages import put  # noqa: E402
from test_vfs_ui import ENTER, ESC, F3  # noqa: E402

F4 = b"\x1bOS"


class Pane(Work):
    def __init__(self, top: Path, name: str, uri: str = "box://ok", caps: str = vfs_box.CAPS, **env: str) -> None:
        Case.__init__(self, top, name, **env)
        vfs_box.install(self.b.pk, caps=caps)
        self.there = self.b.root / "home/me"
        self.goto(uri)
        self.wait("hello.txt")


def test_changes(top: Path) -> None:
    ui = Pane(top, "change", EDITOR=str(top / "ed"))
    (top / "ed").write_text('#!/bin/sh\nprintf edited > "$1"\n')
    (top / "ed").chmod(0o755)
    ui.on("hello.txt")
    ui.dialog(F5, "Copy")
    ui.until(lambda: (ui.dir / "hello.txt").exists(), "F5 from the provider")
    ui.wait("successfully")
    ui.dialog(F7, "Directory", "new 50% folder")
    ui.until(lambda: (ui.there / "new 50% folder").is_dir() and any(n.startswith("new 50") for n in ui.names()), "F7")
    ui.dialog(CTRL_N, "File", "empty.txt")
    ui.until(lambda: (ui.there / "empty.txt").exists() and "empty.txt" in ui.names(), "Ctrl+N")
    ui.dialog(F2, "Rename", "named.txt")
    ui.until(lambda: (ui.there / "named.txt").exists() and "named.txt" in ui.names() and "empty.txt" not in ui.names(), "F2")
    ui.on("hello.txt")
    ui.keys(F4)
    ui.until(lambda: (ui.there / "hello.txt").read_bytes() == b"edited", "F4")
    put(ui.dir / "up.txt", b"UP")
    ui.keys(TAB, b"\x12")
    ui.wait("up.txt")
    ui.on("up.txt", 1)
    ui.dialog(F6, "Move")
    ui.until(lambda: (ui.there / "up.txt").exists() and "up.txt" in ui.names() and not (ui.dir / "up.txt").exists(), "F6 to the provider")
    ui.keys(TAB)
    for name in ("deep", "named.txt"):
        ui.on(name)
        ui.dialog(F8, "Delete")
        ui.until(lambda name=name: not (ui.there / name).exists() and name not in ui.names(), name)
    ui.end()
    print("[PASS] WU1. the commands change what the provider has")


def test_caps(top: Path) -> None:
    ui = Pane(top, "old", caps="")
    ui.on("hello.txt")
    ui.dialog(F7, "Directory", "x")
    ui.wait("reading only")
    for key in (F8, F4, F6):
        ui.keys(TAB, TAB, ESC)
        ui.on("hello.txt")
        ui.keys(key)
        if key == F6:
            ui.wait("Move")
            ui.keys(ENTER)
        ui.wait("reading only")
    ui.dialog(F5, "Copy")
    ui.until(lambda: (ui.dir / "hello.txt").exists(), "F5 out of a package for reading")
    assert not (ui.there / "x").exists() and (ui.there / "hello.txt").exists()
    ui.end()
    ui = Pane(top, "part", caps="caps=mkdir ,  write\n")
    ui.dialog(F7, "Directory", "made")
    ui.until(lambda: (ui.there / "made").is_dir(), "mkdir is allowed")
    ui.on("hello.txt")
    ui.keys(F8)
    ui.wait("reading only")
    ui.end()
    print("[PASS] WU2. the manifest says what is possible")


def test_refused(top: Path) -> None:
    ui = Pane(top, "refused", "box://keeps")
    ui.on("hello.txt")
    ui.dialog(F8, "Delete")
    ui.wait("the lid is closed")
    for key, why in ((b"\x1ba", "reading only"), (b"\x1bs", "not on a server"), (b"\x1bb", "not on a server")):
        ui.keys(key)
        ui.wait(why)
        ui.dialog(F8, "Delete")
        ui.wait("the lid is closed")
    ui.dialog(F5, "Copy", "sftp://ok/home/me/x")
    ui.wait("copy to this computer first")
    assert (ui.there / "hello.txt").exists() and not (ui.there / "x").exists()
    ui.end()
    print("[PASS] WU3. what cannot be done is said")


def test_slow(top: Path) -> None:
    ui = Pane(top, "slow", "box://crawls")
    put(ui.there / "large", os.urandom(6_000_000))
    ui.keys(b"\x12")
    ui.on("large")
    ui.dialog(F5, "Copy")
    ui.wait("Pause")
    ui.keys(b"b")
    ui.on("hello.txt")
    ui.keys(F3)
    ui.wait("HELLO")
    ui.keys(ESC)
    ui.until(lambda: (ui.dir / "large").exists() and (ui.dir / "large").read_bytes() == (ui.there / "large").read_bytes(), "the copy in the background")
    ui.on("large")
    ui.dialog(F5, "Copy", str(ui.dir / "again"))
    ui.wait("Pause")
    ui.keys(b"c")
    ui.wait("Operation canceled", "Pause")
    assert not (ui.dir / "again").exists() and not list(ui.dir.glob(".duop*"))
    ui.end()
    print("[PASS] WU4. slow copies")


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="wu_") as d:
        for test in (test_changes, test_caps, test_refused, test_slow):
            if len(sys.argv) < 2 or test.__name__ in sys.argv[1:]:
                test(Path(d).resolve())
    print("ALL VFS WRITE UI TESTS PASSED.")


if __name__ == "__main__":
    main()
