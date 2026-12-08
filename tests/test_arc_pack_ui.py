#!/usr/bin/env python3
"""Packing from the UI (docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 6): Alt+F5 asks for the archive to create (the other pane's folder and a name made from the
selection prefilled; the extension picks the format), runs the TaskWorker with the progress dialog and shows the result, on real processes through a pty.

AK1 marked entries and a folder: Alt+F5, Enter -> <other pane>/<name>.tar.zst (the default since v2.25.0) holds exactly them (names relative to the pane),
    `zstd -t` accepts it, the status says it was created
AK2 one entry under the cursor gives its own name as the default; the name can be edited: ".zip" makes a zip, ".tar.gz" a gzip tar
AK3 an archive that exists is not replaced: "already exists", the file is untouched;  AK4 an unknown extension: the message lists the formats, nothing is made
AK5 inside an archive pane: Alt+F5 says it packs real files (F5 from the other pane adds);  AK6 on ".." and with nothing to pack: a message, no dialog
AK7 the dialog's other rows: Tab to "Compression", Left to "store" (raw zstd blocks), Tab to "Leave out", "*.bin": the archive holds no .bin and is
    not compressed; AK8 the next Alt+F5 shows the same level and patterns;  AK9 a mouse click on the level row steps the level, on a row focuses it
"""

import io
import os
import subprocess
import sys
import tarfile
import tempfile
import time
import zipfile
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from archive_fixtures import Expect, zip_bytes  # noqa: E402
from test_arc_unpack_ui import Case, wait_for, wait_until  # noqa: E402

DOWN, UP, ENTER, ESC, BACKSPACE = b"\x1b[B", b"\x1b[A", b"\r", b"\x1b", b"\x7f"
ALT_F5 = b"\x1b[15;3~"
FILES = {"a.txt": b"alpha\n", "b.txt": b"beta\n" * 100, "sub/c.txt": b"gamma\n", "sub/d.bin": bytes(range(256)) * 40}


def case_with_tree() -> Case:
    c = Case({})
    for name, data in FILES.items():
        p = Path(c.left, name)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
    c.sess.send(b"\x12", wait=0.4)                                  # Ctrl+R: reload both panes
    return c


def test_marked_and_folder():
    c = case_with_tree()
    try:
        # sorted: .., sub, a.txt, b.txt
        c.keys(DOWN, b" ", b" ", wait=0.12)                        # mark sub, then a.txt
        c.keys(ALT_F5, wait=0.5)
        wait_for(c.sess, "Pack")
        assert os.path.join(c.right, "") in c.sess.vt.full_text() and ".tar.zst" in c.sess.vt.full_text(), "the other pane's folder and a name must be prefilled"
        c.keys(ENTER, wait=0.4)
        wait_until(lambda: any(f.endswith(".tar.zst") for f in os.listdir(c.right)), "the archive appears")
        wait_for(c.sess, "Archive created")
        archives = [f for f in os.listdir(c.right) if f.endswith(".tar.zst")]
        path = Path(c.right, archives[0])
        subprocess.run(["zstd", "-tq", str(path)], check=True)
        plain = subprocess.run(["zstd", "-dqc", str(path)], check=True, capture_output=True).stdout
        with tarfile.open(fileobj=io.BytesIO(plain)) as tf:
            got = {m.name: (m.isdir(), tf.extractfile(m).read() if m.isfile() else None) for m in tf}
        assert got == {"sub": (True, None), "sub/c.txt": (False, FILES["sub/c.txt"]), "sub/d.bin": (False, FILES["sub/d.bin"]), "a.txt": (False, FILES["a.txt"])}, sorted(got)
        assert not any("duop-part" in f for f in os.listdir(c.right)), os.listdir(c.right)
    finally:
        c.close()
    print("[PASS] AK1. marked entries and a folder: Alt+F5 + Enter makes a .tar.zst with exactly them, the status says so")


def test_name_and_format():
    c = case_with_tree()
    try:
        c.keys(DOWN, wait=0.12)                                    # sub
        c.keys(ALT_F5, wait=0.5)
        wait_for(c.sess, "sub.tar.zst")
        c.keys(*([BACKSPACE] * 8), b".zip", wait=0.1)
        c.keys(ENTER, wait=0.4)
        wait_until(lambda: os.path.exists(os.path.join(c.right, "sub.zip")), "sub.zip appears")
        wait_for(c.sess, "Archive created")
        with zipfile.ZipFile(Path(c.right, "sub.zip")) as zf:
            assert zf.testzip() is None and sorted(zf.namelist()) == ["sub/", "sub/c.txt", "sub/d.bin"], zf.namelist()
            assert zf.read("sub/c.txt") == FILES["sub/c.txt"]
        c.keys(ALT_F5, wait=0.5)
        wait_for(c.sess, "sub.tar.zst")
        c.keys(*([BACKSPACE] * 4), b".gz", wait=0.1)
        c.keys(ENTER, wait=0.4)
        wait_until(lambda: os.path.exists(os.path.join(c.right, "sub.tar.gz")), "sub.tar.gz appears")
        with tarfile.open(Path(c.right, "sub.tar.gz"), "r:gz") as tf:
            assert sorted(tf.getnames()) == ["sub", "sub/c.txt", "sub/d.bin"], tf.getnames()
    finally:
        c.close()
    print("[PASS] AK2. the default name comes from the entry; editing the extension to .zip makes a zip, to .tar.gz a gzip tar")


