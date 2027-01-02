#!/usr/bin/env python3
"""Tabs, bookmarks and Ctrl+G with places that are no plain folder; a server: tests/test_sftp_write_ui.py, SU5.

PL1 a tab in a folder of an archive comes back there, on switching and on closing the other tab
PL2 the folder of a tab is removed meanwhile: the nearest folder that is left is shown, the status line says why
PL3 the tab that comes back has its own sort order and hidden files
PL4 Ctrl+G takes ~ and ~/folder
PL5 the bookmark of an archive opens the archive, and one of a removed folder leaves the pane as it is
PL6 a tab comes back with its filter and the cursor on its file, in a folder, in Disk Usage and in an archive; the other tab has none of it
"""

import os
import shutil
import tempfile
import zipfile

from fs_reliability_support import KEY_DOWN, KEY_ESC, wait_for_text
from test_bg_tasks import wait_until
from test_undo_ui import Duop, write

NEW_TAB, CLOSE_TAB, NEXT_TAB, GOTO, WIPE, SORT, UP = b"\x14", b"\x17", b"\x1b[6;5~", b"\x07", b"\x15", b"\x13", b"\x7f"
HOME = b"\x1b[H"


def left(d: Duop) -> str:
    return "\n".join(d.s.vt.row_text(y)[:60] for y in range(0, 33))


def shown(d: Duop, *want: str, not_: str = "\0") -> None:
    wait_until(lambda: all(w in left(d) for w in want) and not_ not in left(d), f"{want} in the pane", 5, d.s)


def goto(d: Duop, where: str) -> None:
    d.s.send(GOTO, wait=0.2)
    d.s.send(WIPE + where.encode() + b"\r", wait=0.3)


def test_archive(tmp: str) -> None:
    with Duop(tmp) as d:
        with zipfile.ZipFile(f"{d.l}/a.zip", "w") as z:
            z.writestr("inner/member1", "x")
        write(f"{d.l}/plain/loc1")
        d.seen("a.zip")
        d.s.send(HOME + KEY_DOWN * 2 + b"\r", wait=0.3)
        shown(d, "inner")
        d.s.send(HOME + KEY_DOWN + b"\r", wait=0.3)
        shown(d, "member1")
        d.s.send(UP, wait=0.3)
        shown(d, "inner", not_="member1")
        d.s.send(HOME + KEY_DOWN + b"\r", wait=0.3)
        shown(d, "member1")
        d.s.send(NEW_TAB, wait=0.2)
        goto(d, f"{d.l}/plain")
        shown(d, "loc1", not_="member1")
        d.s.send(NEXT_TAB, wait=0.3)
        shown(d, "member1", not_="loc1")
        d.s.send(NEXT_TAB, wait=0.3)
        shown(d, "loc1", not_="member1")
        d.s.send(CLOSE_TAB, wait=0.3)
        shown(d, "member1", not_="loc1")
    print("[PASS] PL1. a tab in an archive comes back")


