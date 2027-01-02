#!/usr/bin/env python3
"""Panes that keep up with their folder, and windows that fit, in the real interface.

PU1 a folder that is deleted and made again is watched again; changes are seen before the first key
PU2 what came while something was marked is shown when the last mark is gone, and not before
PU3 Disk Usage: every tab has its own sizes, and the order from before comes back, in each tab its own
PU4 the cursor stays on its entry when the order changes or hidden files come and go
PU5 a new name that would be too long is refused by Alt+B, whole, and the others are renamed
PU6 Ctrl+F finds an emoji; the end of a long text is on show in every field
PU7 bookmarks stay inside a small window, the cursor on show, and a click beside the window opens nothing
PU8 Alt+P: names with wide letters are whole, in a small window too
PU9 Alt+A shows setuid, setgid and sticky, keeps them, and sets them with u, g and t; o goes to uid:gid, with a cursor
PU10 CR LF pasted into the editor is one line end, also when it is cut between two reads; LF LF is two
"""

import os
import shutil
import tempfile

from fs_reliability_support import KEY_DOWN, KEY_ESC, wait_for_text
from test_bg_tasks import wait_until
from test_list_changes_ui import BULK, has, keys, rows, until
from test_undo_ui import Duop, write

KEY_UP = b"\x1b[A"
USAGE, SORT, REVERSE, HIDDEN, HOME, END, INS = b"\x1bd", b"\x13", b"\x1br", b".", b"\x1b[H", b"\x1b[F", b"\x1b[2~"
NEW_TAB, NEXT_TAB, FIND, FUZZY, BOOKMARKS, CHMOD, F4 = b"\x14", b"\x1b[6;5~", b"\x06", b"\x1bp", b"\x04", b"\x1ba", b"\x1bOS"


def under(d: Duop) -> str:
    return d.s.vt.row_text(d.s.vt.rows - 2).split("│")[0].strip()


def size(d: Duop, name: str) -> str:
    return next((" ".join(r.split()[2:4]) for r in rows(d) if f" {name} " in r), "")


