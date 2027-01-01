#!/usr/bin/env python3
"""Delete with marked entries: they go to the trash as one job, whatever the cursor is on, and one Ctrl+Z brings all of them back.

TM1 four of five entries, files and a folder; the one under the cursor is not marked and stays; names that are in the trash already get new ones
TM2 the trash on another file system: the same, through a copy
TM3 the job ends at an entry that cannot go, as a copy does, and says so; Ctrl+Z brings back what had gone
TM4 without marks Delete takes the entry under the cursor, as before
"""

import os
import tempfile

from fs_reliability_support import KEY_DOWN, find_exdev_base, wait_for_text
from test_bg_tasks import wait_until
from test_undo_ui import Duop, snap, write

HOME, DELETE, MARK = b"\x1b[H", b"\x1b[3~", b" "


def names(path: str) -> list[str]:
    return sorted(os.listdir(path))


def trashed(d: Duop) -> list[str]:
    """the entries of the trash, each with its .trashinfo"""
    got = names(f"{d.trash}/files")
    assert got == sorted(n.removesuffix(".trashinfo") for n in names(f"{d.trash}/info")), (got, names(f"{d.trash}/info"))
    return got


def fill(d: Duop) -> dict:
    write(f"{d.l}/a_dir/in/deep.txt", "deep")
    for c in "bcde":
        write(f"{d.l}/{c}", c * 3)
    d.seen("e")
    return snap(d.l)


def marks(d: Duop) -> None:
    """a_dir, b, c and d; the cursor is on e after that"""
    d.s.send(HOME + KEY_DOWN + MARK * 4, wait=0.2)


def round_trip(d: Duop) -> None:
    before = fill(d)
    marks(d)
    d.s.send(DELETE, wait=0.2)
    wait_until(lambda: names(d.l) == ["e"], "the marked ones are gone", 10, d.s)
    d.s.drain(0.5)
    assert len(trashed(d)) >= 4
    d.undo("Undone")
    wait_until(lambda: names(d.l) == ["a_dir", "b", "c", "d", "e"], "one Ctrl+Z", 10, d.s)
    assert snap(d.l) == before, (snap(d.l), before)


def test_marks(tmp: str) -> None:
    with Duop(tmp) as d:
        round_trip(d)
        assert trashed(d) == [], trashed(d)
        write(f"{d.trash}/files/b", "older")
        write(f"{d.trash}/info/b.trashinfo", "[Trash Info]\nPath=/gone/b\nDeletionDate=2026-01-01T00:00:00\n")
        round_trip(d)
        assert trashed(d) == ["b"] and open(f"{d.trash}/files/b").read() == "older", trashed(d)
    print("[PASS] TM1. all marked entries go to the trash, one Ctrl+Z brings them back")


def test_other_disk(tmp: str, other: str) -> None:
    d = Duop(tmp)
    d.home, d.trash = f"{other}/home", f"{other}/home/.local/share/Trash"
    os.makedirs(d.home)
    with d:
        round_trip(d)
        assert trashed(d) == [], trashed(d)
    print("[PASS] TM2. the trash on another file system")


def test_refused(tmp: str) -> None:
    with Duop(tmp) as d:
        before = fill(d)
        marks(d)
        os.rename(f"{d.l}/c", f"{d.l}/../c_elsewhere")                 # not there any more when its turn comes
        d.s.send(DELETE, wait=0.2)
        wait_until(lambda: names(d.l) == ["d", "e"], "two are gone", 10, d.s)
        wait_for_text(d.s, "not found")
        assert trashed(d) == ["a_dir", "b"], trashed(d)
        d.undo("Undone")
        wait_until(lambda: names(d.l) == ["a_dir", "b", "d", "e"], "both are back", 10, d.s)
        os.rename(f"{d.l}/../c_elsewhere", f"{d.l}/c")
        assert snap(d.l) == before
    print("[PASS] TM3. an entry that cannot go is told, what had gone comes back")


def test_cursor(tmp: str) -> None:
    with Duop(tmp) as d:
        before = fill(d)
        d.s.send(HOME + KEY_DOWN * 2, wait=0.1)
        d.s.send(DELETE, wait=0.2)
        wait_until(lambda: names(d.l) == ["a_dir", "c", "d", "e"], "b is gone", 5, d.s)
        d.s.drain(0.3)
        d.undo("Undone")
        wait_until(lambda: "b" in names(d.l), "b is back", 5, d.s)
        assert snap(d.l) == before
    print("[PASS] TM4. without marks the entry under the cursor")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="duop_tm_") as tmp:
        test_marks(f"{tmp}/tm1")
        base = find_exdev_base(os.stat(tmp).st_dev)
        if base:
            with tempfile.TemporaryDirectory(prefix="duop_tm_", dir=base) as other:
                test_other_disk(f"{tmp}/tm2", other)
        else:
            print("[SKIP] TM2. no second file system")
        test_refused(f"{tmp}/tm3")
        test_cursor(f"{tmp}/tm4")
    print("SUCCESS: Delete takes what is marked")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