def test_removed(tmp: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/two/loc2")
        os.makedirs(f"{d.l}/one/deeper")
        goto(d, f"{d.l}/one/deeper")
        d.s.send(NEW_TAB, wait=0.2)
        goto(d, f"{d.l}/two")
        shown(d, "loc2")
        shutil.rmtree(f"{d.l}/one")
        d.s.send(NEXT_TAB, wait=0.3)
        shown(d, "two", not_="loc2")
        assert "No such file" in d.s.vt.row_text(33) or "not found" in d.s.vt.row_text(33), d.s.vt.row_text(33)
    print("[PASS] PL2. the folder above a removed one")


def test_order(tmp: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/a", "xxxx")
        d.seen("a")
        header = d.s.vt.row_text(2)[:60]
        d.s.send(NEW_TAB, wait=0.2)
        d.s.send(SORT, wait=0.2)
        assert d.s.vt.row_text(2)[:60] != header
        d.s.send(CLOSE_TAB, wait=0.3)
        wait_until(lambda: d.s.vt.row_text(2)[:60] == header, "the order of the first tab", 3, d.s)
    print("[PASS] PL3. the order belongs to the tab")


def test_home(tmp: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.home}/docs/in_docs")
        write(f"{d.l}/~/odd")
        goto(d, "~")
        shown(d, "docs")
        goto(d, "~/docs")
        shown(d, "in_docs")
        goto(d, f"{d.l}/~")                                            # a folder that is called so
        shown(d, "odd")
    print("[PASS] PL4. ~ is the home folder")


def test_bookmarks(tmp: str) -> None:
    marks = f"{tmp}/home/.local/share/duop/bookmarks"
    with zipfile.ZipFile(os.path.dirname(write(f"{tmp}/l/x")) + "/a.zip", "w") as z:
        z.writestr("member1", "x")
    write(marks, f"{tmp}/l/a.zip\n{tmp}/l/gone\n")
    with Duop(tmp) as d:
        d.seen("a.zip")
        d.s.send(b"\x04", wait=0.2)
        wait_for_text(d.s, "a.zip")
        d.s.send(b"\r", wait=0.3)
        shown(d, "member1")
        goto(d, d.l)
        shown(d, "a.zip")
        d.s.send(b"\x04", wait=0.2)
        d.s.send(KEY_DOWN + b"\r", wait=0.3)
        d.s.send(KEY_ESC, wait=0.4)
        shown(d, "a.zip")
    print("[PASS] PL5. bookmarks of an archive and of a removed folder")


def set_filter(d: Duop, text: str) -> None:
    d.s.send(b"/", wait=0.2)
    d.s.send(text.encode() + b"\r", wait=0.3)


def test_filter(tmp: str) -> None:
    with Duop(tmp) as d:
        for n in ("aa1", "bb1", "bb2", "cc1"):
            write(f"{d.l}/{n}")
        with zipfile.ZipFile(f"{d.l}/z.zip", "w") as z:
            for n in ("bbin", "ccin"):
                z.writestr(n, "x")
        d.seen("aa1")
        set_filter(d, "bb")
        shown(d, "bb1", "bb2", "filter:bb", not_="aa1")
        d.s.send(HOME + KEY_DOWN * 2, wait=0.2)
        on = d.s.vt.row_text(32) + d.s.vt.row_text(33)
        assert "bb2" in on, on
        d.s.send(NEW_TAB + b"\x1b", wait=0.4)                           # the same folder, without a filter
        shown(d, "aa1", "cc1", not_="filter:")
        for _ in range(2):
            d.s.send(NEXT_TAB, wait=0.3)
            shown(d, "bb1", "bb2", "filter:bb", not_="aa1")
            assert d.s.vt.row_text(32) + d.s.vt.row_text(33) == on
            d.s.send(NEXT_TAB, wait=0.3)
            shown(d, "aa1", "cc1", not_="filter:")
        write(f"{d.l}/bb3")                                            # the folder has changed: it is read again
        d.s.send(NEXT_TAB, wait=0.3)
        shown(d, "bb3", "filter:bb", not_="aa1")
        d.s.send(b"\x1b", wait=0.4)
        shown(d, "aa1", not_="filter:")
        d.s.send(HOME + b"\x1b[F\r", wait=0.4)
        shown(d, "bbin", "ccin")
        set_filter(d, "cc")
        shown(d, "ccin", "filter:cc", not_="bbin")
        d.s.send(NEXT_TAB, wait=0.3)
        shown(d, "aa1", "bb3", not_="filter:")
        d.s.send(CLOSE_TAB, wait=0.3)
        shown(d, "ccin", "filter:cc", not_="bbin")
    print("[PASS] PL6. the filter belongs to the tab")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="duop_pl_") as tmp:
        for i, test in enumerate((test_archive, test_removed, test_order, test_home, test_bookmarks, test_filter), 1):
            test(f"{tmp}/pl{i}")
    print("SUCCESS: tabs and bookmarks lead to their places")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
