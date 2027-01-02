#!/usr/bin/env python3
"""F5, F6, F7, F8, new files, names and rights in the pane of a server (src/app/app_remote.c), against the stand-in of tests/vfs_fakes.py.

SU1 F5 there and back, several marked entries, a conflict asked about; the pane of the server shows the change by itself
SU2 F6, F7, Ctrl+N, F2, Alt+A, F8 and Delete; the cursor goes to the new name and stays when an entry goes
SU3 a password in the middle: the job waits for the login and then runs; "No" says why and drops it; what waited behind it runs too
SU4 what cannot be done is said: links, many names at once, the list of servers, a provider for reading only, a server that refuses
SU6 in the viewer a file of a server is a copy, which the byte editor does not change
SU5 a tab (with its filter) and a bookmark of a folder of a server lead back to it, Backspace goes up; the search of files and contents is refused there and the pane stays
SU7 the key of the hidden files works there too, and a command that has no meaning on a server says so
"""

import os
import re
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_sftp_login import ASK, TAB, Case  # noqa: E402
from test_vfs_packages import put  # noqa: E402
from test_vfs_ui import DOWN, ENTER, HOME  # noqa: E402

F2, F5, F6, F7, F8 = b"\x1bOQ", b"\x1b[15~", b"\x1b[17~", b"\x1b[18~", b"\x1b[19~"
DELETE, INSERT, CTRL_N, WIPE = b"\x1b[3~", b"\x1b[2~", b"\x0e", b"\x7f" * 200


class Work(Case):
    def __init__(self, top: Path, name: str, host: str = "ok", folder: str = "/home/me", **env: str) -> None:
        super().__init__(top, name, **env)
        self.there = self.b.root / "home/me"
        self.goto(f"sftp://{host}{folder}")

    def until(self, what, note: str) -> None:
        end = time.monotonic() + 12
        while not what():
            assert time.monotonic() < end, f"{note}\n{self.screen()}\n{list(self.b.root.rglob('*'))}"
            self.s.drain(0.05)

    def dialog(self, key: bytes, title: str, text: str | None = None) -> None:
        self.keys(key)
        self.wait(title)
        if text is not None:
            self.keys(WIPE, text.encode())
        self.keys(ENTER)

    def names(self, side: int = 0) -> list[str]:
        """the entries of the left or the right pane from the top down, ".." first"""
        rows = [line.replace("││", "│").split("│") for line in self.screen().splitlines() if line.startswith("│")]
        cells = [r[1 + side] for r in rows if len(r) > 2 + side]
        return [m.group(1) for c in cells if (m := re.match(r"  \S (.+?)  ", c))]

    def on(self, name: str, side: int = 0) -> None:
        self.wait(name)
        names = self.names(side)
        assert name in names, (name, names)
        self.keys(HOME, *[DOWN] * names.index(name))


def test_copy(top: Path) -> None:
    ui = Work(top, "copy")
    ui.wait("hello.txt")
    ui.on("hello.txt")
    ui.dialog(F5, "Copy")
    ui.until(lambda: (ui.dir / "hello.txt").exists(), "F5 from the server")
    ui.wait("successfully")
    ui.on("deep")
    ui.keys(INSERT)
    ui.keys(INSERT)
    ui.dialog(F5, "Copy")
    ui.wait("Skip")
    ui.keys(b"s")
    ui.until(lambda: (ui.dir / "deep/inner.txt").exists(), "two marked entries")
    ui.wait("successfully", "Skip")
    put(ui.dir / "up.txt", b"UP")
    ui.keys(TAB, b"\x12")
    ui.wait("up.txt")
    ui.on("up.txt", 1)
    ui.dialog(F5, "Copy")
    ui.until(lambda: (ui.there / "up.txt").exists() and "up.txt" in ui.names(), "F5 to the server, seen in its pane")
    assert (ui.there / "up.txt").read_bytes() == b"UP"
    ui.end()
    print("[PASS] SU1. F5 there and back, the pane follows")


