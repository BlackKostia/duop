#!/usr/bin/env python3
"""F9 on an archive file (docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 3): the live preview pane lists the archive - an info line (format, files, folders,
packed -> unpacked), the zip comment and the members with their sizes - without opening it, in the interface language.

AP1 a zip: the info line, the comment and the members appear in the preview pane
AP2 a tar.gz and a plain .gz: listing of the members / the one member;  a text file still previews as text
AP3 the same in Ukrainian (--lang uk)
AP4 Alt+I (Properties) on an archive: a "Format:" row with the info line and rows of facts and of the zip comment under it; none for an ordinary file
"""

import atexit
import shutil
import gzip
import os
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from archive_fixtures import Expect, tar_bytes, zip_bytes  # noqa: E402
from test_pty import PtySession  # noqa: E402

BINARY = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "duop"))
DOWN, F9 = b"\x1b[B", b"\x1b[20~"
TREE = [Expect("readme.txt", data=b"hello archive\n"), Expect("docs/", "dir"), Expect("docs/guide.md", data=b"# guide\n" * 300)]


def wait_for(sess, text, timeout=6.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        sess.drain(0.08)
        if text in sess.vt.full_text():
            return
    raise AssertionError(f"timed out waiting for {text!r}:\n{sess.vt.full_text()}")


def kill(sess):
    for step in (lambda: os.kill(sess.pid, 9), lambda: os.waitpid(sess.pid, 0), lambda: os.close(sess.master)):
        try:
            step()
        except OSError:
            pass


def session(files: dict[str, bytes], lang: str = "en"):
    tmp = tempfile.mkdtemp(prefix="apu_")
    atexit.register(shutil.rmtree, tmp, True)
    left, right = os.path.join(tmp, "left"), os.path.join(tmp, "right")
    os.makedirs(left)
    os.makedirs(right)
    for n, d in files.items():
        Path(left, n).write_bytes(d)
    s = PtySession(BINARY, ["--lang", lang, left, right], cols=140, rows=35, extra_env={"HOME": tmp})
    s.drain(0.4)
    return s


def test_zip():
    sess = session({"a.zip": zip_bytes(TREE, comment=b"made for the test")})
    try:
        sess.send(DOWN, wait=0.15)                                     # a.zip
        sess.send(F9, wait=0.3)
        wait_for(sess, "ZIP · files: 2 · folders: 1")
        t = sess.vt.full_text()
        assert "made for the test" in t and "readme.txt" in t and "docs/guide.md" in t and "deflate" in t, t
    finally:
        kill(sess)
    print("[PASS] AP1. F9 on a zip: the info line, the comment and the members in the preview pane")


def test_tar_gz_and_gz_and_text():
    sess = session({"a.tar.gz": gzip.compress(tar_bytes(TREE), 6, mtime=0), "b.gz": gzip.compress(b"plain\n" * 400, 6, mtime=0), "c.txt": b"just some text\n"})
    try:
        sess.send(DOWN, wait=0.15)
        sess.send(F9, wait=0.3)
        wait_for(sess, "TAR.GZ · files: 2 · folders: 1")
        assert "readme.txt" in sess.vt.full_text()
        sess.send(DOWN, wait=0.3)
        wait_for(sess, "GZIP · files: 1")
        sess.send(DOWN, wait=0.3)
        wait_for(sess, "just some text")
        assert "GZIP" not in sess.vt.full_text().split("just some text")[-1]
    finally:
        kill(sess)
    print("[PASS] AP2. F9 on a tar.gz and a plain .gz lists their members; a text file still previews as text")


def test_ukrainian():
    sess = session({"a.zip": zip_bytes(TREE, comment=b"x")}, lang="uk")
    try:
        sess.send(DOWN, wait=0.15)
        sess.send(F9, wait=0.3)
        wait_for(sess, "ZIP · файлів: 2 · тек: 1")
    finally:
        kill(sess)
    print("[PASS] AP3. the archive preview speaks the interface language (--lang uk)")


def test_properties():
    sess = session({"a.zip": zip_bytes(TREE, comment=b"kept\nby hand"), "c.txt": b"just some text\n"})
    try:
        sess.send(DOWN, wait=0.15)
        sess.send(b"\x1bi", wait=0.4)
        wait_for(sess, "Format:")
        t = sess.vt.full_text()
        assert "ZIP · files: 2 · folders: 1" in t and "deflate" in t and "SHA256" in t and "Comment: kept by hand" in t and " Close " in t, t
        sess.send(b"q", wait=0.3)
        sess.send(DOWN, wait=0.15)
        sess.send(b"\x1bi", wait=0.4)
        wait_for(sess, "SHA256")
        t = sess.vt.full_text()
        assert "Format:" not in t and "Comment:" not in t.split("Path:")[-1].split("Close")[0], t
    finally:
        kill(sess)
    print("[PASS] AP4. Alt+I on an archive shows its info line, facts and zip comment; an ordinary file has no archive row")


def main() -> None:
    test_zip()
    test_tar_gz_and_gz_and_text()
    test_ukrainian()
    test_properties()
    print("ALL ARC PREVIEW UI TESTS PASSED.")


if __name__ == "__main__":
    main()
