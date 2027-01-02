#!/usr/bin/env python3
"""Ctrl+U: the panes change places (App_cmd_swap in src/app/app_pane_cmds.c) on a real process.

SW1 each pane goes over with its folder, tabs, marks, filter and cursor; the active one stays active, F5 copies towards the other; again: all as before
SW2 a change that nobody has read yet, and every later one, reaches the pane that shows the folder now, also when it waits for the marks to go
SW3 an archive goes over and can be left there; beside the Preview the hidden pane comes out and is the active one
SW4 the palette and `bind` reach it, also in the vim profile, where Ctrl+U stays a page up; in an input line Ctrl+U clears the text
"""

import os
import signal
import tempfile

from test_keys_ui import Term
from test_list_changes_ui import keys, rows, title, until, zipped
from test_undo_ui import write

SWAP, TAB, END, HOME, DOWN, ENTER, ESC, INSERT, F5, F9 = b"\x15", b"\t", b"\x1b[F", b"\x1b[H", b"\x1b[B", b"\r", b"\x1b", b"\x1b[2~", b"\x1b[15~", b"\x1b[20~"
NEW_TAB, GOTO, PALETTE = b"\x14", b"\x07", b"\x0b"


def side(d: Term, right: bool) -> list[str]:
    return rows(d, 62, 118) if right else rows(d)


def shows(d: Term, name: str, right: bool, yes: bool = True) -> None:
    until(d, lambda: any(f" {name} " in f" {r} " for r in side(d, right)) == yes, f"{name} {'on' if yes else 'not on'} the {'right' if right else 'left'}")


def placed(d: Term, left: str, right: str) -> None:
    for name, on_right in ((left, False), (right, True)):
        shows(d, name, on_right)
        shows(d, name, not on_right, False)


def fill(d: Term) -> None:
    for n in ("la.txt", "lb.txt", "lc.txt", "sub/deep.txt"):
        write(f"{d.l}/{n}")
    write(f"{d.r}/rr.txt")
    placed(d, "la.txt", "rr.txt")


def test_all_goes_over(tmp: str) -> None:
    with Term(tmp) as d:
        fill(d)
        keys(d, NEW_TAB, b"/", b"l\r", HOME, DOWN, INSERT)                 # tab 2: a filter, one mark, the cursor behind it
        shows(d, "sub", False, False)
        keys(d, SWAP)
        placed(d, "rr.txt", "la.txt")
        shows(d, "sub", True, False)
        keys(d, F5)
        d.shows(f" {d.r} ")
        keys(d, ENTER)
        until(d, lambda: os.listdir(d.r) != ["rr.txt"], "the copy")
        copied = [n for n in os.listdir(d.r) if n != "rr.txt"]
        assert len(copied) == 1 and copied[0].startswith("l"), copied      # the marked one, out of the pane that was active before
        shows(d, copied[0], False)
        keys(d, b"\x1b1")                                                  # its first tab: without the filter
        shows(d, "sub", True)
        keys(d, END, HOME, DOWN, ENTER)
        shows(d, "deep.txt", True)
        keys(d, b"\x1b2")
        shows(d, "la.txt", True)
        os.unlink(f"{d.r}/{copied[0]}")
        keys(d, SWAP)
        placed(d, "la.txt", "rr.txt")
        assert "[1:sub]" in title(d) and "[2:l]" in title(d), title(d)
    print("[PASS] SW1. the panes change places with tabs, filter, marks and cursor; the active one stays active")


def test_watch(tmp: str) -> None:
    with Term(tmp) as d:
        fill(d)
        os.kill(d.s.pid, signal.SIGSTOP)                                   # the change and the key are there together
        write(f"{d.l}/early.txt")
        d.s.send(SWAP, wait=0.05)
        os.kill(d.s.pid, signal.SIGCONT)
        shows(d, "early.txt", True)
        placed(d, "rr.txt", "la.txt")
        write(f"{d.r}/late.txt")
        shows(d, "late.txt", False)
        write(f"{d.l}/later.txt")
        shows(d, "later.txt", True)
        keys(d, HOME, DOWN, INSERT)                                        # with a mark the list waits, and the swap comes between
        write(f"{d.l}/marked.txt")
        keys(d, SWAP, wait=0.8)
        shows(d, "marked.txt", False, False)
        keys(d, HOME, DOWN, INSERT)
        shows(d, "marked.txt", False)
    print("[PASS] SW2. changes of a folder reach the pane that shows it now")


def test_archive_and_preview(tmp: str) -> None:
    with Term(tmp) as d:
        fill(d)
        zipped(f"{d.l}/zz.zip", **{"inside.txt": "text of the member"})
        shows(d, "zz.zip", False)
        keys(d, END, ENTER)
        shows(d, "inside.txt", False)
        keys(d, SWAP)
        placed(d, "rr.txt", "inside.txt")
        keys(d, HOME, b"\x7f")
        shows(d, "zz.zip", True)
        write(f"{d.r}/rr.txt", "words of the right file\n")
        write(f"{d.l}/la.txt", "words of the left file\n")
        keys(d, SWAP, F9, HOME, DOWN, DOWN)
        d.shows("words of the left file")
        keys(d, SWAP, HOME, DOWN)
        shows(d, "rr.txt", False)
        d.shows("words of the right file")
        keys(d, F9)
        placed(d, "rr.txt", "la.txt")
    print("[PASS] SW3. an archive goes over too; beside the Preview the hidden pane comes out")


def test_ways(tmp: str) -> None:
    with Term(tmp) as d:
        fill(d)
        keys(d, PALETTE, b"swap")
        d.shows("Swap the Panes")
        keys(d, ENTER)
        placed(d, "rr.txt", "la.txt")
        keys(d, GOTO, SWAP, d.home.encode())
        d.shows(f"  {d.home} ")
        keys(d, ESC)
        placed(d, "rr.txt", "la.txt")
    with Term(tmp, rc="keymap = vim\nbind S swap_panes\n") as d:
        placed(d, "la.txt", "rr.txt")
        keys(d, END, SWAP)
        placed(d, "la.txt", "rr.txt")
        keys(d, b"S")
        placed(d, "rr.txt", "la.txt")
    print("[PASS] SW4. the palette and bind reach it; Ctrl+U keeps its meaning in vim and in an input line")


def main() -> None:
    for test in (test_all_goes_over, test_watch, test_archive_and_preview, test_ways):
        with tempfile.TemporaryDirectory(prefix="duop_sw_") as tmp:
            test(tmp)


if __name__ == "__main__":
    main()
