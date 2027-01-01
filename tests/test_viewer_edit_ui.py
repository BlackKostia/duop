#!/usr/bin/env python3
"""F3 and F4 in the real interface: the cursor of the byte editor, copies that cannot be changed, long lines, files of /proc, $EDITOR with options.

VE1 the byte under the cursor is marked; PageDown, End, Up and the wheel take the cursor along, and a digit goes where the mark is
VE2 a member of an archive is not edited: the viewer says why, and nothing changes
VE3 Left and Right show the rest of a long line, letters of two and three bytes whole; Home goes back
VE4 F3 and F4 show what a file of /proc says, though its size is 0
VE5 $EDITOR may be a command with options, a path with a space, or both in quotes
"""

import os
import tempfile
import zipfile

from fs_reliability_support import KEY_DOWN, KEY_ESC, wait_for_text
from test_list_changes_ui import has, keys, until, zipped
from test_undo_ui import CTRL_U, Duop, write

F3, F4, PGDN, UP, LEFT, RIGHT, HOME, END = b"\x1b[13~", b"\x1b[14~", b"\x1b[6~", b"\x1b[A", b"\x1b[D", b"\x1b[C", b"\x1b[H", b"\x1b[F"
SAVE, GOTO = b"\x13", b"\x07"


def byte_rows(d: Duop) -> list[int]:
    """the offsets on the screen"""
    out = []
    for y in range(3, 32):
        text = d.s.vt.row_text(y)[3:].strip("│ ")
        if text[8:9] == ":":
            out.append(int(text[:8], 16))
    return out


def test_cursor(tmp: str) -> None:
    with Duop(tmp) as d:
        path = write(f"{d.l}/a.bin", bytes(range(256)) * 16)
        d.seen("a.bin")
        want = bytearray(bytes(range(256)) * 16)

        def put(at: int, digits: bytes, value: int) -> None:
            keys(d, digits)
            want[at] = value
            row = at & ~15
            assert row in byte_rows(d), (hex(at), [hex(x) for x in byte_rows(d)])

        keys(d, KEY_DOWN, F3)
        until(d, lambda: byte_rows(d)[:1] == [0], "the bytes")
        seen = len(byte_rows(d))
        keys(d, b"e", PGDN)
        put((seen - 1) * 16, b"ff", 0xFF)
        keys(d, END)
        put(4095, b"00", 0)
        keys(d, UP)
        put(4095 - 16, b"11", 0x11)
        keys(d, HOME)
        put(0, b"ab", 0xAB)
        for _ in range(20):
            keys(d, b"\x1b[<65;20;10M", wait=0.02)                     # the wheel: the cursor comes along
        until(d, lambda: byte_rows(d)[0] >= 480, "the wheel scrolls")
        at = byte_rows(d)[0] + 1                                       # it stood on byte 1 of its row
        put(at, b"77", 0x77)
        keys(d, SAVE, KEY_ESC)
        until(d, lambda: open(path, "rb").read() == bytes(want), "only the bytes under the cursor changed")
    print("[PASS] VE1. the cursor of the byte editor is always on the screen")


def test_copy(tmp: str) -> None:
    with Duop(tmp) as d:
        zipped(f"{d.l}/a.zip", f1="\0abc")
        d.seen("a.zip")
        keys(d, KEY_DOWN + b"\r", KEY_DOWN, F3, b"e")
        wait_for_text(d.s, "cannot be changed")
        keys(d, b"ffff", SAVE, KEY_ESC)
        until(d, lambda: has(d, "f1"), "the viewer closes without a question")
        assert zipfile.ZipFile(f"{d.l}/a.zip").read("f1") == b"\0abc"
    print("[PASS] VE2. a copy is not edited")


def test_long(tmp: str) -> None:
    with Duop(tmp, lang="uk") as d:
        text = "початок " + "слово 漢字 " * 300 + "КІНЕЦЬ"
        write(f"{d.l}/a.txt", text + "\nshort\n")
        d.seen("a.txt")
        keys(d, KEY_DOWN, F3)
        until(d, lambda: "початок" in d.s.vt.full_text(), "the text")
        first = d.s.vt.row_text(3)
        for _ in range(120):
            if "КІНЕЦЬ" in d.s.vt.row_text(3):
                break
            keys(d, RIGHT, wait=0.03)
            assert "\ufffd" not in d.s.vt.row_text(3), d.s.vt.row_text(3)
        assert "КІНЕЦЬ" in d.s.vt.row_text(3) and "short" not in d.s.vt.row_text(4), d.s.vt.full_text()
        stop = d.s.vt.row_text(3)
        keys(d, RIGHT, RIGHT)
        assert d.s.vt.row_text(3) == stop, "the view stops at the end of the line"
        keys(d, LEFT)
        assert d.s.vt.row_text(3) != stop
        keys(d, HOME)
        until(d, lambda: d.s.vt.row_text(3) == first, "the beginning of the lines again")
        keys(d, KEY_ESC)
    print("[PASS] VE3. Left and Right in the viewer")


def test_proc(tmp: str) -> None:
    with Duop(tmp) as d:
        keys(d, GOTO, CTRL_U + b"/proc/sys/kernel\r")
        until(d, lambda: has(d, "acct"), "/proc/sys/kernel")
        keys(d, b"/", b"ostype\r", KEY_DOWN)
        until(d, lambda: has(d, "ostype") and not has(d, "acct"), "the filter")
        for key in (F3, F4):
            keys(d, key)
            wait_for_text(d.s, "Linux")
            keys(d, KEY_ESC)
            until(d, lambda: has(d, "ostype"), "closed")
    print("[PASS] VE4. files of /proc")


def test_editor(tmp: str) -> None:
    script = write(f"{tmp}/my ed/ed", f'#!/bin/sh\nfor a; do echo "<$a>"; done > "{tmp}/log"\n', 0o755)
    write(f"{tmp}/plain", open(script).read(), 0o755)
    was = os.environ.get("EDITOR")
    try:
        for i, (editor, before) in enumerate(((f"{tmp}/plain --wait -n", ["--wait", "-n"]), (script, []), (f"'{script}' -w", ["-w"]))):
            os.environ["EDITOR"] = editor
            with Duop(f"{tmp}/{i}") as d:
                write(f"{d.l}/a $b")
                d.seen("a $b")
                keys(d, KEY_DOWN, F4)
                until(d, lambda: os.path.exists(f"{tmp}/log") and open(f"{tmp}/log").read().endswith("b>\n"), f"{editor} ran")
                assert open(f"{tmp}/log").read().split("\n")[:-1] == [f"<{a}>" for a in (*before, f"{d.l}/a $b")]
                os.unlink(f"{tmp}/log")
    finally:
        os.environ.pop("EDITOR")
        if was is not None:
            os.environ["EDITOR"] = was
    print("[PASS] VE5. $EDITOR with options")


def main() -> None:
    os.environ.pop("EDITOR", None)
    for test in (test_cursor, test_copy, test_long, test_proc, test_editor):
        with tempfile.TemporaryDirectory(prefix="duop_view_") as tmp:
            test(tmp)
    print("OK: viewer and editors")


if __name__ == "__main__":
    main()
