#!/usr/bin/env python3
"""Keys as the terminals send them, and what they do in the real interface.

KT1 rxvt: Ctrl, Shift and Alt with arrows, Home, End, PgUp, PgDn and F keys, in the panes and in the editor
KT2 st and the Linux console: Delete, Insert, F1 .. F5; an unknown $TERM keeps the keys of xterm
KT3 Alt+1 .. Alt+9 go to that tab, `bind` reaches it too; Esc and then a digit is a function key, with a pause between them
KT4 an Esc that comes together with the mouse is still an Esc; two Esc are two
KT5 xterm is asked to send Alt + letter as Esc + letter, and gets its own way back at the end and while another program has the terminal
KT6 `.` hides the files with a dot in an archive too, from the start with show_hidden = off; a folder of the archive keeps to it
KT7 in an archive Delete asks as F8 does, F4, Alt+D and Alt+X say why not
KT8 Alt+F5: the cursor stands behind the last letter of a Cyrillic name
"""

import os
import re
import tempfile
import zipfile

from fs_reliability_support import NO_SUDO, BINARY, PtySession
from test_list_changes_ui import has, keys, title, until
from test_pane_upkeep_ui import under
from test_undo_ui import Duop, write

ESC, HOME, END, DOWN, ENTER, F10 = b"\x1b", b"\x1b[H", b"\x1b[F", b"\x1b[B", b"\r", b"\x1b[21~"
TEXT = "ab cd ef\nsecond line\nthird\n"


class Term(Duop):
    """Duop in a terminal of this name"""
    def __init__(self, tmp: str, term: str = "xterm-256color", rc: str = "") -> None:
        super().__init__(tmp)
        self.term = term
        write(f"{self.home}/.config/duop/duoprc", rc)

    def __enter__(self):
        env = {"HOME": self.home, "XDG_DATA_HOME": f"{self.home}/.local/share", "XDG_STATE_HOME": f"{self.home}/state",
               "XDG_CONFIG_HOME": f"{self.home}/.config", "TERM": self.term, "EDITOR": "", "SHELL": "/bin/sh", **NO_SUDO}
        self.s = PtySession(BINARY, ["--lang", "en", self.l, self.r], cols=120, rows=35, extra_env=env)
        self.s.drain(0.3)
        return self

    def shows(self, text: str) -> None:
        until(self, lambda: text in self.s.vt.full_text(), text)

    def gone(self, text: str) -> None:
        until(self, lambda: text not in self.s.vt.full_text(), f"no {text}")


def edited(tmp: str, term: str, start: list[bytes], key: bytes) -> str:
    """the file after: F4, start, key, Z, save"""
    with Term(tmp, term) as d:
        f = write(f"{d.l}/zzz.txt", TEXT)
        d.seen("zzz.txt")
        keys(d, END, b"\x1bOS", *start, key, b"Z", b"\x13", wait=0.06)
        d.shows("Saved")
        keys(d, ESC)
        d.shows("1Help")
        with open(f) as r:
            return r.read()


