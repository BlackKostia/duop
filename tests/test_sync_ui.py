#!/usr/bin/env python3
"""Alt+Y, the folders of both panes made alike (src/app/app_sync.c, src/ui/sync_dialog.c) through a pty; the engine is in tests/test_sync.py.

YU1 the window: rows, numbers, the direction of one row and of all; nothing happens before Enter and a yes; Esc changes nothing
YU2 it runs: copies, replaces, the trash; the panes follow; alike folders are said to be; by content
YU3 with a server on the other side: a login in the middle, what changed while the window was open
YU3b the line breaks in the middle: the next synchronisation goes on
YU5 once more while it runs in the background
YU4 what cannot be done is said; the palette; the mouse; Ukrainian; a small terminal
"""

import os
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_pty import PtySession  # noqa: E402
from test_sftp_login import ASK  # noqa: E402
from test_sftp_write_ui import Work  # noqa: E402
from test_vfs_packages import DUOP, Box, put  # noqa: E402
from test_vfs_ui import DOWN, ENTER, ESC, Ui  # noqa: E402

ALT_Y, LEFT, RIGHT, DEL, TITLE = b"\x1by", b"\x1b[D", b"\x1b[C", b"\x1b[3~", "Synchronise folders"
T = 1_600_000_000


def write(p: Path, text: str, at: int = T) -> None:
    put(p, text.encode())
    os.utime(p, (at, at))


class Two(Ui):
    def __init__(self, top: Path, name: str, lang: str = "en", cols: int = 120, rows: int = 35, fill=None) -> None:
        (top / name).mkdir()
        self.b = b = Box(top / name)
        self.l, self.r = b.t / "l", b.t / "r"
        self.l.mkdir(), self.r.mkdir()
        (fill or plant)(self.l, self.r)
        env = {k: v for k, v in b.env.items() if k != "LC_ALL"}
        self.s = PtySession(DUOP, ["--lang", lang, str(self.l), str(self.r)], cols=cols, rows=rows, extra_env=env)
        self.s.drain(0.3)

    def row(self, name: str) -> str:
        rows = [x for x in self.screen().splitlines() if x.startswith("│ │ ") and f" {name} " in x]
        assert rows, (name, self.screen())
        return rows[0]

    def end(self) -> None:
        os.kill(self.s.pid, 9)
        os.waitpid(self.s.pid, 0)


def plant(a: Path, b: Path) -> None:
    write(a / "a_left.txt", "left")
    write(b / "b_right.txt", "right")
    write(a / "c_newer.txt", "new", T + 100)
    write(b / "c_newer.txt", "older")
    write(a / "dir/one", "1")
    write(a / "dir/two", "22")
    write(a / "same.txt", "same")
    write(b / "same.txt", "same")


def test_window(top: Path) -> None:
    ui = Two(top, "window")
    ui.keys(ALT_Y)
    ui.wait(TITLE)
    ui.wait("To copy: 6 (")
    assert "of them replacing: 1" in ui.screen() and "Alike: 1" in ui.screen() and "files: 2" in ui.row("dir/") and "the newer one wins" in ui.screen(), ui.screen()
    assert "─▶" in ui.row("a_left.txt") and "◀─" in ui.row("b_right.txt") and "─▶" in ui.row("c_newer.txt"), ui.screen()
    ui.keys(LEFT)                                                          # a_left.txt is not on the right
    ui.wait("Not possible for this row")
    ui.keys(DEL)
    ui.wait("To delete: 1")
    ui.keys(DOWN, DOWN, LEFT)
    assert "✕" in ui.row("a_left.txt") and "◀─" in ui.row("c_newer.txt"), ui.screen()
    ui.keys(b" ")
    assert "·" in ui.row("c_newer.txt"), ui.screen()
    ui.keys(b"m", b"m")
    ui.wait("delete there what is not on the left")
    assert "✕" in ui.row("b_right.txt") and "─▶" in ui.row("a_left.txt"), ui.screen()
    ui.keys(ENTER)
    ui.wait("Enter: do it")
    ui.keys(b"x")
    ui.wait(TITLE, "Enter: do it")
    ui.keys(ESC)
    ui.wait("a_left.txt", TITLE)
    assert sorted(x.name for x in ui.r.iterdir()) == ["b_right.txt", "c_newer.txt", "same.txt"] and (ui.r / "c_newer.txt").read_text() == "older"
    ui.end()
    print("[PASS] YU1. the window shows and changes what is going to be done, nothing is done without a yes")


