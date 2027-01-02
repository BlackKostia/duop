#!/usr/bin/env python3
"""The Drop Stack on real processes through a pty (src/app/app_stack.c, app_stack_task.c, src/fs/drop_stack*.c).

DU1 files of three folders go on the stack (Alt+X, marked or under the cursor); the badge counts them; Alt+Z lists them with their folders;
    Alt+X again takes an entry off; Alt+Z (or "..") returns to the real folder; the folder's own listing is intact afterwards
DU2 F5 on all of them copies from every folder, one job after another, conflicts of equal names are asked about and none is lost
DU3 F6 moves them: the stack is empty afterwards;  F8 deletes a folder and a file inside it (both on the stack) without an error
DU4 a file that vanished stays listed as missing and is skipped with a report; the others are copied
DU5 Alt+F5 packs entries with a common folder (paths relative to it, so equal names stay apart); without one it says so
DU6 F3, F2 and Alt+I work on an entry by its real path; the stack follows a rename; bulk rename is refused; Alt+Shift+X empties the stack
DU7 the same badge and messages in Ukrainian; inside an archive Alt+X explains itself
"""

import os
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_bg_tasks import (BINARY, KEY_DOWN, KEY_ESC, KEY_F5, KEY_F6, KEY_F8, ROWS, focus_by_filter, wait_for_gone, wait_for_text,  # noqa: E402
                           wait_until)
from test_pty import PtySession  # noqa: E402

ALT_X, ALT_SHIFT_X, ALT_Z, ALT_B, ALT_I, ALT_F5 = b"\x1bx", b"\x1bX", b"\x1bz", b"\x1bb", b"\x1bi", b"\x1b[15;3~"
F2, F3, BACK, ENTER, ALL = b"\x1bOQ", b"\x1bOR", b"\x7f", b"\r", b"*"


class Env:
    """left/{one,two,three} with files, an empty right; the active pane is left/"""

    def __init__(self, tmp: str, files: dict[str, str], lang: str = "en"):
        self.left, self.right = os.path.join(tmp, "l"), os.path.join(tmp, "r")
        os.makedirs(self.right)
        for name, text in files.items():
            os.makedirs(os.path.dirname(os.path.join(self.left, name)), exist_ok=True)
            with open(os.path.join(self.left, name), "w") as f:
                f.write(text)
        self.s = PtySession(BINARY, ["--lang", lang, self.left, self.right], cols=150, rows=ROWS, extra_env={"HOME": tmp})
        self.s.drain(0.3)

    def push(self, folder: str, name: str) -> None:
        focus_by_filter(self.s, folder)
        self.s.send(ENTER, wait=0.12)
        focus_by_filter(self.s, name)
        self.s.send(ALT_X, wait=0.12)
        self.s.send(KEY_ESC, wait=0.08)
        self.s.send(BACK, wait=0.12)

    def text(self) -> str:
        return self.s.vt.full_text()

    def read(self, rel: str) -> str:
        with open(os.path.join(self.right, rel)) as f:
            return f.read()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        try:
            os.kill(self.s.pid, 9)
            os.waitpid(self.s.pid, 0)
            os.close(self.s.master)
        except OSError:
            pass


THREE = {"one/a.txt": "A\n", "two/b.txt": "BB\n", "three/c.txt": "CCC\n", "one/keep.txt": "k\n"}


def push_three(e: Env) -> None:
    for i, (folder, name) in enumerate((("one", "a.txt"), ("two", "b.txt"), ("three", "c.txt"))):
        e.push(folder, name)
        wait_for_text(e.s, f"[Stack: {i + 1}]")


def test_collect(tmp: str) -> None:
    with Env(tmp, THREE) as e:
        push_three(e)
        e.s.send(ALT_Z, wait=0.2)
        wait_for_text(e.s, "[Stack]")
        for folder, name in (("one", "a.txt"), ("two", "b.txt"), ("three", "c.txt")):
            assert f"{name}  {os.path.join(e.left, folder)}"[:40] in e.text(), e.text()
        assert "keep.txt" not in e.text()
        e.s.send(ALT_X, wait=0.2)                                          # the first entry (one/a.txt) off
        wait_for_text(e.s, "[Stack: 2]")
        assert "a.txt" not in e.text(), e.text()
        e.s.send(ALT_Z, wait=0.2)
        wait_for_gone(e.s, "[Stack]")
        assert "three" in e.text() and "b.txt" not in e.text(), e.text()
        focus_by_filter(e.s, "one")
        e.s.send(ENTER, wait=0.15)
        wait_for_text(e.s, "keep.txt")
        e.s.send(ALT_Z, wait=0.2)
        wait_for_text(e.s, "[Stack]")
        e.s.send(BACK, wait=0.2)
        wait_for_text(e.s, "keep.txt")
        e.s.send(b"*", wait=0.1)
        e.s.send(ALT_X, wait=0.2)                                          # both files of the folder at once
        wait_for_text(e.s, "[Stack: 4]")
        wait_for_text(e.s, "Added to the stack: 2")
        e.s.send(ALT_X, wait=0.2)
        wait_for_text(e.s, "Removed from the stack: 2")
    print("[PASS] DU1. Alt+X collects from three folders, the badge counts, Alt+Z shows them and goes back, a second Alt+X takes them off")


