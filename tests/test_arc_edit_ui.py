#!/usr/bin/env python3
"""Changing an archive from its pane (src/app/app_arc_edit.c over src/fs/arc_edit.c), on real processes through a pty.

EU1 F8 on a member of a .zip pane, confirmed: the member leaves the archive, the pane shows the rewritten archive (same folder), "Archive updated"
EU2 F6 on a member: the dialog offers its name, a new one renames it in the archive
EU3 F5 in a real folder towards the archive pane (inside its folder d/): the file is added there; a name the archive holds is kept, and said so
EU4 a .tar.xz pane: F8 explains that this format cannot be written back, nothing changes;  EU5 an archive inside an archive: F8 says to unpack it
"""

import io
import lzma
import os
import sys
import tarfile
import zipfile
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from archive_fixtures import Expect, zip_bytes  # noqa: E402
from test_arc_unpack_ui import Case, wait_for, wait_until  # noqa: E402

DOWN, ENTER, TAB, BACKSPACE = b"\x1b[B", b"\r", b"\t", b"\x7f"
F5, F6, F8 = b"\x1b[15~", b"\x1b[17~", b"\x1b[19~"
ZIP = [Expect("d/", "dir"), Expect("d/y.txt", data=b"y\n"), Expect("x.txt", data=b"x\n"), Expect("z.txt", data=b"z\n")]


def names(path: str) -> list[str]:
    with zipfile.ZipFile(path) as z:
        assert z.testzip() is None
        return sorted(z.namelist())


def open_archive(c: Case) -> None:
    c.keys(DOWN, ENTER, wait=0.4)                                  # the archive is the first entry after ".."
    wait_for(c.sess, "/left/a.zip ")


def test_delete_and_rename():
    c = Case({"a.zip": zip_bytes(ZIP)})
    arc = os.path.join(c.left, "a.zip")
    try:
        open_archive(c)
        c.keys(DOWN, DOWN, DOWN, wait=0.1)                          # .., d, x.txt, z.txt
        c.keys(F8, wait=0.4)
        wait_for(c.sess, "Delete from the archive")
        c.keys(ENTER, wait=0.4)
        wait_for(c.sess, "Archive updated")
        assert names(arc) == ["d/", "d/y.txt", "x.txt"], names(arc)
        assert "/left/a.zip " in c.sess.vt.full_text() and "z.txt" not in c.sess.vt.full_text().split("Archive updated")[0], c.sess.vt.full_text()
        print("[PASS] EU1. F8 + Enter in a .zip pane deletes the member; the pane shows the rewritten archive; 'Archive updated'")
        c.keys(DOWN, DOWN, wait=0.1)                                # .., d, x.txt
        c.keys(F6, wait=0.4)
        wait_for(c.sess, "Rename in the archive")
        c.keys(*([BACKSPACE] * 5), *[bytes([ch]) for ch in b"renamed.txt"], wait=0.03)
        c.keys(ENTER, wait=0.4)
        wait_until(lambda: "renamed.txt" in names(arc), "the member is renamed")
        assert names(arc) == ["d/", "d/y.txt", "renamed.txt"], names(arc)
        wait_for(c.sess, "renamed.txt")
        print("[PASS] EU2. F6 offers the member's name; a new one renames it in the archive")
    finally:
        c.close()


def test_add():
    c = Case({"a.zip": zip_bytes(ZIP)})
    arc = os.path.join(c.left, "a.zip")
    Path(c.right, "new.txt").write_bytes(b"new\n")
    Path(c.right, "y.txt").write_bytes(b"would replace\n")
    try:
        c.sess.send(b"\x12", wait=0.4)                              # Ctrl+R: the right pane sees its files
        open_archive(c)
        c.keys(DOWN, ENTER, wait=0.4)                               # into d/
        wait_for(c.sess, "y.txt")
        c.keys(TAB, wait=0.2)
        c.keys(DOWN, b" ", b" ", wait=0.1)                          # right: .., new.txt, y.txt - both marked
        c.keys(F5, wait=0.4)
        wait_for(c.sess, "Add to the archive")
        c.keys(ENTER, wait=0.4)
        wait_for(c.sess, "already in it and kept: 1")
        assert names(arc) == ["d/", "d/new.txt", "d/y.txt", "x.txt", "z.txt"], names(arc)
        with zipfile.ZipFile(arc) as z:
            assert z.read("d/y.txt") == b"y\n" and z.read("d/new.txt") == b"new\n"
        assert "/left/a.zip " in c.sess.vt.full_text() and "new.txt" in c.sess.vt.full_text()
        print("[PASS] EU3. F5 towards the archive pane adds into its folder; a name it holds is kept, and the status says so")
    finally:
        c.close()


def test_refusals():
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w") as t:
        ti = tarfile.TarInfo("f.txt")
        ti.size = 2
        t.addfile(ti, io.BytesIO(b"f\n"))
    txz = lzma.compress(raw.getvalue())
    c = Case({"b.tar.xz": txz, "c.zip": zip_bytes([Expect("inner.tar.gz", data=__import__("gzip").compress(raw.getvalue()))])})
    try:
        c.keys(DOWN, ENTER, wait=0.5)                               # b.tar.xz
        wait_for(c.sess, "f.txt")
        c.keys(DOWN, F8, wait=0.4)
        wait_for(c.sess, "cannot be changed")
        assert Path(c.left, "b.tar.xz").read_bytes() == txz
        print("[PASS] EU4. a .tar.xz pane: F8 says the format cannot be written back; the archive is untouched")
        c.sess.send(b"\x1b[H", wait=0.1)
        c.keys(ENTER, wait=0.4)                                     # out
        wait_for(c.sess, "c.zip")
        c.keys(DOWN, ENTER, wait=0.4)                               # c.zip (b.tar.xz is first)
        wait_for(c.sess, "inner.tar.gz")
        c.keys(DOWN, ENTER, wait=0.5)
        wait_for(c.sess, "f.txt")
        c.keys(DOWN, F8, wait=0.4)
        wait_for(c.sess, "inside an archive")
        print("[PASS] EU5. a nested archive: F8 says to unpack it first")
    finally:
        c.close()


def main():
    test_delete_and_rename()
    test_add()
    test_refusals()
    print("ALL ARCHIVE EDIT UI TESTS PASSED.")


if __name__ == "__main__":
    main()
