#!/usr/bin/env python3
"""F3 on an archive member extracts it to a temp file that is removed when the viewer closes.

AV1 open an archive, F3 a member (extracted into the private temp dir), close the viewer:
    the extracted arc_view_*.tmp is gone; a clean quit then leaves no private temp dir behind.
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
DOWN, ENTER, ESC, F3, F10 = b"\x1b[B", b"\r", b"\x1b", b"\x1bOR", b"\x1b[21~"


def wait_for(sess, text, timeout=5.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        sess.drain(0.08)
        if text in sess.vt.full_text():
            return
    raise AssertionError(f"timed out waiting for {text!r}:\n{sess.vt.full_text()}")


def temp_members(priv):
    return [n for n in os.listdir(priv)] if os.path.isdir(priv) else []


def test_arc_view_temp_removed_on_close():
    tmp = tempfile.mkdtemp(prefix="avt_")
    atexit.register(shutil.rmtree, tmp, True)
    left, right = os.path.join(tmp, "left"), os.path.join(tmp, "right")
    os.makedirs(left)
    os.makedirs(right)
    Path(left, "a.zip").write_bytes(zip_bytes([Expect("in_the_zip.txt", data=b"member body\n")]))
    sess = PtySession(BINARY, ["--lang", "en", left, right], cols=120, rows=35, extra_env={"HOME": tmp})
    sess.drain(0.4)
    priv = f"/tmp/duop-{os.getuid()}-{sess.pid}"
    try:
        sess.send(DOWN, wait=0.1)
        sess.send(ENTER, wait=0.5)            # open a.zip as a folder
        wait_for(sess, "in_the_zip.txt")
        sess.send(DOWN, wait=0.1)
        sess.send(F3, wait=0.6)               # view the member -> extracted into the private temp dir
        wait_for(sess, "member body")
        assert any(n.startswith("arc_view") for n in temp_members(priv)), \
            f"the member was not extracted to the temp dir, test exercises nothing: {temp_members(priv)}"
        sess.send(ESC, wait=0.4)              # close the viewer
        # give the dtor a moment; the extracted temp must be gone
        for _ in range(10):
            if not any(n.startswith("arc_view") for n in temp_members(priv)):
                break
            time.sleep(0.05)
        left_over = [n for n in temp_members(priv) if n.startswith("arc_view")]
        assert not left_over, f"the extracted member was left behind after closing the viewer: {left_over}"
        sess.send(F10, wait=0.3)
    finally:
        code = sess.wait_exit(timeout=3.0)
    assert code == 0, f"duop did not exit cleanly: {code}"
    assert not os.path.exists(priv), f"{priv} was left behind after a clean exit"
    print("[PASS] AV1. the extracted archive member is removed when the viewer closes")


if __name__ == "__main__":
    test_arc_view_temp_removed_on_close()