def test_rxvt(tmp: str) -> None:
    rx = "rxvt-unicode-256color"
    with Term(tmp, rx) as d:
        for n in ("sub/in", "zz.txt"):
            write(f"{d.l}/{n}", "line\n" * 99)
        d.seen("zz.txt")
        keys(d, b"\x14", DOWN, ENTER)
        until(d, lambda: has(d, "in"), "the folder in tab 2")
        keys(d, b"\x1b[5^")
        until(d, lambda: has(d, "zz.txt"), "Ctrl+PgUp: tab 1")
        keys(d, b"\x1b[6^")
        until(d, lambda: has(d, "in"), "Ctrl+PgDn: tab 2")
        keys(d, b"\x1b\x1b[D")
        until(d, lambda: has(d, "zz.txt"), "Alt+Left: back")
        keys(d, b"\x1b\x1b[C")
        until(d, lambda: has(d, "in"), "Alt+Right: forward")
        keys(d, b"\x1b\x1b[D", b"\x1b[8~", b"\x1b\x1b[15~")
        d.shows("Pack")
        keys(d, ESC)
        d.gone("Pack")
        keys(d, b"\x1b\x1b[33~")
        d.shows("Not a readable archive")
        keys(d, b"\x1b[20~")
        d.shows("Live Preview")
        d.shows(" 1 ")
        keys(d, b"\x1b\x1b[B", b"\x1b\x1b[B")
        until(d, lambda: " 1    line" not in d.s.vt.full_text(), "Alt+Down scrolls the preview")
    l1 = len("ab cd ef\n")
    for start, key, want in (
            ([], b"\x1b[c", "Z" + TEXT[1:]), ([END], b"\x1b[d", "ab cd eZ\n" + TEXT[l1:]), ([], b"\x1b[b", "Z" + TEXT[l1:]), ([DOWN], b"\x1b[a", "Z" + TEXT[l1:]),
            ([], b"\x1b[8$", "Z\n" + TEXT[l1:]), ([END], b"\x1b[7$", "Z\n" + TEXT[l1:]), ([], b"\x1bOc", "ab Z" + TEXT[3:]), ([END], b"\x1bOd", "ab cd Zef\n" + TEXT[l1:]),
            ([], b"\x1b[8^", TEXT + "Z"), ([DOWN], b"\x1b[7^", "Z" + TEXT), ([], b"\x1b[8@", "Z"),
            ([b"\x06", b"d", ENTER, b"\x1b[13~"], b"\x1b[25~", "ab cZ ef\n" + TEXT[l1:])):
        got = edited(tmp, rx, start, key)
        assert got == want, (key, got)
    print("[PASS] KT1. rxvt: Ctrl, Shift and Alt with the other keys, in the panes and in the editor")


def test_others(tmp: str) -> None:
    with Term(tmp, "st-256color") as d:
        write(f"{d.l}/a")
        write(f"{d.l}/b")
        d.seen("b")
        keys(d, HOME, DOWN, b"\x1b[4h")
        until(d, lambda: under(d) == "b", "Insert marks and goes down")
        keys(d, HOME, DOWN, b"\x1b[4h", HOME, DOWN, b"\x1b[P")
        until(d, lambda: not has(d, "a") and not os.path.exists(f"{d.l}/a"), "Delete")
    with Term(tmp, "linux") as d:
        d.seen("b")
        for key, text in ((b"\x1b[[A", "KEYBOARD NAVIGATION"), (b"\x1b[[B", "Rename"), (b"\x1b[[E", "Copy destination")):
            keys(d, END, key)
            d.shows(text)
            keys(d, ESC)
            d.gone(text)
    with Term(tmp) as d:
        write(f"{d.l}/c")
        d.seen("c")
        keys(d, b"\x1b[P")
        d.shows("KEYBOARD NAVIGATION")
        keys(d, ESC)
        d.gone("KEYBOARD NAVIGATION")
    print("[PASS] KT2. st: Delete and Insert; the Linux console: F1 .. F5; elsewhere ESC [ P is F1")


def test_digits(tmp: str) -> None:
    with Term(tmp, rc="bind Ctrl+E tab_1\n") as d:
        for n in ("one/1st", "two/2nd", "six/3rd"):
            write(f"{d.l}/{n}")
        d.seen("two")
        where = {b"1": "1st", b"2": "2nd", b"3": "3rd"}
        for i, n in enumerate((b"one", b"two", b"six")):
            keys(d, *([b"\x14"] if i else []), b"\x07", b"\x7f" * 200, f"{d.l}/".encode() + n + ENTER)
            until(d, lambda: has(d, where[b"%d" % (i + 1)]), n.decode())
        for n in (b"1", b"3", b"2", b"2", b"1"):
            keys(d, b"\x1b" + n)
            until(d, lambda: has(d, where[n]), f"Alt+{n.decode()}")
        keys(d, b"\x1b7", b"\x1b0")
        assert has(d, "1st"), "no such tab: nothing happens"
        keys(d, b"\x1b3", b"\x05")
        until(d, lambda: has(d, "1st"), "bind ... tab_1")
        keys(d, END, ESC, wait=0.4)
        keys(d, b"3")
        d.shows("File Viewer")
        keys(d, ESC)
        d.gone("File Viewer")
        keys(d, b"3", b"8")
        assert "File Viewer" not in d.s.vt.full_text() and "Confirm" not in d.s.vt.full_text(), "the Esc went to the viewer, not before these digits"
        keys(d, ESC, wait=0.4)
        keys(d, b"0")
        assert d.s.wait_exit(timeout=3) == 0, "Esc, 0: quit"
        raise Quit

class Quit(Exception):
    """Duop has ended already"""