def test_again(tmp: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/old")
        write(f"{d.r}/first")
        until(d, lambda: "first" in d.s.vt.full_text() and has(d, "old"), "changes before the first key")
        for i in range(2):
            shutil.rmtree(d.l)
            d.s.drain(0.6)
            write(f"{d.l}/fresh{i}")
            until(d, lambda: has(d, f"fresh{i}"), "the folder made again")
            write(f"{d.l}/later{i}")
            until(d, lambda: has(d, f"later{i}"), "the new folder is watched")
        os.rename(d.l, f"{tmp}/moved")
        write(f"{d.l}/third")
        write(f"{tmp}/moved/elsewhere")
        until(d, lambda: has(d, "third") and not has(d, "later1"), "another folder in its place")
        write(f"{d.l}/fourth")
        until(d, lambda: has(d, "fourth") and not has(d, "elsewhere"), "its changes")
    print("[PASS] PU1. a folder made again")


def test_marks(tmp: str) -> None:
    with Duop(tmp) as d:
        for c in "abc":
            write(f"{d.l}/{c}")
        d.seen("c")
        keys(d, HOME + KEY_DOWN, INS)
        write(f"{d.l}/new")
        d.s.drain(1.0)
        assert not has(d, "new") and "✓" in d.s.vt.full_text(), d.s.vt.full_text()
        keys(d, HOME + KEY_DOWN, INS)
        until(d, lambda: has(d, "new"), "what came meanwhile")
    print("[PASS] PU2. changes while something is marked")


def test_usage(tmp: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/sub/q", "x" * 99999)
        write(f"{d.l}/other/q", "x" * 300000)
        d.seen("sub")

        def head() -> str:
            return d.s.vt.row_text(2)[:60]

        keys(d, SORT, REVERSE)
        order = head()
        keys(d, NEW_TAB, SORT)
        second = head()
        assert order != second
        keys(d, USAGE)
        until(d, lambda: size(d, "sub").endswith("K"), "the sizes")
        want, usage = size(d, "sub"), head()
        for _ in range(3):
            keys(d, NEXT_TAB, wait=0.3)
            assert size(d, "sub") == want and head() == usage, d.s.vt.full_text()
        keys(d, USAGE)
        until(d, lambda: head() == order, "the order of this tab")
        keys(d, NEXT_TAB)
        until(d, lambda: head() == second, "the order of the other tab")
        assert "DIR" in size(d, "sub"), d.s.vt.full_text()
    print("[PASS] PU3. Disk Usage, tabs and the order")


def test_cursor(tmp: str) -> None:
    with Duop(tmp) as d:
        for i, c in enumerate((".h1", ".h2", "a", "b", "c")):
            write(f"{d.l}/{c}", "x" * (9 - i))
        d.seen("c")
        if not has(d, ".h1"):
            keys(d, HIDDEN)
        keys(d, END, KEY_UP)
        until(d, lambda: under(d) == "b", "the cursor on b")
        for key in (HIDDEN, HIDDEN, REVERSE, SORT, REVERSE, SORT, SORT, SORT, b"\x1b[<0;40;3M\x1b[<0;40;3m"):
            was = d.s.vt.full_text()
            keys(d, key, wait=0.25)
            assert d.s.vt.full_text() != was and under(d) == "b", (key, d.s.vt.full_text())
        keys(d, b"\x1b[<0;6;3M\x1b[<0;6;3m", HOME, KEY_DOWN)
        until(d, lambda: under(d) == ".h1", "the cursor on a hidden file")
        keys(d, HIDDEN)
        until(d, lambda: under(d) == "a", "the next one on show")
    print("[PASS] PU4. the cursor stays on its entry")


def test_long_name(tmp: str) -> None:
    long = "ж" * 120 + ".tar.gz"
    with Duop(tmp) as d:
        write(f"{d.l}/{long}")
        write(f"{d.l}/a.txt")
        d.seen("a.txt")
        keys(d, b"*", BULK, b"{n}_archive_{name}.{ext}", b"\r")
        wait_until(lambda: sorted(os.listdir(d.l)) == ["1_archive_a.txt", long], "one new name", sess=d.s)
        wait_for_text(d.s, ": 1")
        keys(d, b"\x12", HOME, b"*", b"*", END, BULK, b"\t", b".tar.gz", b"\t", b".very_long_end.tar.gz", b"\r")
        d.s.drain(0.4)
        assert sorted(os.listdir(d.l)) == ["1_archive_a.txt", long], os.listdir(d.l)
    print("[PASS] PU5. names that are too long")


def test_fields(tmp: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/sub/😀smile")
        write(f"{d.l}/other")
        d.seen("sub")
        keys(d, FIND, "😀".encode(), b"\r")
        until(d, lambda: has(d, "sub/😀smile") and not has(d, "other"), "the emoji is found")
        keys(d, b"\x7f")
        until(d, lambda: has(d, "other"), "the folder")
        d.s.resize(80, 24)
        for key, much in ((FIND, 100), (FIND + b"\t", 100), (FUZZY, 100), (HOME + KEY_DOWN + BULK, 100), (b"z", 56)):
            keys(d, key, wait=0.3)
            keys(d, b"k" * much + b"END", wait=0.3)
            assert "kkkEND" in d.s.vt.full_text(), (key, d.s.vt.full_text())
            keys(d, KEY_ESC, wait=0.3)
    print("[PASS] PU6. what is typed can be seen")


def test_bookmarks(tmp: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/here")
        write(f"{d.home}/.local/share/duop/bookmarks", "".join(f"/short/places/{i:02}\n" for i in range(20)))
    with Duop(tmp) as d:
        d.seen("here")
        keys(d, BOOKMARKS)
        wait_for_text(d.s, "places/03")
        y = next(y for y in range(35) if "places/03" in d.s.vt.row_text(y))
        keys(d, f"\x1b[<0;3;{y + 1}M\x1b[<0;3;{y + 1}m".encode(), f"\x1b[<0;119;{y + 1}M\x1b[<0;119;{y + 1}m".encode())
        assert "places/03" in d.s.vt.row_text(y) and "Bookmarks" in d.s.vt.full_text(), d.s.vt.full_text()
        d.s.resize(44, 13)
        d.s.drain(0.3)
        for i in range(20):
            keys(d, KEY_DOWN if i else b"", wait=0.05)
            d.s.drain(0.1)
            shown = [y for y in range(13) if "places/" in d.s.vt.row_text(y)]
            assert shown and max(shown) < 9 and any(f"places/{i:02}" in d.s.vt.row_text(y) for y in shown), (i, d.s.vt.full_text())
            assert all(d.s.vt.row_text(y).rstrip()[-1] in "│┤" for y in shown), d.s.vt.full_text()
        keys(d, KEY_ESC)
    print("[PASS] PU7. bookmarks in a small window")


def test_wide(tmp: str) -> None:
    names = ["漢字テスト.txt", "😀smile.txt", "їжак.txt"]
    with Duop(tmp) as d:
        for n in names:
            write(f"{d.l}/{n}")
        for i in range(30):
            write(f"{d.l}/plain{i:02}")
        d.seen("plain00")
        keys(d, FUZZY)
        keys(d, b"txt", wait=0.3)
        assert all(n in d.s.vt.full_text() for n in names), d.s.vt.full_text()
        keys(d, KEY_ESC)
        d.s.resize(50, 14)
        keys(d, FUZZY, b"plain", wait=0.3)
        seen: set[str] = set()
        for _ in range(30):
            shown = [w for w in d.s.vt.full_text().split() if w[:5] == "plain" and w[5:]]
            assert len(shown) == 7, d.s.vt.full_text()
            seen |= set(shown)
            keys(d, KEY_DOWN, wait=0.06)
        assert len(seen) == 30, sorted(seen)
        keys(d, KEY_ESC)
    print("[PASS] PU8. wide letters and a small window in Alt+P")


def test_rights(tmp: str) -> None:
    with Duop(tmp) as d:
        os.chmod(write(f"{d.l}/a"), 0o4755)
        d.seen("a")
        keys(d, HOME + KEY_DOWN, CHMOD)
        wait_for_text(d.s, "4755")
        keys(d, b"2", b"\r")
        wait_until(lambda: os.stat(f"{d.l}/a").st_mode & 0o7777 == 0o4555, "only the bit that was changed", sess=d.s)
        keys(d, CHMOD, b"u", b"g", "е".encode())
        wait_for_text(d.s, "3555")
        keys(d, b"o", b"1", b"\x7f", b"\r")
        wait_until(lambda: os.stat(f"{d.l}/a").st_mode & 0o7777 == 0o3555, "setgid and sticky set, setuid gone", sess=d.s)
    print("[PASS] PU9. setuid in Alt+A")


def test_paste(tmp: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/a.txt", "")
        d.seen("a.txt")
        keys(d, HOME + KEY_DOWN, F4, wait=0.4)
        keys(d, b"\x1b[200~one\r\ntwo\r", b"\n\r\nfour\n\nsix\x1b[201~", b"\r", b"\n", b"end", b"\x1b[12~")
        want = "one\ntwo\n\nfour\n\nsix\n\nend"
        wait_until(lambda: open(f"{d.l}/a.txt").read().rstrip("\n") == want, "the line ends", sess=d.s)
        keys(d, KEY_ESC)
    print("[PASS] PU10. CR LF that was pasted")


def main() -> None:
    for test in (test_again, test_marks, test_usage, test_cursor, test_long_name, test_fields, test_bookmarks, test_wide, test_rights, test_paste):
        with tempfile.TemporaryDirectory(prefix="duop_upkeep_") as tmp:
            test(tmp)
    print("OK: panes and windows keep up")


if __name__ == "__main__":
    main()
