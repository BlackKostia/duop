#!/usr/bin/env python3
"""The lists of a search and of the Drop Stack while files change under them, and an archive in the other pane, in the real interface.

LC1 search results stay on show after Delete, a change by another program and Ctrl+R; the next Delete takes the next hit; Ctrl+Z brings one back into the list
LC2 F2 renames a hit in its own folder, whatever the folder of the search; the list shows the new name, Ctrl+Z the old one
LC3 Alt+B renames the hits in their own folders, a folder after what lies in it
LC4 an entry of the stack or of a search that cannot be opened leaves the list as it is
LC5 F6 and a copy of the stack never offer the archive file of the other pane as the target; F5 adds to it
LC6 nothing new inside an archive: F7 and Ctrl+N say why; its title is not that of a search
"""

import os
import tempfile
import zipfile

from fs_reliability_support import KEY_DOWN, KEY_ESC, KEY_F5, KEY_F6, wait_for_text
from test_bg_tasks import wait_until
from test_undo_ui import CTRL_N, CTRL_U, F2, F7, UNDO, Duop, write

FIND, DELETE, HOME, BULK, STACK, SHOW_STACK, REFRESH = b"\x06", b"\x1b[3~", b"\x1b[H", b"\x1bb", b"\x1bx", b"\x1bz", b"\x12"


def rows(d: Duop, x0: int = 2, x1: int = 58) -> list[str]:
    """the rows of a pane, blanks squeezed"""
    return [" ".join(r[x0:x1].split()) for r in d.s.vt.full_text().split("\n")[4:31] if r[x0:x1].strip()]


def title(d: Duop) -> str:
    return d.s.vt.row_text(1)[:60]


def files(path: str) -> list[str]:
    return sorted(os.path.relpath(os.path.join(r, f), path) for r, _, fs in os.walk(path) for f in fs)


def until(d: Duop, cond, what: str) -> None:
    try:
        wait_until(cond, what, 5, d.s)
    except AssertionError as e:
        raise AssertionError(f"{what}\n{d.s.vt.full_text()}") from e


def has(d: Duop, name: str) -> bool:
    return any(f" {name} " in f" {r} " for r in rows(d))


def keys(d: Duop, *ks: bytes, wait: float = 0.25) -> None:
    for k in ks:
        d.s.send(k, wait=wait)


def find(d: Duop, name: str, *want: str) -> None:
    keys(d, FIND, name.encode() + b"\r")
    until(d, lambda: "[Search]" in title(d) and all(has(d, w) for w in want), f"hits {want}")


def zipped(path: str, **members: str) -> None:
    with zipfile.ZipFile(path, "w") as z:
        for n, text in members.items():
            z.writestr(n, text)


def test_stays(tmp: str) -> None:
    with Duop(tmp) as d:
        for n in ("docs/x", "old/a.bak", "old/b.bak", "old/c.bak"):
            write(f"{d.l}/{n}")
        d.seen("docs")
        find(d, ".bak", "old/a.bak", "old/c.bak")
        keys(d, DELETE)
        until(d, lambda: not has(d, "old/a.bak") and has(d, "old/b.bak"), "the first hit gone from the list")
        keys(d, DELETE)
        until(d, lambda: not has(d, "old/b.bak"), "the second hit gone from the list")
        assert files(d.l) == ["docs/x", "old/c.bak"] and "[Search]" in title(d), (files(d.l), title(d))
        keys(d, UNDO)
        until(d, lambda: has(d, "old/b.bak"), "the hit is back with its file")
        os.unlink(f"{d.l}/old/c.bak")
        write(f"{d.l}/new")
        keys(d, REFRESH)
        until(d, lambda: not has(d, "old/c.bak"), "what another program removed is not shown")
        assert "[Search]" in title(d) and not has(d, "docs") and not has(d, "new"), rows(d)
        keys(d, HOME + b"\r")
        until(d, lambda: "[Search]" not in title(d) and has(d, "docs"), "the folder again")
    print("[PASS] LC1. search results stay and follow the files")