def test_run(top: Path) -> None:
    ui = Two(top, "run")
    ui.keys(ALT_Y)
    ui.wait("To copy: 6 (")
    ui.keys(b"m", b"m", ENTER)
    ui.wait("goes to the trash")
    ui.keys(ENTER)
    ui.wait("Synchronised. Copied: 5, deleted: 1", TITLE)
    assert {str(x.relative_to(ui.r)) for x in ui.r.rglob("*")} == {str(x.relative_to(ui.l)) for x in ui.l.rglob("*")} and (ui.r / "c_newer.txt").read_text() == "new"
    assert (ui.b.t / "home/.local/share/Trash/files/b_right.txt").read_text() == "right"
    assert ui.screen().count("a_left.txt") == 2 and "b_right.txt" not in ui.screen(), ui.screen()
    ui.keys(ALT_Y)
    ui.wait("The folders are alike. Compared: 5")
    write(ui.r / "same.txt", "SAME")
    write(ui.r / "a_left.txt", "left", T + 500)
    ui.keys(ALT_Y)
    ui.wait(TITLE)
    assert "a_left.txt" in ui.screen(), ui.screen()
    ui.keys(b"c")
    ui.wait("compared by content")
    assert "·" in ui.row("same.txt") and "To copy" not in ui.screen(), ui.screen()
    ui.keys(ENTER)
    ui.wait("Nothing is chosen")
    ui.keys(LEFT, ENTER, ENTER)
    ui.wait("Synchronised. Copied: 1")
    assert (ui.l / "same.txt").read_text() == "SAME"
    ui.end()
    print("[PASS] YU2. it does what the window said; alike folders are said to be; by content")


def test_server(top: Path) -> None:
    ui = Work(top, "server")
    ui.wait("hello.txt")
    ui.goto("sftp://me@pass/home/me")
    ui.wait(ASK)
    ui.keys(ENTER)
    ui.wait("password:")
    ui.keys(b"sesame\n")
    ui.wait("me@pass", ASK)
    (ui.b.t / "connected-pass").unlink()
    ui.keys(ALT_Y)
    ui.wait(ASK)
    ui.keys(ENTER)
    ui.wait("password:")
    ui.keys(b"sesame\n")
    ui.wait(TITLE)
    ui.wait("To copy: 4 (")
    write(ui.there / "at_home.txt", "somebody else's")
    (ui.b.t / "connected-pass").unlink()
    ui.keys(ENTER)
    ui.wait(ASK)
    ui.keys(ENTER)
    ui.wait("password:")
    ui.keys(b"sesame\n")
    ui.wait("Copied: 3, changed meanwhile, left alone: 1", ASK)
    assert (ui.dir / "deep/inner.txt").exists() and (ui.dir / "hello.txt").exists() and (ui.there / "at_home.txt").read_text() == "somebody else's"
    ui.end()
    print("[PASS] YU3. with a server: a login before each step, somebody else's work is left alone")