def test_exists_and_unknown():
    c = case_with_tree()
    try:
        Path(c.right, "sub.tar.zst").write_bytes(b"precious")
        c.keys(DOWN, wait=0.12)
        c.keys(ALT_F5, wait=0.5)
        c.keys(ENTER, wait=0.4)
        wait_for(c.sess, "already exists")
        assert Path(c.right, "sub.tar.zst").read_bytes() == b"precious", "an existing archive must not be replaced"
        c.keys(ESC, wait=0.1)
        c.keys(ALT_F5, wait=0.5)
        c.keys(*([BACKSPACE] * 8), b".rar", wait=0.1)
        c.keys(ENTER, wait=0.4)
        wait_for(c.sess, ".tar.zst")
        assert sorted(os.listdir(c.right)) == ["sub.tar.zst"], os.listdir(c.right)
    finally:
        c.close()
    print("[PASS] AK3/AK4. an existing archive is kept ('already exists'); an unknown extension names the formats and makes nothing")


TAB, LEFT, RIGHT = b"\t", b"\x1b[D", b"\x1b[C"


def row_of(sess, text: str) -> tuple[int, int]:
    for y, line in enumerate(sess.vt.full_text().splitlines()):
        if text in line:
            return y, line.index(text)
    raise AssertionError(f"{text!r} not on screen:\n{sess.vt.full_text()}")


def test_level_and_excludes():
    c = case_with_tree()
    try:
        c.keys(DOWN, wait=0.12)                                    # sub
        c.keys(ALT_F5, wait=0.5)
        wait_for(c.sess, "Compression:")
        assert "normal" in c.sess.vt.full_text() and "Leave out" in c.sess.vt.full_text(), c.sess.vt.full_text()
        c.keys(TAB, LEFT, LEFT, wait=0.12)                         # normal -> fast -> store
        wait_for(c.sess, "store")
        c.keys(TAB, wait=0.12)
        c.keys(*[bytes([ch]) for ch in b"*.bin"], wait=0.05)
        c.keys(ENTER, wait=0.4)
        wait_until(lambda: os.path.exists(os.path.join(c.right, "sub.tar.zst")), "sub.tar.zst appears")
        wait_for(c.sess, "Archive created")
        path = Path(c.right, "sub.tar.zst")
        plain = subprocess.run(["zstd", "-dqc", str(path)], check=True, capture_output=True).stdout
        with tarfile.open(fileobj=io.BytesIO(plain)) as tf:
            assert sorted(tf.getnames()) == ["sub", "sub/c.txt"], tf.getnames()
        assert path.stat().st_size > len(plain), "level 'store' keeps the tar as it is (raw blocks)"
        print("[PASS] AK7. Tab / Left choose 'store', Tab / typing set '*.bin': the archive leaves .bin out and is not compressed")
        c.keys(ALT_F5, wait=0.5)
        wait_for(c.sess, "Compression:")
        y, _ = row_of(c.sess, "Leave out")
        assert "store" in c.sess.vt.full_text() and "*.bin" in c.sess.vt.full_text().splitlines()[y + 1], c.sess.vt.full_text()
        print("[PASS] AK8. the next Alt+F5 shows the level and the patterns chosen last")
        y, x = row_of(c.sess, "store")
        c.sess.send_mouse(0, x, y, "M", wait=0.05)
        c.sess.send_mouse(0, x, y, "m", wait=0.2)
        wait_for(c.sess, "fast")
        y, x = row_of(c.sess, "Leave out")
        c.sess.send_mouse(0, x + 2, y + 1, "M", wait=0.05)
        c.sess.send_mouse(0, x + 2, y + 1, "m", wait=0.2)
        c.keys(b"x", wait=0.2)
        assert "*.binx" in c.sess.vt.full_text(), "a click on the patterns row must focus it"
        print("[PASS] AK9. a click on the level row steps it, a click on the patterns row focuses it")
    finally:
        c.close()


def test_refusals():
    c = Case({"a.zip": zip_bytes([Expect("x.txt", data=b"x")])})
    try:
        c.keys(ALT_F5, wait=0.4)                                   # on ".."
        wait_for(c.sess, "Nothing to pack")
        c.keys(DOWN, ENTER, wait=0.4)                              # into a.zip
        wait_for(c.sess, "x.txt")
        c.keys(ALT_F5, wait=0.4)
        wait_for(c.sess, "Alt+F5 packs real files")
    finally:
        c.close()
    print("[PASS] AK5/AK6. '..' gives 'Nothing to pack', an archive pane says Alt+F5 packs real files; no dialog opens")


def main():
    test_marked_and_folder()
    test_name_and_format()
    test_exists_and_unknown()
    test_refusals()
    test_level_and_excludes()
    print("ALL ARCHIVE PACK UI TESTS PASSED.")


if __name__ == "__main__":
    main()
