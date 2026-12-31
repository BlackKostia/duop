#!/usr/bin/env python3
"""Files that somebody else adds, changes or takes away while Duop is at work are not lost, end to end.

NL1 F8, F2 and F6 act on the files their question named: when the file is gone by then, its neighbour stays; marks outlive a job that ends under the question
NL2 a move to another disk removes from the source only what it has copied: what was added or written to meanwhile stays, and Duop says so
NL3 the hex editor asks before it replaces what another program wrote (Ctrl+S) and before it drops edits (Esc)
"""

import os
import shutil
import tempfile

from fs_reliability_support import KEY_DOWN, KEY_ESC, KEY_F5, KEY_F6, KEY_F8, find_exdev_base, wait_for_text
from test_bg_tasks import wait_for_gone, wait_until
from test_undo_ui import CTRL_U, F2, UNDO, Duop, write

F3, CTRL_S, HOME, END = b"\x1bOR", b"\x13", b"\x1b[H", b"\x1b[F"


def names(path: str) -> list[str]:
    return sorted(os.listdir(path))


def fresh(d: Duop, *files: str) -> None:
    """these files alone in the left pane, the cursor on the first entry"""
    for n in names(d.l):
        os.unlink(f"{d.l}/{n}")
    for n in names(d.r):
        os.unlink(f"{d.r}/{n}")
    for n in files:
        write(f"{d.l}/{n}", n)
    d.seen(files[-1])
    d.s.send(HOME, wait=0.05)


def test_question(tmp: str) -> None:
    with Duop(tmp) as d:
        for key, text in ((KEY_F8, b"\r"), (F2, CTRL_U + b"renamed\r"), (KEY_F6, b"\r")):
            fresh(d, "a.txt", "b.txt", "c.txt")
            d.s.send(KEY_DOWN * 2 + key, wait=0.2)
            os.unlink(f"{d.l}/b.txt")
            d.s.drain(0.9)                                             # the pane would read the folder again in this time
            d.s.send(text, wait=0.3)
            wait_for_gone(d.s, "b.txt")                                # and does once the question is answered
            assert names(d.l) == ["a.txt", "c.txt"] and not names(d.r), (key, names(d.l), names(d.r))

        fresh(d, "a.txt", "b.txt", "c.txt", "d.txt")
        os.mkfifo(f"{d.l}/zz")                                         # its copy lasts until somebody writes into it
        d.seen("zz")
        d.s.send(END + KEY_F5, wait=0.2)
        d.s.send(b"\r", wait=0.8)
        d.s.send(KEY_ESC, wait=0.3)                                    # into the background
        d.s.send(HOME + KEY_DOWN + b" ", wait=0.1)
        d.s.send(b" ", wait=0.1)
        d.s.send(KEY_F8, wait=0.2)
        with open(f"{d.l}/zz", "w") as f:
            f.write("x")
        wait_until(lambda: names(d.r) == ["zz"], "the copy", sess=d.s)
        d.s.drain(0.6)
        d.s.send(b"\r", wait=0.1)
        wait_until(lambda: names(d.l) == ["c.txt", "d.txt", "zz"], f"the marked files go, no other: {names(d.l)}", sess=d.s)
    print("[PASS] NL1. a question is answered for the files it named")


