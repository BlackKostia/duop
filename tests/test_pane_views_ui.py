#!/usr/bin/env python3
"""What the panes and their windows show, in the real interface.

PV1 dragging an entry that is not marked copies it, not the marked ones; a drag of a marked one copies all marks
PV2 the Disk Usage view keeps the sizes of folders when a file is written beside them, and the cursor stays on its entry
PV3 a change deep below a folder is seen by Ctrl+R and by Alt+D
PV4 names are in the order of the Ukrainian alphabet whatever the case, a few and many of them
PV5 a line to type in shows as many Cyrillic letters as fit, with the cursor behind the last one
PV6 the list of packages follows the cursor, and D asks before it removes one
PV7 Alt+= leaves out the hidden files that are not on show
PV8 {ext} of a name without an extension leaves no dot behind, and .bashrc has none
"""

import os
import tempfile

from fs_reliability_support import KEY_DOWN, KEY_ESC, wait_for_text
from test_bg_tasks import wait_until
from test_list_changes_ui import BULK, REFRESH, has, keys, rows, until
from test_undo_ui import F7, Duop, write

USAGE, SORT, DIFF, PACKAGES, HIDDEN, HOME, END = b"\x1bd", b"\x13", b"\x1b=", b"\x1bk", b".", b"\x1b[H", b"\x1b[F"
ALPHABET = "абвгґдеєжзиіїйклмнопрстуфхцчшщьюя"


def drag(d: Duop, row: int) -> None:
    for m in (f"\x1b[<0;10;{row}M", f"\x1b[<32;50;{row}M", f"\x1b[<32;80;{row}M", f"\x1b[<0;80;{row}m"):
        keys(d, m.encode(), wait=0.1)


def row_of(d: Duop, name: str) -> int:
    return next(y for y in range(4, 31) if f" {name} " in d.s.vt.row_text(y)[:60]) + 1


def test_drag(tmp: str) -> None:
    with Duop(tmp) as d:
        for c in "abcdef":
            write(f"{d.l}/{c}", c)
        d.seen("f")
        keys(d, KEY_DOWN, b"  ")
        drag(d, row_of(d, "d"))
        wait_for_text(d.s, "Copy")
        keys(d, b"\r")
        wait_until(lambda: os.listdir(d.r) == ["d"], "the dragged file alone", sess=d.s)
        d.s.drain(0.5)
        keys(d, HOME + KEY_DOWN, b"  ")
        drag(d, row_of(d, "b"))
        wait_for_text(d.s, "Copy")
        keys(d, b"\r")
        wait_until(lambda: sorted(os.listdir(d.r)) == ["a", "b", "d"], "all marks with a marked one", sess=d.s)
    print("[PASS] PV1. a drag takes the entry it began on")


def names_shown(d: Duop) -> list[str]:
    return [w for r in rows(d) for w in r.split() if w in ("a", "b", "big")]


def size(d: Duop, name: str) -> str:
    row = next((r for r in rows(d) if f" {name} " in r), "").split()
    return " ".join(row[2:4]) if row else ""


