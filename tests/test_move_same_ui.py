#!/usr/bin/env python3
"""F6 onto a name that already leads to the same file (src/fs/file_ops_delete.c): rename(2) does nothing there and reports success.

MO1 a hard link in the other pane: Duop says that both are the same, and both names are still there; an ordinary move of a file with several names, and of a directory, still works
"""

import os
import tempfile

from fs_reliability_support import KEY_F6, clear_filter, focus_by_filter
from test_bg_tasks import wait_for_gone, wait_until
from test_undo_ui import Duop, write

SAME = "Source and destination are the same"


def move(d: Duop, name: str) -> None:
    d.seen(name)
    focus_by_filter(d.s, name)
    d.s.send(KEY_F6, wait=0.2)
    d.s.send(b"\r", wait=0.2)


def test_same(tmp: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/linked.txt", "data")
        os.link(f"{d.l}/linked.txt", f"{d.r}/linked.txt")
        move(d, "linked.txt")
        wait_until(lambda: SAME in d.s.vt.full_text(), SAME, sess=d.s)
        assert os.listdir(d.l) == os.listdir(d.r) == ["linked.txt"], (os.listdir(d.l), os.listdir(d.r))
        clear_filter(d.s)
        wait_for_gone(d.s, "filter:")
        os.rename(f"{d.r}/linked.txt", f"{d.r}/second.txt")            # now it is a move of one name of two
        move(d, "linked.txt")
        wait_until(lambda: not os.listdir(d.l), "the move", sess=d.s)
        assert sorted(os.listdir(d.r)) == ["linked.txt", "second.txt"], os.listdir(d.r)
        clear_filter(d.s)
        wait_for_gone(d.s, "filter:")
        os.makedirs(f"{d.l}/folder/in")
        move(d, "folder")
        wait_until(lambda: os.path.isdir(f"{d.r}/folder/in"), "the move of a folder", sess=d.s)
    print("[PASS] MO1. a move onto another name of the same file says so and keeps both; ordinary moves work")


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="duop_mo_") as d:
        test_same(d)
    print("ALL SAME-FILE MOVE TESTS PASSED.")


if __name__ == "__main__":
    main()
