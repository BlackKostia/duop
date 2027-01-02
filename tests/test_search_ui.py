#!/usr/bin/env python3
"""Ctrl+F, Alt+P, the filter, Alt+= and what is done with their results, in the real interface.

SR1 a text is found beyond 1 MiB and behind a NUL byte, a name 18 folders down, and 5000 hits are listed
SR2 upper and lower case of Cyrillic are the same in the search, the filter and Alt+P, and Cyrillic can be typed in Ctrl+K, Alt+P and the bulk rename
SR3 hits in subfolders are copied, moved, trashed and packed by their own names; what lies in a marked folder goes with it once
SR4 Esc stops a search, and the status line says that it was stopped
SR5 in an archive Ctrl+F and Alt+P are refused and the pane stays; a link to a member is refused
SR6 Alt+P finds a file behind 2000 others, the near folders first
SR8 Alt+P in a large tree: the window takes letters at once, and an Enter that comes too early does not close it
SR7 Alt+= sees differences of rows that were never on the screen
"""

import os
import tempfile
import time
import zipfile

from fs_reliability_support import KEY_DOWN, KEY_ESC, KEY_F5, KEY_F6, wait_for_text
from test_bg_tasks import wait_until
from test_undo_ui import Duop, write

FIND, FUZZY, DIFF, LINK, PACK, MARK = b"\x06", b"\x1bp", b"\x1b=", b"\x1bs", b"\x1b[15;3~", b" "
HOME, END, DELETE, PALETTE, BULK = b"\x1b[H", b"\x1b[F", b"\x1b[3~", b"\x0b", b"\x1bb"


def names(path: str) -> list[str]:
    return sorted(os.listdir(path))


def left(d: Duop) -> str:
    return "\n".join(d.s.vt.row_text(y)[:60] for y in range(0, 32))


def find(d: Duop, name: str = "", text: str = "") -> None:
    d.s.send(FIND, wait=0.1)
    wait_for_text(d.s, "Search")
    d.s.send(name.encode() + b"\t" + text.encode(), wait=0.05)
    d.s.send(b"\r", wait=0.2)


def back(d: Duop) -> None:
    """out of the results, into the folder; a job that moved them has done it already"""
    d.s.drain(0.3)
    if "[Search]" in left(d) or "[Пошук]" in left(d):
        d.s.send(HOME + b"\r", wait=0.3)


def shown(d: Duop, *want: str) -> None:
    wait_until(lambda: all(w in left(d) for w in want), f"{want} in the pane", 10, d.s)