def test_broken(top: Path) -> None:
    cut = top / "cut"
    ui = Work(top, "broken", FAKE_CUT=str(cut))
    ui.wait("hello.txt")
    write(ui.dir / "large.bin", "0123456789abcdef" * 200_000)
    cut.write_text("2000000")
    ui.keys(ALT_Y)
    ui.wait(TITLE)
    ui.keys(ENTER)
    ui.wait("repeat to go on from there", TITLE)
    assert not (ui.there / "large.bin").exists() and len(list(ui.there.glob(".duop-ovw*"))) == 1, ui.screen()
    ui.keys(ALT_Y)
    ui.wait(TITLE)
    assert "duop-ovw" not in ui.screen(), ui.screen()
    ui.keys(ENTER)
    ui.wait("Synchronised", TITLE)
    assert (ui.there / "large.bin").read_bytes() == (ui.dir / "large.bin").read_bytes() and not list(ui.there.glob(".duop-ovw*"))
    ui.end()
    print("[PASS] YU3b. a broken line: said, and the next time goes on")



def test_refused(top: Path) -> None:
    def fill(a: Path, b: Path) -> None:
        for p in (a / "no/x", a / "yes1", a / "zz2", b / "no/old"):
            write(p, "1")
        (a / "no/link").symlink_to("x")
        (b / "no").chmod(0o555)

    ui = Two(top, "refused", fill=fill)
    ui.keys(ALT_Y)
    ui.wait(TITLE)
    ui.keys(ENTER)
    ui.wait("Synchronised. Copied: 3, failed: 2", TITLE)
    assert (ui.r / "yes1").exists() and (ui.r / "zz2").exists() and "Permission denied" in ui.screen(), ui.screen()
    (ui.r / "no").chmod(0o755)
    ui.end()
    print("[PASS] YU6. a link that cannot be made is one failure, the rest is copied")


def test_hidden(top: Path) -> None:
    ui = Work(top, "hidden", "crawls")
    ui.wait("hello.txt")
    write(ui.dir / "large.bin", "0123456789abcdef" * 150_000)
    ui.keys(ALT_Y)
    ui.wait(TITLE)
    ui.keys(ENTER)
    ui.wait("Synchronise folders", "Space skip")
    ui.keys(b"b", ALT_Y)                                                   # in the background, and once more
    ui.wait("")
    ui.wait("Synchronised. Copied: 5", TITLE)
    assert (ui.there / "large.bin").read_bytes() == (ui.dir / "large.bin").read_bytes()
    ui.keys(ALT_Y)
    ui.wait("The folders are alike")
    ui.end()
    print("[PASS] YU5. Alt+Y while a synchronisation runs in the background changes nothing")


def test_rest(top: Path) -> None:
    ui = Two(top, "rest")
    ui.keys(b"\x0b", b"Synchronise", ENTER)
    ui.wait(TITLE)
    line = next(i for i, x in enumerate(ui.screen().splitlines()) if " b_right.txt " in x and "◀─" in x)
    col = ui.screen().splitlines()[line].index("◀─")
    ui.keys(f"\x1b[<0;{col + 1};{line + 1}M".encode(), f"\x1b[<0;{col + 1};{line + 1}m".encode())
    ui.wait("To delete: 1")
    ui.keys(ESC)
    ui.wait("a_left.txt", TITLE)
    ui.keys(DOWN, b"\x1bx", b"\x1bz", ALT_Y)
    ui.wait("Both panes have to show a folder")
    ui.end()
    ui = Two(top, "same", fill=lambda a, b: write(a / "x", "x"))
    ui.keys(b"\x07", b"\x7f" * 200, str(ui.r).encode(), ENTER, ALT_Y)
    ui.wait("same")
    ui.end()
    ui = Two(top, "uk", "uk", 80, 24)
    ui.keys(ALT_Y)
    ui.wait("Синхронізація тек")
    ui.wait("Скопіювати: 6 (")
    assert " Почати " in ui.screen() and "◀─" in ui.row("b_right.txt"), ui.screen()
    ui.end()
    print("[PASS] YU4. palette, mouse, refusals, Ukrainian on 80x24")


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="yu_") as d:
        for test in (test_window, test_run, test_server, test_broken, test_hidden, test_refused, test_rest):
            if len(sys.argv) < 2 or test.__name__ in sys.argv[1:]:
                test(Path(d).resolve())
    print("ALL SYNC UI TESTS PASSED.")


if __name__ == "__main__":
    main()
