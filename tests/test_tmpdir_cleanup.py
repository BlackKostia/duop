#!/usr/bin/env python3
"""The private /tmp/duop-<uid>-<pid> directory is removed on a clean exit.

TC1 after a run that made the temp dir (an F5 copy records an undo log there, leaving the
    directory empty), a clean F10 quit leaves no /tmp/duop-<uid>-<pid> behind.
"""

import atexit
import os
import shutil
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_pty import PtySession  # noqa: E402

BINARY = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "duop"))
DOWN, ENTER, F5, F10 = b"\x1b[B", b"\r", b"\x1b[15~", b"\x1b[21~"


def wait_for(sess, text, timeout=5.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        sess.drain(0.08)
        if text in sess.vt.full_text():
            return
    raise AssertionError(f"timed out waiting for {text!r}:\n{sess.vt.full_text()}")


def test_tmpdir_removed_on_clean_exit():
    tmp = tempfile.mkdtemp(prefix="tcl_")
    atexit.register(shutil.rmtree, tmp, True)
    left, right = os.path.join(tmp, "left"), os.path.join(tmp, "right")
    os.makedirs(left)
    os.makedirs(right)
    Path(left, "hello.txt").write_bytes(b"data\n")
    sess = PtySession(BINARY, ["--lang", "en", left, right], cols=120, rows=35, extra_env={"HOME": tmp})
    sess.drain(0.4)
    priv = f"/tmp/duop-{os.getuid()}-{sess.pid}"
    try:
        sess.send(DOWN, wait=0.15)            # onto hello.txt
        sess.send(F5, wait=0.6)               # copy -> confirm dialog
        sess.send(ENTER, wait=0.8)            # run the copy (records an undo log in the private temp dir)
        wait_for(sess, "hello.txt")
        assert os.path.isdir(priv), f"the run did not create {priv}; the test exercises nothing"
        assert os.listdir(priv) == [], f"{priv} is not empty, this test only covers the empty-dir leak: {os.listdir(priv)}"
        sess.send(F10, wait=0.3)              # quit
    finally:
        code = sess.wait_exit(timeout=3.0)
    assert code == 0, f"duop did not exit cleanly: {code}"
    assert not os.path.exists(priv), f"{priv} was left behind after a clean exit"
    print("[PASS] TC1. /tmp/duop-<uid>-<pid> is removed on a clean exit")


if __name__ == "__main__":
    test_tmpdir_removed_on_clean_exit()
