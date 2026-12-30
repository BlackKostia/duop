#!/usr/bin/env python3
"""Ctrl+G (goto) out of an archive pane returns to a real directory for good.

AG1 inside an opened archive, Ctrl+G to a real folder shows that folder, and a following
    Ctrl+R (reload) keeps showing it - the archive does not come back (virtual_mode was left at 2).
"""

import atexit
import os
import shutil
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from archive_fixtures import Expect, zip_bytes  # noqa: E402
from test_pty import PtySession  # noqa: E402

BINARY = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "duop"))
DOWN, ENTER, ESC = b"\x1b[B", b"\r", b"\x1b"
CTRL_G, CTRL_R, CTRL_U = b"\x07", b"\x12", b"\x15"


def wait_for(sess, text, timeout=5.0):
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


def session(files, subdirs):
    tmp = tempfile.mkdtemp(prefix="agx_")
    atexit.register(shutil.rmtree, tmp, True)
    left, right = os.path.join(tmp, "left"), os.path.join(tmp, "right")
    os.makedirs(left)
    os.makedirs(right)
    for n, d in files.items():                                  # only the archive sits in the left pane
        Path(left, n).write_bytes(d)
    for sub, members in subdirs.items():                        # real folders live beside it, reached by goto
        os.makedirs(os.path.join(tmp, sub))
        for n, d in members.items():
            Path(tmp, sub, n).write_bytes(d)
    s = PtySession(BINARY, ["--lang", "en", left, right], cols=120, rows=35, extra_env={"HOME": tmp})
    s.drain(0.4)
    s.tmp, s.left = tmp, left
    return s


def test_goto_out_of_archive_is_permanent():
    z = zip_bytes([Expect("in_the_zip.txt", data=b"member\n")])
    sess = session({"a.zip": z}, {"realdir": {"on_disk.txt": b"real\n"}})
    try:
        # a.zip is the only entry; Down past ".." onto it, Enter opens it as a folder
        sess.send(DOWN, wait=0.1)
        sess.send(ENTER, wait=0.5)
        wait_for(sess, "in_the_zip.txt")

        # Ctrl+G to the real folder on disk
        sess.send(CTRL_G, wait=0.3)
        sess.send(CTRL_U + os.path.join(sess.tmp, "realdir").encode() + ENTER, wait=0.5)
        wait_for(sess, "on_disk.txt")
        assert "in_the_zip.txt" not in sess.vt.full_text(), "goto did not leave the archive"

        # Ctrl+R must reload the real folder, not resurrect the archive
        sess.send(CTRL_R, wait=0.5)
        wait_for(sess, "on_disk.txt")
        txt = sess.vt.full_text()
        assert "in_the_zip.txt" not in txt, f"Ctrl+R brought the archive back (virtual_mode stuck at 2):\n{txt}"
    finally:
        kill(sess)
    print("[PASS] AG1. Ctrl+G out of an archive is permanent; Ctrl+R keeps the real folder")


if __name__ == "__main__":
    test_goto_out_of_archive_is_permanent()