def test_usage(tmp: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/a/big", "x" * 50000)
        write(f"{d.l}/b/c/deep", "x" * 200000)
        d.seen("b")
        keys(d, USAGE)
        until(d, lambda: size(d, "a").endswith("K") and size(d, "b").endswith("K"), "the sizes")
        a, b = size(d, "a"), size(d, "b")
        keys(d, KEY_DOWN * 2)
        until(d, lambda: d.s.vt.row_text(33).split()[:1] == ["a"], "the cursor on a")
        write(f"{d.l}/big", "x" * 900000)
        until(d, lambda: has(d, "big"), "the new file")
        with open(f"{d.l}/big", "a") as f:
            f.write("y" * 100000)
        d.s.drain(1.2)
        assert (size(d, "a"), size(d, "b")) == (a, b) and d.s.vt.row_text(33).split()[0] == "a", d.s.vt.full_text()
        keys(d, SORT, SORT, SORT, SORT)
        order = names_shown(d)
        assert order == ["a", "b", "big"], d.s.vt.full_text()
        with open(f"{d.l}/big", "a") as f:
            f.write("y" * 300000)
        was = size(d, "big")
        until(d, lambda: size(d, "big") != was, "the new size")
        assert names_shown(d) == order, d.s.vt.full_text()
        keys(d, SORT)
        print("[PASS] PV2. the sizes of folders and the order that was chosen stay in the Disk Usage view")
        os.unlink(f"{d.l}/b/c/deep")
        keys(d, REFRESH)
        until(d, lambda: size(d, "b") and size(d, "b") != b, "Ctrl+R measures again")
        small = size(d, "b")
        write(f"{d.l}/b/c/deep", "x" * 200000)
        keys(d, USAGE, USAGE)
        until(d, lambda: size(d, "b") not in ("", small), "Alt+D measures again")
    print("[PASS] PV3. a change deep below is seen")


def test_order(tmp: str) -> None:
    with Duop(tmp, lang="uk") as d:
        names = [c.upper() if i % 2 else c for i, c in enumerate(ALPHABET)]
        for n in names[::-1]:
            write(f"{d.l}/{n}x")
        d.seen("аx")
        got = [r.split()[1] for r in rows(d)[1:]]
        assert got == [n + "x" for n in names[:len(got)]] and len(got) > 20, got
        keys(d, END)
        until(d, lambda: has(d, "яx"), "the end of the list")
        got = [r.split()[1] for r in rows(d)]
        assert got == [n + "x" for n in names[-len(got):]], got
        for a in ALPHABET:
            for b in ALPHABET[::3]:
                open(f"{d.l}/і{a.upper()}{b}", "w").close()            # enough for the radix sort
        want = [f"і{a.upper()}{b}" for a in ALPHABET for b in ALPHABET[::3]]
        keys(d, REFRESH, HOME)
        at = names.index("І") if "І" in names else names.index("і")
        whole = [n + "x" for n in names[:at]] + sorted([*want, names[at] + "x"], key=lambda s: (s != names[at] + "x", want.index(s) if s in want else 0))
        until(d, lambda: [r.split()[1] for r in rows(d)[1:]] == whole[:len(rows(d)) - 1], f"the order of many: {whole[:30]}")
    print("[PASS] PV4. the order of the alphabet")


def test_typing(tmp: str) -> None:
    text = "дуже довга назва теки для звіту за четвертий квартал року"
    with Duop(tmp, lang="uk") as d:
        d.s.drain(0.3)
        keys(d, F7, text.encode())
        until(d, lambda: any(text in d.s.vt.row_text(y) for y in range(10, 25)), "the whole text")
        keys(d, " і ще довша".encode())
        until(d, lambda: any("і ще довша " in d.s.vt.row_text(y) for y in range(10, 25)), "the end of a longer text")
        line = next(d.s.vt.row_text(y) for y in range(10, 25) if "ще довша" in d.s.vt.row_text(y))
        assert max(len(p.strip()) for p in line.split("│")) >= 55, line
        keys(d, HOME)
        until(d, lambda: any(text in d.s.vt.row_text(y) for y in range(10, 25)), "the beginning again")
        keys(d, END, b"\r")
        wait_until(lambda: os.listdir(d.l) == [text + " і ще довша"], "the folder", sess=d.s)
    print("[PASS] PV5. long Cyrillic text in a line")


def test_packages(tmp: str) -> None:
    with Duop(tmp) as d:
        store = f"{d.home}/.config/duop/packages"
        for i in range(25):
            write(f"{store}/p{i:02}/manifest.ini", f"name = p{i:02}\nversion = 1.0\nkind = action\nexec = run.sh\nmenu = Run {i:02}\n")

        def listed() -> list[str]:
            return [w for w in d.s.vt.full_text().split() if w[:1] == "p" and w[1:].isdigit()]

        keys(d, PACKAGES)
        until(d, listed, "the packages")
        first = listed()
        keys(d, KEY_DOWN * (len(first) + 3))
        until(d, lambda: listed()[0] != first[0], "the list moves")
        last = listed()[-1]
        assert last not in first, (first, listed())
        for answer, gone in ((KEY_ESC, False), (b"n", False), (b"\r", True)):
            keys(d, b"d")
            wait_for_text(d.s, f"Remove the package {last}?")
            keys(d, answer)
            until(d, lambda: "Remove the package" not in d.s.vt.full_text(), "the question is gone")
            assert os.path.exists(f"{store}/{last}") != gone, (answer, gone)
        assert len(os.listdir(store)) == 24
        keys(d, KEY_ESC)
    print("[PASS] PV6. the list of packages")


def test_hidden(tmp: str) -> None:
    with Duop(tmp) as d:
        for n in (".h", "a", "b"):
            write(f"{d.l}/{n}")
        write(f"{d.r}/a")
        d.seen("b")
        if has(d, ".h"):
            keys(d, HIDDEN)
        until(d, lambda: not has(d, ".h"), "no hidden files")
        keys(d, DIFF)
        wait_for_text(d.s, "Diff: 1")
        keys(d, HIDDEN, DIFF)
        wait_for_text(d.s, "Diff: 2")
    print("[PASS] PV7. Alt+= and hidden files")


def test_extension(tmp: str) -> None:
    with Duop(tmp) as d:
        for n in (".bashrc", "README", "a.txt"):
            write(f"{d.l}/{n}")
        d.seen("README")
        keys(d, b"*", BULK, b"{name}_{n}.{ext}", b"\r")
        wait_until(lambda: sorted(os.listdir(d.l)) == [".bashrc_1", "README_3", "a_2.txt"], "the names", sess=d.s)
    print("[PASS] PV8. {ext} of names without one")


def main() -> None:
    for test in (test_drag, test_usage, test_order, test_typing, test_packages, test_hidden, test_extension):
        with tempfile.TemporaryDirectory(prefix="duop_views_") as tmp:
            test(tmp)
    print("OK: the views of the panes")


if __name__ == "__main__":
    main()
