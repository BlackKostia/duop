#!/usr/bin/env python3
"""Alt+F: the cursor jumps to the name that begins with what is typed (src/app/app_quick.c) on a real process.

QS1 letter by letter, all files stay on the list; Alt+F and Down go to the next name, Up to the one before, round the end; Esc leaves the cursor there
QS2 a letter that no name goes on with is not taken; Backspace; either case, Cyrillic too; `*`, `?` and a space
QS3 one Enter opens what was found, a folder and an archive too; F3, F4, F5, Ctrl+K and a click end the search and do their own work
QS4 inside an archive, in a list of results, among the files of a filter, and ".." is not a name; letters that are commands are only text
QS5 the palette and `bind` reach it, also from the Ukrainian layout and in the vim profile; a small window; the search is that of the pane that is active
"""

import tempfile

from test_keys_ui import Term
from test_list_changes_ui import find, has, keys, rows, until, zipped
from test_pane_upkeep_ui import under
from test_undo_ui import write

QUICK, TAB, DOWN, UP, ENTER, ESC, BACK, F3, F4, F5 = b"\x1bf", b"\t", b"\x1b[B", b"\x1b[A", b"\r", b"\x1b", b"\x7f", b"\x1bOR", b"\x1bOS", b"\x1b[15~"
HOME, PALETTE = b"\x1b[H", b"\x0b"
NAMES = ("alpha.txt", "readme.md", "report.txt", "report-2.txt", "Zeta.log", "з віт.txt", "Звіт-грудень.txt", "q.txt")


def at(d: Term, name: str) -> None:
    until(d, lambda: under(d) == name, f"the cursor on {name}")


def typed(d: Term, text: str) -> None:
    until(d, lambda: f"quick search: {text}█" in d.s.vt.full_text(), f"the line with {text}")


def closed(d: Term) -> None:
    d.gone("quick search:")


def fill(d: Term) -> None:
    for n in (*NAMES, "sub/deep.txt", "rest/inner.txt"):
        write(f"{d.l}/{n}", "text\n")
    until(d, lambda: all(has(d, n) for n in (*NAMES, "sub", "rest")), "the files")


def test_jump(tmp: str) -> None:
    with Term(tmp) as d:
        fill(d)
        before = rows(d)
        keys(d, QUICK)
        typed(d, "")
        keys(d, b"r")
        at(d, "rest")                                                      # folders come first
        keys(d, b"e", b"p")
        typed(d, "rep")
        at(d, "report-2.txt")
        assert rows(d)[:len(before) - 1] == before[:len(before) - 1], rows(d)
        for key, name in ((QUICK, "report.txt"), (DOWN, "report-2.txt"), (UP, "report.txt"), (UP, "report-2.txt"), (DOWN, "report.txt")):
            keys(d, key)
            at(d, name)
            typed(d, "rep")
        keys(d, ESC)
        closed(d)
        at(d, "report.txt")
        keys(d, QUICK)
        typed(d, "")                                                       # a new one begins empty
        keys(d, b"a")
        at(d, "alpha.txt")
        keys(d, BACK, QUICK)                                               # empty: Alt+F closes it
        closed(d)
        keys(d, QUICK, DOWN)                                               # empty: the arrows are those of the pane
        closed(d)
        until(d, lambda: under(d) != "alpha.txt", "one row down")
    print("[PASS] QS1. the cursor jumps, nothing leaves the list, Alt+F, Down and Up go round")


def test_text(tmp: str) -> None:
    with Term(tmp) as d:
        fill(d)
        keys(d, QUICK, b"rep", b"x")
        typed(d, "rep")
        at(d, "report-2.txt")
        keys(d, b"ort.")
        typed(d, "report.")
        at(d, "report.txt")
        keys(d, BACK, BACK)
        typed(d, "repor")
        at(d, "report.txt")
        for text, name in (("z", "Zeta.log"), ("ALP", "alpha.txt"), ("звіт", "Звіт-грудень.txt"), ("З В", "з віт.txt"),
                           ("*.md", "readme.md"), ("?.t", "q.txt"), ("*груд", "Звіт-грудень.txt")):
            keys(d, ESC)
            closed(d)
            keys(d, HOME, QUICK, text.encode())
            typed(d, text)
            at(d, name)
    print("[PASS] QS2. a letter that fits no name is not taken; case, Cyrillic, patterns and spaces")


