#!/usr/bin/env python3
"""verify_copy = on in duoprc (src/core/config_parse.c -> App_task_launch -> g_copy_verify -> src/fs/file_verify.c), end to end.

CV1 with verify_copy = on a background copy reads every copied file back before it gets its name: the worker opens the temp copy for reading
    (strace), and the copy is complete and byte-exact
CV2 without the key nothing is read back (the default costs no extra reading)
The damaged-copy path (-EBADMSG, nothing kept, an overwritten target keeps its content) is tests/test_c_file_ops_copy.py FC5.
"""

import os
import re
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_bg_tasks import BINARY, ROWS, focus_by_filter, start_copy, wait_for_text  # noqa: E402
from test_pty import PtySession  # noqa: E402

DATA = bytes((i * 37 + 11) & 0xFF for i in range(700000))


def run_copy(tmp: str, verify: bool) -> tuple[list[str], str]:
    left, right, cfg = os.path.join(tmp, "l"), os.path.join(tmp, "r"), os.path.join(tmp, "cfg")
    for d in (left, right, os.path.join(cfg, "duop")):
        os.makedirs(d)
    with open(os.path.join(left, "data.bin"), "wb") as f:
        f.write(DATA)
    with open(os.path.join(cfg, "duop", "duoprc"), "w") as f:
        f.write("verify_copy = on\n" if verify else "# no verification\n")
    log = os.path.join(tmp, "strace.log")
    sess = PtySession(shutil.which("strace"), ["-f", "-qq", "-e", "trace=openat", "-o", log, BINARY, "--lang", "en", left, right],
                      rows=ROWS, extra_env={"XDG_CONFIG_HOME": cfg})
    try:
        sess.drain(0.6)
        focus_by_filter(sess, "data.bin")
        start_copy(sess)
        wait_for_text(sess, "Copied successfully", timeout=10.0)
        sess.send(b"q", wait=0.2)
        sess.wait_exit(timeout=5.0)
    finally:
        try:
            os.kill(sess.pid, 9)
        except OSError:
            pass
    with open(os.path.join(right, "data.bin"), "rb") as f:
        assert f.read() == DATA, "the copy is not byte-exact"
    lines = open(log, encoding="utf-8", errors="replace").read().splitlines()
    return [ln for ln in lines if re.search(r'"[^"]*\.duop-ovw\.[^"]*", O_RDONLY', ln)], right


def main() -> None:
    if not shutil.which("strace"):
        print("[SKIP] strace not installed")
        return
    with tempfile.TemporaryDirectory(prefix="cv1_") as tmp:
        reads, right = run_copy(tmp, True)
        assert reads, "verify_copy = on: the temp copy was never read back"
        assert not [n for n in os.listdir(right) if n.startswith(".duop-ovw.")]
    print("[PASS] CV1. verify_copy = on reads every copied file back before it gets its name; the copy is byte-exact")
    with tempfile.TemporaryDirectory(prefix="cv2_") as tmp:
        reads, _ = run_copy(tmp, False)
        assert not reads, f"without verify_copy the copy was read back: {reads[:2]}"
    print("[PASS] CV2. without verify_copy nothing is read back")
    print("ALL COPY VERIFY UI TESTS PASSED.")


if __name__ == "__main__":
    main()