def test_esc(tmp: str) -> None:
    with Term(tmp) as d:
        write(f"{d.l}/file.txt")
        write(f"{d.l}/other")
        d.seen("other")
        for with_it in (b"\x1b[<35;9;9M", b"\x1b"):
            keys(d, b"/", b"file", ENTER)
            until(d, lambda: not has(d, "other"), "the filter")
            keys(d, ESC + with_it)
            until(d, lambda: has(d, "other"), f"Esc with {with_it!r}")
    print("[PASS] KT4. an Esc together with a report of the mouse, and two Esc")


def test_modes(tmp: str) -> None:
    ask, back = "\x1b[?1036;1039s\x1b[?1036;1039h", "\x1b[?1036;1039r"
    with Term(tmp) as d:
        raw = d.s.vt
        assert raw.raw_stream.count(ask) == 1 and back not in raw.raw_stream
        keys(d, b"\x0f", b"exit\r", wait=0.5)
        until(d, lambda: raw.raw_stream.count(ask) == 2 and raw.raw_stream.count(back) == 1, "given back for the shell, asked for again")
        d.s.send(F10, wait=0.3)
        assert d.s.wait_exit(timeout=3) == 0 and raw.raw_stream.count(back) == 2
        raise Quit


def packed(d: Duop, name: str = "a.zip") -> None:
    os.makedirs(d.l, exist_ok=True)
    with zipfile.ZipFile(f"{d.l}/{name}", "w") as z:
        for n in (".dot", "plain", "sub/.in", "sub/seen", ".dir/x"):
            z.writestr(n, "text\n")


def test_hidden(tmp: str) -> None:
    d = Term(tmp)
    packed(d)
    with d:
        keys(d, END, ENTER)
        until(d, lambda: has(d, "plain") and has(d, ".dot") and has(d, ".dir"), "all of it")
        keys(d, b".")
        until(d, lambda: not has(d, ".dot") and not has(d, ".dir") and has(d, "plain"), "hidden")
        keys(d, HOME, DOWN, ENTER)
        until(d, lambda: has(d, "seen") and not has(d, ".in"), "and in its folder")
        keys(d, b".")
        until(d, lambda: has(d, ".in"), "shown again")
    with Term(tmp, rc="show_hidden = off\n") as d:
        keys(d, END, ENTER)
        until(d, lambda: has(d, "plain") and not has(d, ".dot"), "hidden from the start")
    print("[PASS] KT6. `.` and show_hidden work in an archive")


def test_archive(tmp: str) -> None:
    d = Term(tmp)
    packed(d)
    with d:
        keys(d, END, ENTER)
        until(d, lambda: has(d, "plain"), "the archive")
        keys(d, END, b"\x1b[3~")
        d.shows("Delete from the archive")
        keys(d, ESC)
        d.gone("Delete from the archive")
        for key, text in ((b"\x1bOS", "not edited in place"), (b"\x1bd", "in the folders of this computer only"), (b"\x1bx", "not of an archive or a server")):
            keys(d, key)
            d.shows(text)
    print("[PASS] KT7. an archive: Delete asks, F4, Alt+D and Alt+X say why not")


def test_pack(tmp: str) -> None:
    with Term(tmp) as d:
        write(f"{d.l}/Тека/файл")
        d.seen("Тека")
        keys(d, HOME, DOWN, b"\x1b[15;3~")
        d.shows("Pack")
        d.s.vt.raw_stream = ""
        keys(d, b"x")
        assert re.search(r"x(\x1b\[[0-9;]*m)+ ", d.s.vt.raw_stream), d.s.vt.raw_stream[-300:]      # the letter, and the cursor in the next column
        keys(d, ESC)
        d.gone("Pack")
    print("[PASS] KT8. Alt+F5: the cursor of a Cyrillic name")


def main() -> None:
    passed = {test_digits: "KT3. Alt+1..9 and bind go to a tab; Esc, a pause and a digit is a function key", test_modes: "KT5. the modes of xterm, and its own back"}
    for test in (test_rxvt, test_others, test_digits, test_esc, test_modes, test_hidden, test_archive, test_pack):
        with tempfile.TemporaryDirectory(prefix="duop_keys_") as tmp:
            try:
                test(tmp)
            except Quit:
                print(f"[PASS] {passed[test]}")


if __name__ == "__main__":
    main()