def test_goes_on(tmp: str) -> None:
    with Term(tmp) as d:
        fill(d)
        zipped(f"{d.l}/pack.zip", **{"inside.txt": "x", "other.txt": "x"})
        until(d, lambda: has(d, "pack.zip"), "the archive")
        keys(d, QUICK, b"su", ENTER)
        until(d, lambda: has(d, "deep.txt"), "the folder")
        closed(d)
        keys(d, BACK)
        until(d, lambda: has(d, "pack.zip"), "the way back")
        write(f"{d.l}/readme.md", "words of the readme\n")
        for key in (F3, F4):                                               # one press each: the line closes and the file is open
            keys(d, HOME, QUICK, b"rea", key)
            d.shows("words of the readme")
            closed(d)
            keys(d, ESC, wait=0.4)
            d.gone("words of the readme")
        keys(d, QUICK, b"rep", F5)
        d.shows(f" {d.r} ")
        closed(d)
        keys(d, ESC, wait=0.4)
        keys(d, QUICK, b"rep", PALETTE)
        d.shows("Command Palette")
        keys(d, b"quick", ENTER)
        typed(d, "")                                                       # the palette starts a new one
        d.s.send_mouse(0, 10, 4)
        d.s.send_mouse(0, 10, 4, "m")
        closed(d)
        keys(d, QUICK, b"pa", ENTER)
        until(d, lambda: has(d, "inside.txt"), "the archive is open")
        keys(d, QUICK, b"o")
        at(d, "other.txt")
        keys(d, ESC)
        closed(d)
    print("[PASS] QS3. Enter opens what was found; other keys and a click end the search")


def test_lists(tmp: str) -> None:
    with Term(tmp) as d:
        fill(d)
        keys(d, HOME, QUICK, b".")
        typed(d, "")
        keys(d, b"q")                                                      # alone it ends Duop
        at(d, "q.txt")
        keys(d, ESC)
        closed(d)
        keys(d, b"/", b"rep" + ENTER)
        until(d, lambda: not has(d, "q.txt"), "the filter")
        keys(d, QUICK, b"q")
        typed(d, "")
        keys(d, b"report.")
        at(d, "report.txt")
        keys(d, ESC)
        closed(d)
        assert has(d, "report-2.txt") and not has(d, "q.txt"), rows(d)     # this Esc was for the search, the next one is for the filter
        keys(d, ESC)
        until(d, lambda: has(d, "q.txt"), "no filter")
        find(d, "*.txt", "sub/deep.txt", "rest/inner.txt")
        keys(d, QUICK, b"deep")
        typed(d, "deep")
        at(d, "sub/deep.txt")
        keys(d, ESC)
        closed(d)
    print("[PASS] QS4. a filter, a list of results, and the letters of commands")


def test_ways(tmp: str) -> None:
    with Term(tmp, rc="keymap = vim\nbind Ctrl+X quick_search\nbind Alt+S quick_search\n") as d:
        fill(d)
        write(f"{d.r}/jar.txt")
        until(d, lambda: "jar.txt" in d.s.vt.full_text(), "the right pane")
        keys(d, "\x1bа".encode(), b"rep")                                  # Alt+F with the Ukrainian layout on
        at(d, "report-2.txt")
        keys(d, b"\x18")
        at(d, "report.txt")
        keys(d, b"\x1bs")
        at(d, "report-2.txt")
        keys(d, TAB, b"\x18", b"j")
        typed(d, "j")
        at(d, "jar.txt")
        keys(d, ESC)
        closed(d)
        d.s.resize(40, 12)
        keys(d, QUICK, b"j")
        until(d, lambda: "j█" in d.s.vt.full_text(), "the line in a small window")
        keys(d, ESC, wait=0.4)
    print("[PASS] QS5. the palette, bind, the other layout, the vim profile, a small window")


def main() -> None:
    for test in (test_jump, test_text, test_goes_on, test_lists, test_ways):
        with tempfile.TemporaryDirectory(prefix="duop_qs_") as tmp:
            test(tmp)


if __name__ == "__main__":
    main()
