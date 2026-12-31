#!/usr/bin/env python3
"""Ctrl+Z after a single rename (F2, src/fs/trash_undo.c), end to end.

UN10 the same file comes back at once, whatever was written into it; a file that was replaced since is named first and stays, the next Ctrl+Z
renames it all the same (editors replace a file when they save it); a name that is taken stays taken
"""

import os
import tempfile

from fs_reliability_support import clear_filter, focus_by_filter
from test_bg_tasks import wait_for_gone, wait_until
from test_undo_ui import CTRL_U, F2, UNDO, Duop, write


def test_rename_replaced(tmp: str) -> None:
    def there() -> dict[str, str]:
        return {n: open(f"{d.l}/{n}").read() for n in os.listdir(d.l)}

    def other_file(text: str) -> None:                                 # as an editor saves, or somebody who puts a file of his own there
        write(f"{d.l}/.new", text)
        os.rename(f"{d.l}/.new", f"{d.l}/new.txt")

    with Duop(tmp) as d:
        write(f"{d.l}/old.txt", "mine")
        for how in ("written into", "replaced", "replaced twice", "in the way"):
            d.seen("old.txt")
            focus_by_filter(d.s, "old.txt")
            d.s.send(F2, wait=0.1)
            d.s.send(CTRL_U + b"new.txt\r", wait=0.2)
            wait_until(lambda: os.listdir(d.l) == ["new.txt"], "the new name", sess=d.s)
            clear_filter(d.s)
            wait_for_gone(d.s, "filter:")
            text = how
            if how == "written into":                                  # the same file: nothing to ask
                with open(f"{d.l}/new.txt", "w") as f:
                    f.write(text)
            for again in range({"written into": 0, "replaced": 1, "replaced twice": 2, "in the way": 1}[how]):
                text = f"{how} {again}"
                other_file(text)
                d.undo("Replaced since then")
                assert there() == {"new.txt": text}, (how, again, there())
                d.s.send(b"\x12", wait=0.05)                           # the status line is free again for the next answer
                wait_for_gone(d.s, "Replaced since then")
            if how == "in the way":                                    # asked and answered: the name is taken, nothing is overwritten
                write(f"{d.l}/old.txt", "another")
                d.s.send(UNDO, wait=0.3)
                assert there() == {"new.txt": text, "old.txt": "another"}, there()
                os.unlink(f"{d.l}/old.txt")
            d.undo("Undone")
            assert there() == {"old.txt": text}, (how, there())
            d.s.send(b"\x12", wait=0.05)
            wait_for_gone(d.s, "Undone")
        d.undo("Nothing to undo")
    print("[PASS] UN10. a rename: a file that was replaced since is named first, the next Ctrl+Z renames it all the same")


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="duop_un_") as d:
        test_rename_replaced(d)
    print("ALL UNDO RENAME TESTS PASSED.")


if __name__ == "__main__":
    main()