def test_changes(top: Path) -> None:
    ui = Work(top, "change")
    ui.wait("hello.txt")
    ui.dialog(F7, "Directory", "new folder")
    ui.until(lambda: (ui.there / "new folder").is_dir() and "new folder" in ui.names(), "F7")
    ui.dialog(CTRL_N, "File", "empty.txt")
    ui.until(lambda: (ui.there / "empty.txt").exists() and "empty.txt" in ui.names(), "Ctrl+N")
    ui.dialog(F2, "Rename", "named.txt")
    ui.until(lambda: (ui.there / "named.txt").exists() and "named.txt" in ui.names(), "F2")
    ui.keys(b"\x1ba")
    ui.wait("Octal")
    assert "0644" in ui.screen(), ui.screen()
    ui.keys(b"3", ENTER)
    ui.until(lambda: (ui.there / "named.txt").stat().st_mode & 0o777 == 0o744, "Alt+A")
    ui.dialog(F6, "Move", "moved.txt")
    ui.until(lambda: (ui.there / "moved.txt").exists() and "named.txt" not in ui.names(), "F6 to a name")
    ui.on("hello.txt")
    ui.dialog(F6, "Move")
    ui.until(lambda: (ui.dir / "hello.txt").exists() and not (ui.there / "hello.txt").exists() and "hello.txt" not in ui.names(), "F6 to this computer")
    for key, name in ((F8, "new folder"), (DELETE, "moved.txt"), (F8, "deep")):
        ui.on(name)
        ui.dialog(key, "Delete")
        ui.until(lambda name=name: not (ui.there / name).exists() and name not in ui.names(), name)
    ui.end()
    print("[PASS] SU2. F6, F7, F8, Delete, Ctrl+N, F2, Alt+A")


def test_login(top: Path) -> None:
    ui = Case(top, "login")
    ui.b.log.unlink(missing_ok=True)
    ui.keys(DOWN)
    ui.keys(F5)
    ui.wait("Copy")
    ui.keys(WIPE, b"sftp://me@pass/home/me", ENTER)
    ui.wait(ASK)
    ui.keys(TAB, ENTER)
    ui.wait("Permission denied", ASK)
    assert not (ui.b.root / "home/me/at_home.txt").exists() and not ui.logins()
    ui.keys(F5)
    ui.wait("Copy")
    ui.keys(WIPE, b"sftp://me@pass/home/me", ENTER)
    ui.wait(ASK)
    ui.keys(ENTER)
    ui.wait("me@pass's password:")
    ui.keys(b"sesame\n")
    end = time.monotonic() + 10
    while not (ui.b.root / "home/me/at_home.txt").exists():
        assert time.monotonic() < end, ui.screen()
        ui.s.drain(0.1)
    logins = [c for c in ui.logins() if len(c) > 1]
    assert len(logins) == 1, logins
    ui.wait("at_home.txt", ASK)
    ui.end()
    put(top / "conf/duop/duoprc", b"parallel_jobs = 1\n")                # one after the other; several at once: tests/test_parallel_ui.py
    ui = Case(top, "queue", XDG_CONFIG_HOME=str(top / "conf"))
    (ui.dir / "at_home.txt").write_bytes(b"b" * 900_000)
    ui.keys(DOWN)
    for host, name in (("crawls", "first"), ("pass", "second"), ("ok", "third")):
        ui.keys(F5)
        ui.wait("Copy")
        ui.keys(WIPE, f"sftp://me@{host}/home/me/{name}".encode(), ENTER)
        if host == "crawls":
            ui.wait("Pause")
            ui.keys(b"b")                                               # the progress goes to the background
    ui.wait(ASK)
    there = ui.b.root / "home/me"
    ui.s.drain(0.5)
    assert (there / "first").exists() and not (there / "third").exists()
    ui.keys(TAB, ENTER)
    ui.wait("successfully", ASK)
    assert (there / "third").stat().st_size == 900_000 and not (there / "second").exists()
    ui.end()
    print("[PASS] SU3. a job waits for the login")


def test_refused(top: Path) -> None:
    ui = Work(top, "refused", "readonly")
    ui.wait("hello.txt")
    ui.on("hello.txt")
    for key in (b"\x1bs", b"\x1bh", b"\x1bb"):
        ui.keys(key)
        ui.wait("not on a server")
        ui.keys(DOWN)
    ui.on("hello.txt")
    ui.dialog(F8, "Delete")
    ui.wait("Permission denied")
    ui.dialog(F7, "Directory", "x")
    ui.wait("Permission denied")
    assert (ui.there / "hello.txt").exists()
    ui.goto("sftp://")
    ui.wait("sftp://", "hello.txt")
    ui.dialog(F7, "Directory", "x")
    ui.wait("reading only")
    ui.end()
    print("[PASS] SU4. what cannot be done is said")