def test_reach(tmp: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/big.log", "x" * 1500000 + "\nNEEDLE\n")
        write(f"{d.l}/nul.bin", "ab\0NEEDLE")
        write(f"{d.l}/none.log", "needl")
        write(f"{d.l}/" + "/".join(f"d{i}" for i in range(18)) + "/target.txt")
        d.seen("big.log")
        find(d, text="needle")
        shown(d, "big.log", "nul.bin")
        assert "none.log" not in left(d)
        back(d)
        find(d, "target.txt")
        wait_for_text(d.s, "Found: 1")
        back(d)
        for i in range(5000):
            open(f"{d.l}/m{i}.dat", "w").close()
        find(d, ".dat")
        wait_for_text(d.s, "Found: 5000", timeout=10)
    print("[PASS] SR1. big files, NUL bytes, deep folders and many hits")


def test_letters(tmp: str) -> None:
    with Duop(tmp, lang="uk") as d:
        write(f"{d.l}/Звіт.txt")
        write(f"{d.l}/інше.txt", "ТЕКСТ")
        d.seen("Звіт.txt")
        for name, text, hit, miss in (("звіт", "", "Звіт.txt", "інше.txt"), ("", "текст", "інше.txt", "Звіт.txt")):
            d.s.send(FIND, wait=0.3)
            d.s.send(name.encode() + b"\t" + text.encode() + b"\r", wait=0.4)
            shown(d, hit)
            assert miss not in left(d), left(d)
            back(d)
        d.s.send(b"/", wait=0.1)
        d.s.send("ЗВІТ".encode() + b"\r", wait=0.3)
        wait_until(lambda: "Звіт.txt" in left(d) and "інше.txt" not in left(d), "the filter", sess=d.s)
        d.s.send(KEY_ESC, wait=0.4)
        d.s.send(FUZZY, wait=0.2)
        d.s.send("ЗВщ".encode() + b"\x7f", wait=0.3)                   # Backspace takes the whole letter
        wait_for_text(d.s, "> ЗВ ")
        wait_for_text(d.s, "Звіт.txt")
        d.s.send(KEY_ESC, wait=0.4)
        d.s.send(PALETTE, wait=0.2)
        d.s.send("вий".encode(), wait=0.2)
        wait_for_text(d.s, "> вий")
        d.s.send(KEY_ESC, wait=0.4)
        d.seen("Звіт.txt")
        d.s.send(HOME + KEY_DOWN + MARK, wait=0.2)
        d.s.send(BULK, wait=0.3)
        d.s.send("фото{n}".encode(), wait=0.2)
        d.s.send(b"\r", wait=0.4)
        wait_until(lambda: "фото1" in names(d.l), "the bulk rename", 5, d.s)
    print("[PASS] SR2. Cyrillic: both cases are one letter, and it can be typed")


def test_results(tmp: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/x/hit1", "1")
        write(f"{d.l}/y/hit2", "2")
        d.seen("x")
        find(d, "hit")
        wait_for_text(d.s, "Found: 2")
        d.s.send(HOME + KEY_DOWN + MARK + MARK, wait=0.2)
        d.s.send(PACK, wait=0.3)
        d.s.send(b"\x15" + f"{d.r}/p.zip".encode() + b"\r", wait=0.3)
        wait_until(lambda: os.path.exists(f"{d.r}/p.zip"), "packed", 10, d.s)
        assert sorted(zipfile.ZipFile(f"{d.r}/p.zip").namelist()) == ["x/hit1", "y/hit2"], zipfile.ZipFile(f"{d.r}/p.zip").namelist()
        os.unlink(f"{d.r}/p.zip")
        d.s.drain(0.3)
        back(d)
        for key, keeps in ((KEY_F5, True), (KEY_F6, False)):
            find(d, "hit")
            wait_for_text(d.s, "Found: 2")
            d.s.send(HOME + KEY_DOWN + MARK + MARK, wait=0.2)
            d.s.send(key, wait=0.3)
            d.s.send(b"\r", wait=0.3)
            wait_until(lambda: names(d.r) == ["hit1", "hit2"], "both hits in the other pane", 10, d.s)
            wait_until(lambda k=keeps: os.path.exists(f"{d.l}/x/hit1") == k and os.path.exists(f"{d.l}/y/hit2") == k, "the originals", 5, d.s)
            wait_for_text(d.s, "successfully", timeout=5)
            for n in names(d.r) if keeps else []:
                os.unlink(f"{d.r}/{n}")
            back(d)
        write(f"{d.l}/pack/pack1")
        write(f"{d.l}/pack/deep/pack2")
        find(d, "pack")
        wait_for_text(d.s, "Found: 3")
        d.s.send(HOME + KEY_DOWN + MARK * 3, wait=0.2)
        d.s.send(DELETE, wait=0.3)
        wait_until(lambda: not os.path.exists(f"{d.l}/pack"), "the folder is in the trash", 10, d.s)
        wait_until(lambda: d.trashed() == ["pack"], "once", 5, d.s)
        assert names(f"{d.trash}/files/pack") == ["deep", "pack1"] and names(f"{d.trash}/files/pack/deep") == ["pack2"]
        d.undo("Undone")
        wait_until(lambda: os.path.exists(f"{d.l}/pack/deep/pack2") and not d.trashed(), "and back", 5, d.s)
    print("[PASS] SR3. search results are copied, moved, trashed and packed by their names")


def test_stop(tmp: str) -> None:
    with Duop(tmp) as d:
        big = f"{d.l}/zz_big"
        with open(big, "wb") as f:
            f.truncate(64 << 30)                                       # a hole: no space taken, and minutes to read
        write(f"{d.l}/a.txt", "needle")
        d.seen("a.txt")
        find(d, text="needle")
        wait_for_text(d.s, "Esc", timeout=5)
        start = time.monotonic()
        d.s.send(KEY_ESC, wait=0.1)
        wait_for_text(d.s, "stopped", timeout=5)
        assert time.monotonic() - start < 3
        back(d)
        d.seen("zz_big")
    print("[PASS] SR4. Esc stops the search")


def test_archive(tmp: str) -> None:
    with Duop(tmp) as d:
        with zipfile.ZipFile(f"{d.l}/a.zip", "w") as z:
            z.writestr("member1", "x")
        d.seen("a.zip")
        d.s.send(HOME + KEY_DOWN + b"\r", wait=0.3)
        shown(d, "member1")
        for key in (FIND, FUZZY):
            d.s.send(key, wait=0.3)
            wait_for_text(d.s, "The search works in the folders")
            assert "member1" in left(d), left(d)
        d.s.send(KEY_DOWN + LINK, wait=0.3)
        wait_for_text(d.s, "link")
        d.s.send(KEY_ESC, wait=0.4)
        assert names(d.r) == [], names(d.r)
    print("[PASS] SR5. in an archive the search and links are refused, the pane stays")


def test_finder(tmp: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/zz/needle.txt")
        for i in range(2000):
            open(f"{d.l}/f{i:05}", "w").close()
        d.seen("f00000")
        d.s.send(FUZZY, wait=0.3)
        d.s.send(b"needle", wait=0.2)
        wait_for_text(d.s, "needle.txt")
        d.s.send(KEY_ESC, wait=0.4)
    print("[PASS] SR6. Alt+P sees more than 1024 entries")


def test_finder_large(tmp: str) -> None:
    with Duop(tmp) as d:
        for i in range(6000):
            os.makedirs(f"{d.l}/a{i % 20:02}/b{i:04}")
        write(f"{d.l}/zz/deep/er/needle.txt")
        d.s.send(b"\x12", wait=0.3)
        d.seen("zz")
        d.s.send(FUZZY + b"needle\r", wait=0)                          # in one go: the name is not there yet, or just so
        wait_until(lambda: "er/needle.txt" in d.s.vt.full_text() or "needle.txt" in left(d), "the name", 10, d.s)
        if "er/needle.txt" in d.s.vt.full_text():
            d.s.send(b"\r", wait=0.2)
        shown(d, "needle.txt", "deep/er")
        d.s.send(FUZZY + b"b0", wait=0)
        d.s.send(KEY_ESC, wait=0.3)                                    # and Esc ends it at any time
        wait_until(lambda: "Fuzzy Finder" not in d.s.vt.full_text(), "the window is gone", 5, d.s)
    print("[PASS] SR8. Alt+P is there at once in a large tree")


def test_diff(tmp: str) -> None:
    with Duop(tmp) as d:
        for i in range(300):
            write(f"{d.l}/f{i:03}", "same")
            write(f"{d.r}/f{i:03}", "same")
        write(f"{d.r}/f150", "same but longer")
        d.seen("f000")
        d.s.send(DIFF, wait=0.3)
        wait_until(lambda: d.s.vt.row_text(33).strip().split(": ")[-1].startswith("1"), "one difference", 5, d.s)
    print("[PASS] SR7. Alt+= compares all rows")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="duop_sr_") as tmp:
        for i, test in enumerate((test_reach, test_letters, test_results, test_stop, test_archive, test_finder, test_finder_large, test_diff), 1):
            test(f"{tmp}/sr{i}")
    print("SUCCESS: the searches see everything, and their results can be worked with")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