def test_copy(tmp: str) -> None:
    with Env(tmp, {**THREE, "two/a.txt": "other a\n"}) as e:
        push_three(e)
        e.push("two", "a.txt")
        e.s.send(ALT_Z, wait=0.2)
        e.s.send(ALL, wait=0.1)
        e.s.send(KEY_F5, wait=0.15)
        wait_for_text(e.s, "Copy")
        assert e.right in e.text()
        e.s.send(ENTER, wait=0.2)
        wait_for_text(e.s, "File Conflict")                                # a.txt of the second folder
        e.s.send(b"r", wait=0.2)                                           # keep both
        wait_until(lambda: len(os.listdir(e.right)) == 4, "four files are copied", 6.0, e.s)
        wait_until(lambda: sorted(e.read(n) for n in os.listdir(e.right)) == sorted(["A\n", "BB\n", "CCC\n", "other a\n"]), "every content is there", 4.0, e.s)
        wait_for_text(e.s, "[Stack: 4]")
    print("[PASS] DU2. F5 copies the entries of every folder; equal names raise the usual conflict and none is lost")


def test_move_delete(tmp: str) -> None:
    with Env(os.path.join(tmp, "m"), THREE) as e:
        push_three(e)
        e.s.send(ALT_Z, wait=0.2)
        e.s.send(ALL, wait=0.1)
        e.s.send(KEY_F6, wait=0.15)
        wait_for_text(e.s, "Move")
        e.s.send(ENTER, wait=0.2)
        wait_until(lambda: sorted(os.listdir(e.right)) == ["a.txt", "b.txt", "c.txt"], "all are moved", 5.0, e.s)
        wait_for_gone(e.s, "[Stack: ")
        assert not os.path.exists(os.path.join(e.left, "one/a.txt")) and os.path.exists(os.path.join(e.left, "one/keep.txt"))
    with Env(os.path.join(tmp, "d"), THREE) as e:
        push_three(e)
        focus_by_filter(e.s, "one")
        e.s.send(ALT_X, wait=0.15)                                         # the folder of a.txt, which is there too
        e.s.send(KEY_ESC, wait=0.1)
        wait_for_text(e.s, "[Stack: 4]")
        e.s.send(ALT_Z, wait=0.2)
        e.s.send(ALL, wait=0.1)
        e.s.send(KEY_F8, wait=0.15)
        wait_for_text(e.s, "Confirm Delete")
        e.s.send(ENTER, wait=0.2)
        wait_until(lambda: sorted(os.listdir(e.left)) == ["three", "two"] and not os.listdir(os.path.join(e.left, "two")), "all are deleted", 5.0, e.s)
        wait_for_gone(e.s, "[Stack: ")
        assert "Deleted successfully" in e.text(), e.text()
    with Env(os.path.join(tmp, "n"), THREE) as e:
        e.push("one", "a.txt")
        focus_by_filter(e.s, "one")
        e.s.send(ALT_X, wait=0.15)
        e.s.send(KEY_ESC, wait=0.1)
        e.s.send(ALT_Z, wait=0.2)
        e.s.send(ALL, wait=0.1)
        e.s.send(KEY_F6, wait=0.15)
        e.s.send(ENTER, wait=0.2)
        wait_until(lambda: os.path.exists(os.path.join(e.right, "one/keep.txt")), "the folder is moved", 5.0, e.s)
        wait_for_gone(e.s, "[Stack: ")
        assert os.listdir(e.right) == ["one"] and sorted(os.listdir(os.path.join(e.right, "one"))) == ["a.txt", "keep.txt"]
        wait_for_text(e.s, "Moved successfully")
    print("[PASS] DU3. F6 and F8 empty the stack of what they took; a file below a deleted folder of the stack is no error")


def test_vanished(tmp: str) -> None:
    with Env(tmp, THREE) as e:
        push_three(e)
        os.unlink(os.path.join(e.left, "two/b.txt"))
        e.s.send(ALT_Z, wait=0.2)
        wait_for_text(e.s, "b.txt  /")
        e.s.send(ALL, wait=0.1)
        e.s.send(KEY_F5, wait=0.15)
        e.s.send(ENTER, wait=0.2)
        wait_until(lambda: sorted(os.listdir(e.right)) == ["a.txt", "c.txt"], "the others are copied", 5.0, e.s)
        wait_for_text(e.s, "[Stack: 3]")
        focus_by_filter(e.s, "b.txt")
        e.s.send(KEY_F5, wait=0.15)
        e.s.send(ENTER, wait=0.2)
        wait_for_text(e.s, "Skipped, no longer there: 1")
    print("[PASS] DU4. a file that vanished stays listed and is skipped with a report; the others are copied")


