#!/usr/bin/env python3
"""What only the mouse could do, with keys, in the real interface with mouse = off.

NM1 Alt+M opens the menu of the right click beside the entry under the cursor, in any layout; its commands run; no room below: it opens above
NM2 Alt+W gives the keys to the panes while the terminal is on show and back; the shell follows the pane; Ctrl+` hides it from there too
NM3 Shift+Tab goes one button back: after F8 it chooses "No", and Enter deletes nothing
"""

import os
import tempfile

from test_keys_ui import DOWN, END, ENTER, ESC, HOME, Term
from test_list_changes_ui import has, keys, until
from test_pane_upkeep_ui import under
from test_undo_ui import write

MENU, FOCUS, TERM, F5, F8, TAB, BTAB = b"\x1bm", b"\x1bw", b"\x00", b"\x1b[15~", b"\x1b[19~", b"\t", b"\x1b[Z"
OFF = "mouse = off\n"
VIEW = "│ View "


def menu_row(d: Term) -> int:
    return d.s.vt.find_text(VIEW)[1]


def test_menu(tmp: str) -> None:
    with Term(tmp, rc=OFF) as d:
        for i in range(40):
            write(f"{d.l}/f{i:02}")
        d.seen("f00")
        keys(d, HOME, DOWN, MENU)
        d.shows(VIEW)
        entry = d.s.vt.find_text(" f00 ")[1]
        assert menu_row(d) == entry + 2, d.s.vt.full_text()            # the frame lies between
        keys(d, DOWN, ENTER)
        d.shows("Copy destination")
        keys(d, ENTER)
        until(d, lambda: os.path.exists(f"{d.r}/f00"), "the copy")
        keys(d, END, "\x1bь".encode())
        d.shows(VIEW)
        entry = d.s.vt.find_text(" f39 ")[1]
        assert menu_row(d) < entry - 4 and "Delete" in d.s.vt.full_text(), d.s.vt.full_text()
        keys(d, ESC)
        d.gone(VIEW)
    print("[PASS] NM1. Alt+M: the menu of the entry under the cursor")


def test_terminal(tmp: str) -> None:
    with Term(tmp, rc=OFF) as d:
        write(f"{d.l}/sub/inner")
        write(f"{d.r}/other")
        d.seen("sub")
        keys(d, HOME, TERM)
        d.s.send(b"echo up$((40+2))\r", wait=0.2)
        d.shows("up42")
        keys(d, FOCUS, DOWN)
        until(d, lambda: under(d) == "sub", "the cursor moves while the terminal is on show")
        keys(d, ENTER)
        until(d, lambda: has(d, "inner"), "the folder")
        d.shows("up42")
        keys(d, "\x1bц".encode())
        d.shows("cd '")
        d.s.send(b"echo in:$(pwd):\r", wait=0.2)
        d.shows("/l/sub:")
        keys(d, FOCUS, TERM)
        d.gone("Terminal")
        keys(d, FOCUS)
        d.shows("Terminal")
        d.s.send(b"echo b$((1+1))ck\r", wait=0.2)
        d.shows("b2ck")
        keys(d, TERM)
        d.gone("Terminal")
    print("[PASS] NM2. Alt+W: the panes and the terminal with keys, both on show")


def test_back(tmp: str) -> None:
    with Term(tmp, rc=OFF) as d:
        f = write(f"{d.l}/keep.txt")
        write(f"{d.r}/other")
        d.seen("keep.txt")
        keys(d, END, F8)
        d.shows("permanently")
        keys(d, BTAB, ENTER)
        d.gone("permanently")
        d.s.drain(0.3)
        assert os.path.exists(f), "Shift+Tab, Enter deleted the file"
        keys(d, F5)
        d.shows("Copy destination")
        keys(d, BTAB, ENTER)
        d.gone("Copy destination")
        d.s.drain(0.3)
        assert not os.path.exists(f"{d.r}/keep.txt"), "Shift+Tab, Enter copied the file"
        keys(d, F8)
        d.shows("permanently")
        keys(d, BTAB, TAB, ENTER)
        until(d, lambda: not os.path.exists(f), "back on Yes")
    print("[PASS] NM3. Shift+Tab chooses the button before")


if __name__ == "__main__":
    for test in (test_menu, test_terminal, test_back):
        with tempfile.TemporaryDirectory() as t:
            test(t)