def test_places(top: Path) -> None:
    ui = Work(top, "places")
    ui.wait("hello.txt")
    for key in (b"\x06", b"\x1bp"):
        ui.keys(key)
        ui.wait("The search works in the folders")
        assert "hello.txt" in ui.names(), ui.screen()
    ui.on("deep")
    ui.keys(ENTER)
    ui.until(lambda: "inner.txt" in ui.names(), "a folder of the server")
    ui.keys(b"\x7f")
    ui.until(lambda: "hello.txt" in ui.names(), "Backspace goes up on a server too")
    ui.keys(b"\x04", b"a", b"\x1b")                                    # Ctrl+D, a: the folder is a bookmark now
    ui.until(lambda: "File Bookmarks" not in ui.screen() and "hello.txt" in ui.names(), "the window of the bookmarks is closed")
    (ui.dir / "near.txt").write_bytes(b"1")
    ui.keys(b"/", b"hello", ENTER)
    ui.until(lambda: "filter:hello" in ui.screen() and "deep" not in ui.names(), "a filter on the server")
    ui.keys(b"\x14")
    ui.goto(str(ui.dir))
    ui.until(lambda: "near.txt" in ui.names() and "hello.txt" not in ui.names(), "a second tab on this computer")
    ui.keys(b"\x1b[6;5~")
    ui.until(lambda: "hello.txt" in ui.names() and "near.txt" not in ui.names(), "the tab of the server")
    ui.until(lambda: "filter:hello" in ui.screen() and "deep" not in ui.names(), "its filter is there again")
    ui.keys(b"\x1b[6;5~")
    ui.until(lambda: "near.txt" in ui.names(), "the tab of this computer")
    assert "filter:" not in ui.screen(), ui.screen()
    ui.keys(b"\x04", ENTER)
    ui.until(lambda: "hello.txt" in ui.names(), "the bookmark of the server")
    ui.end()
    print("[PASS] SU5. a tab and a bookmark of a server, no search in it")


def test_viewer(top: Path) -> None:
    ui = Work(top, "viewer")
    there = (ui.there / "hello.txt").read_bytes()
    ui.on("hello.txt")
    ui.keys(b"\x1bOR")
    ui.wait("Text/Hex")
    ui.keys(b"h", b"e")
    ui.wait("Only a copy of the file")
    ui.keys(b"f", b"\x13", b"\x1b", b"\x1b")
    ui.until(lambda: "Text/Hex" not in ui.screen(), "the viewer is closed without a question")
    assert (ui.there / "hello.txt").read_bytes() == there
    ui.end()
    print("[PASS] SU6. the byte editor says that a file of a server is only a copy in the viewer")


def test_hidden(top: Path) -> None:
    ui = Work(top, "hidden")
    put(ui.there / ".secret", b"1")
    put(ui.there / "deep/.inside", b"1")
    ui.keys(b"\x12")
    ui.wait("hello.txt")
    if "Dot:ON" not in ui.screen():
        ui.keys(b".")
    ui.until(lambda: "Dot:ON" in ui.screen() and ".secret" in ui.names(), "shown in the folder")
    ui.keys(b".")
    ui.until(lambda: ".secret" not in ui.names() and "hello.txt" in ui.names(), "hidden in the folder")
    ui.on("deep")
    ui.keys(ENTER)
    ui.until(lambda: "inner.txt" in ui.names(), "a folder of the server")
    assert ".inside" not in ui.names(), ui.screen()
    ui.keys(b".")
    ui.until(lambda: ".inside" in ui.names(), "shown in the folder")
    for key in (b"\x1bs", b"\x1bh", b"\x1bb", b"\x1bd"):
        ui.on("inner.txt")
        ui.until(lambda: "not on a server" not in ui.screen(), "the next key takes the message away")
        ui.keys(key)
        ui.wait("not on a server")
    ui.end()
    print("[PASS] SU7. hidden files on a server, and what does not work there")


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="su_") as d:
        for test in (test_copy, test_changes, test_login, test_refused, test_places, test_viewer, test_hidden):
            if len(sys.argv) < 2 or test.__name__ in sys.argv[1:]:
                test(Path(d).resolve())
    print("ALL SFTP WRITE UI TESTS PASSED.")


if __name__ == "__main__":
    main()