def test_rename(tmp: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/s/note")
        write(f"{d.l}/s/note2")
        d.seen("s")
        find(d, "note", "s/note", "s/note2")
        keys(d, F2)
        wait_for_text(d.s, "Rename")
        keys(d, CTRL_U + b"zz\r")
        until(d, lambda: has(d, "s/zz") and not has(d, "s/note"), "the new name in the list")
        assert files(d.l) == ["s/note2", "s/zz"], files(d.l)
        keys(d, UNDO)
        until(d, lambda: has(d, "s/note") and not has(d, "s/zz"), "the old name in the list")
        assert files(d.l) == ["s/note", "s/note2"], files(d.l)
    print("[PASS] LC2. F2 on a hit renames it in its folder")


def test_bulk(tmp: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/s/note.txt")
        write(f"{d.l}/t/note")
        write(f"{d.l}/note_dir/note3/deep")
        d.seen("s")
        find(d, "note", "s/note.txt", "t/note", "note_dir", "note_dir/note3")
        before = files(d.l)
        keys(d, b"*", BULK, b"\t", b"note\t", b"memo", b"\r")
        until(d, lambda: has(d, "s/memo.txt") and has(d, "memo_dir/memo3"), "the new names in the list")
        assert files(d.l) == ["memo_dir/memo3/deep", "s/memo.txt", "t/memo"], files(d.l)
        keys(d, UNDO)
        until(d, lambda: files(d.l) == before, "one Ctrl+Z takes all of it back")
    print("[PASS] LC3. Alt+B on hits renames them in their folders")


def test_unreadable(tmp: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/sub/deep/f")
        d.seen("sub")
        keys(d, KEY_DOWN + b"\r", KEY_DOWN, STACK, HOME, b"\r", SHOW_STACK)
        until(d, lambda: "[Stack]" in title(d), "the stack")
        os.chmod(f"{d.l}/sub", 0)
        try:
            keys(d, HOME + KEY_DOWN, b"\r")
            wait_for_text(d.s, "ermission denied")
            assert "[Stack]" in title(d) and any("deep" in r for r in rows(d)), (title(d), rows(d))
        finally:
            os.chmod(f"{d.l}/sub", 0o755)
    print("[PASS] LC4. a folder that cannot be opened leaves the list as it is")


def test_archive_beside(tmp: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/mine", "mine")
        zipped(f"{d.r}/a.zip", precious="abc")
        d.seen("mine")
        keys(d, b"\t", KEY_DOWN + b"\r")
        until(d, lambda: "precious" in d.s.vt.full_text(), "the archive in the right pane")
        keys(d, b"\t", KEY_DOWN, KEY_F6)
        wait_for_text(d.s, "only takes copies")
        assert "Move" not in d.s.vt.row_text(13) and zipfile.ZipFile(f"{d.r}/a.zip").namelist() == ["precious"]
        keys(d, KEY_F5, b"\r")
        until(d, lambda: "mine" in zipfile.ZipFile(f"{d.r}/a.zip").namelist(), "F5 adds to the archive")
        assert files(d.l) == ["mine"]
    print("[PASS] LC5. F6 never replaces the archive of the other pane")


def test_inside(tmp: str) -> None:
    with Duop(tmp) as d:
        zipped(f"{d.l}/a.zip", f1="abc")
        d.seen("a.zip")
        keys(d, KEY_DOWN + b"\r")
        until(d, lambda: has(d, "f1"), "the archive")
        assert "Search" not in title(d), title(d)
        for key in (F7, CTRL_N):
            keys(d, key)
            wait_for_text(d.s, "inside an archive")
            keys(d, KEY_ESC)
    print("[PASS] LC6. nothing new inside an archive, and no badge of a search")


def main() -> None:
    for test in (test_stays, test_rename, test_bulk, test_unreadable, test_archive_beside, test_inside):
        with tempfile.TemporaryDirectory(prefix="duop_lists_") as tmp:
            test(tmp)
    print("OK: the lists follow the files")


if __name__ == "__main__":
    main()