def test_pack(tmp: str) -> None:
    with Env(tmp, {"one/same.txt": "first\n", "two/same.txt": "second\n"}) as e:
        e.push("one", "same.txt")
        e.push("two", "same.txt")
        e.s.send(ALT_Z, wait=0.2)
        e.s.send(ALL, wait=0.1)
        e.s.send(ALT_F5, wait=0.3)
        wait_for_text(e.s, os.path.join(e.right, "l.tar.zst"))
        e.s.send(BACK * 7 + b"zip", wait=0.2)
        e.s.send(ENTER, wait=0.3)
        out = os.path.join(e.right, "l.zip")
        wait_until(lambda: os.path.exists(out), "the archive appears", 5.0, e.s)
        with zipfile.ZipFile(out) as z:
            assert {n: z.read(n) for n in z.namelist()} == {"one/same.txt": b"first\n", "two/same.txt": b"second\n"}
        e.s.send(ALT_Z, wait=0.2)                                          # an entry of another tree: no folder but / holds both
        e.s.send(b"\x07", wait=0.2)
        e.s.send(BACK * (len(e.left) + 2) + b"/etc\r", wait=0.3)
        focus_by_filter(e.s, "hostname")
        e.s.send(ALT_X, wait=0.15)
        wait_for_text(e.s, "[Stack: 3]")
        e.s.send(ALT_Z, wait=0.2)
        e.s.send(ALL, wait=0.1)
        e.s.send(ALT_F5, wait=0.3)
        wait_for_text(e.s, "share no common folder")
    print("[PASS] DU5. Alt+F5 packs with paths relative to the common folder, equal names stay apart; without a common folder it says so")


def test_single_commands(tmp: str) -> None:
    with Env(tmp, {"one/a.txt": "content of a\n", "two/b.txt": "b\n"}) as e:
        e.push("one", "a.txt")
        e.push("two", "b.txt")
        e.s.send(ALT_Z, wait=0.2)
        e.s.send(F3, wait=0.3)
        wait_for_text(e.s, "content of a")
        e.s.send(KEY_ESC, wait=0.2)
        e.s.send(ALT_I, wait=0.3)
        wait_for_text(e.s, "SHA256")
        e.s.send(b"q", wait=0.2)
        e.s.send(ALT_B, wait=0.2)
        wait_for_text(e.s, "Not available in the stack")
        e.s.send(F2, wait=0.2)
        wait_for_text(e.s, "Rename")
        e.s.send(BACK * 5 + b"new.txt\r", wait=0.3)
        wait_until(lambda: os.path.exists(os.path.join(e.left, "one/new.txt")), "the file is renamed in its own folder", 3.0, e.s)
        wait_for_text(e.s, "new.txt  /")
        wait_for_text(e.s, "[Stack: 2]")
        e.s.send(KEY_DOWN, wait=0.1)
        e.s.send(ENTER, wait=0.3)                                          # Enter goes to the file in its folder
        wait_for_gone(e.s, "[Stack]")
        e.s.send(ALT_SHIFT_X, wait=0.2)
        wait_for_text(e.s, "The stack is emptied")
        wait_for_gone(e.s, "[Stack: ")
        e.s.send(ALT_Z, wait=0.2)
        wait_for_text(e.s, "The stack is empty: Alt+X")
        assert sorted(os.listdir(os.path.join(e.left, "two"))) == ["b.txt"]
    print("[PASS] DU6. F3, Alt+I and F2 reach the real file, the stack follows the rename, bulk rename is refused, Alt+Shift+X empties the stack")


def test_ukrainian_and_archive(tmp: str) -> None:
    with Env(tmp, {"one/a.txt": "a\n"}, lang="uk") as e:
        with zipfile.ZipFile(os.path.join(e.left, "z.zip"), "w") as z:
            z.writestr("inner.txt", "x")
        e.push("one", "a.txt")
        wait_for_text(e.s, "[Стек: 1]")
        wait_for_text(e.s, "Додано до стеку: 1")
        e.s.send(b"\x12", wait=0.3)
        focus_by_filter(e.s, "z.zip")
        e.s.send(ENTER, wait=0.3)
        e.s.send(KEY_ESC, wait=0.1)                                        # the filter stays inside the archive: off
        wait_for_text(e.s, "inner.txt")
        e.s.send(KEY_DOWN, wait=0.1)
        e.s.send(ALT_X, wait=0.2)
        wait_for_text(e.s, "У стеку лише файли цього комп")
        e.s.send(ALT_Z, wait=0.2)
        wait_for_text(e.s, "inner.txt")
    print("[PASS] DU7. Ukrainian badge and messages; inside an archive Alt+X and Alt+Z explain themselves")


def main() -> None:
    for test in (test_collect, test_copy, test_move_delete, test_vanished, test_pack, test_single_commands, test_ukrainian_and_archive):
        with tempfile.TemporaryDirectory(prefix="dsu_") as tmp:
            test(tmp)
    print("ALL DROP STACK UI TESTS PASSED.")


if __name__ == "__main__":
    main()