def test_move(tmp: str, other: str) -> None:
    with Duop(tmp, right=other) as d:
        src, dst = f"{d.l}/tree", f"{d.r}/tree"
        for i in range(12):
            write(f"{src}/d{i}/file", "old\n")
            write(f"{src}/d{i}/more", "old\n")
            if i % 2:                                                  # a tmpfs lists them in the order they were made, or against it
                os.mkfifo(f"{src}/p{i}")
        pipes = [f"{src}/p{i}" for i in range(1, 12, 2)]

        def waits() -> str | None:                                     # the pipe the copy stands at
            for p in pipes:
                try:
                    os.close(os.open(p, os.O_WRONLY | os.O_NONBLOCK))
                    return p
                except OSError:
                    pass
            return None

        def copied() -> list[str]:
            return [n for n in names(dst) if n[0] == "d" and len(names(f"{dst}/{n}")) == 2] if os.path.isdir(dst) else []

        d.seen("tree")
        d.s.send(HOME + KEY_DOWN + KEY_F6, wait=0.2)
        d.s.send(b"\r", wait=0.2)
        while len(copied()) < 2:                                       # opening the pipe lets the copy go on
            p = waits()
            if p:
                pipes.remove(p)
            d.s.drain(0.1)
        d.s.drain(0.3)
        one, two = copied()[:2]
        assert os.path.isdir(f"{src}/{one}"), "the move is not over"
        write(f"{src}/{one}/added", "new\n")
        with open(f"{src}/{two}/file", "a") as f:
            f.write("written to\n")
        os.makedirs(f"{src}/{two}/folder")
        for _ in range(100):
            if not pipes:
                break
            p = waits()
            if p:
                pipes.remove(p)
            d.s.drain(0.05)
        wait_for_text(d.s, "Not all was moved", timeout=10)
        left = sorted(os.path.relpath(os.path.join(r, n), src) for r, ds, fs in os.walk(src) for n in ds + fs)
        assert left == sorted([one, f"{one}/added", two, f"{two}/file", f"{two}/folder"]), left
        assert open(f"{src}/{two}/file").read() == "old\nwritten to\n"
        assert all(open(f"{dst}/d{i}/{n}").read() == "old\n" for i in range(12) for n in ("file", "more")), "the copy is whole"
        d.s.send(UNDO, wait=1.0)                                       # half a move: neither side is taken away
        assert open(f"{src}/{two}/file").read() == "old\nwritten to\n" and names(f"{src}/{one}") == ["added"], names(f"{src}/{one}")
        assert all(open(f"{dst}/d{i}/{n}").read() == "old\n" for i in range(12) for n in ("file", "more")), "Ctrl+Z keeps the only copy"
    print("[PASS] NL2. a move to another disk leaves what was added or changed meanwhile")


def test_hex(tmp: str) -> None:
    stale, close = "changed by another program", "Save the changes?"
    with Duop(tmp) as d:
        path = write(f"{d.l}/f.bin", b"AAAA")

        def content() -> bytes:
            with open(path, "rb") as f:
                return f.read()

        def view() -> None:
            d.s.send(HOME + KEY_DOWN + F3, wait=0.3)
            d.s.send(b"h", wait=0.1)
            d.s.send(b"e", wait=0.1)
            d.s.send(b"42", wait=0.1)

        d.seen("f.bin")
        view()
        d.s.send(CTRL_S, wait=0.2)
        assert content() == b"BAAA", "nobody else was there: no question"
        with open(path, "ab") as f:
            f.write(b"NEW")
        d.s.send(b"43" + CTRL_S, wait=0.1)
        wait_for_text(d.s, stale)
        assert content() == b"BAAANEW"
        d.s.send(KEY_ESC, wait=0.2)
        wait_for_gone(d.s, stale)
        assert content() == b"BAAANEW"
        d.s.send(CTRL_S, wait=0.1)
        wait_for_text(d.s, stale)
        d.s.send(b"\r", wait=0.2)
        wait_until(lambda: content() == b"BCAA", "replaced, as answered", sess=d.s)

        d.s.send(b"44", wait=0.1)
        d.s.send(KEY_ESC, wait=0.2)
        wait_for_text(d.s, close)
        d.s.send(KEY_ESC, wait=0.2)                                    # go on
        wait_for_gone(d.s, close)
        d.s.send(b"\x1b[21~", wait=0.2)
        wait_for_text(d.s, close)
        d.s.send(b"n", wait=0.2)
        wait_for_gone(d.s, "00000000:")
        assert content() == b"BCAA", "dropped, as answered"

        view()
        d.s.send(KEY_ESC, wait=0.2)
        wait_for_text(d.s, close)
        with open(path, "ab") as f:
            f.write(b"+")
        d.s.send(b"\r", wait=0.2)                                      # save, but it changed: one more question
        wait_for_text(d.s, stale)
        d.s.send(b"\r", wait=0.2)
        wait_for_gone(d.s, "00000000:")
        assert content() == b"BCAA", content()
    print("[PASS] NL3. the hex editor asks before it replaces or drops anything")


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="duop_nl_") as t:
        for i, test in enumerate((test_question, test_hex)):
            os.makedirs(f"{t}/{i}")
            test(f"{t}/{i}")
        base = find_exdev_base(os.stat(t).st_dev)
        if not base:
            print("[SKIP] NL2. no second file system")
            return
        other = tempfile.mkdtemp(prefix="duop_nl_", dir=base)
        try:
            os.makedirs(f"{t}/m")
            test_move(f"{t}/m", other)
        finally:
            shutil.rmtree(other, ignore_errors=True)
    print("ALL NO-LOSS TESTS PASSED.")


if __name__ == "__main__":
    main()
