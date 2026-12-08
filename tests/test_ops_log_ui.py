#!/usr/bin/env python3
"""The journal of operations end to end (src/fs/ops_log.c called by the worker, src/fs/task_worker.c): $XDG_STATE_HOME/duop/ops.log.

OLU1 a copy, a delete and a copy refused by a read-only folder leave three lines, in order: COPY OK (bytes, source, target), DELETE OK
     (no target), COPY ERR 13; the file is 0600
"""

import os
import stat
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fs_reliability_support import (BINARY, PtySession, clear_filter, copy_focused, delete_focused, focus_by_filter,  # noqa: E402
                                    make_writable_recursive)


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="olu_") as tmp:
        left, right, state, ro = (os.path.join(tmp, n) for n in ("l", "r", "state", "ro"))
        for d in (left, right, state, ro):
            os.makedirs(d)
        with open(os.path.join(left, "a.txt"), "wb") as f:
            f.write(b"A" * 5000)
        with open(os.path.join(left, "b.txt"), "wb") as f:
            f.write(b"bee")
        os.chmod(ro, 0o555)
        sess = PtySession(BINARY, ["--lang", "en", left, right], extra_env={"XDG_STATE_HOME": state})
        try:
            sess.drain(0.3)
            focus_by_filter(sess, "a.txt")
            copy_focused(sess, expect_text="Copied successfully")
            clear_filter(sess)
            focus_by_filter(sess, "b.txt")
            delete_focused(sess, expect_text="Deleted successfully")
            clear_filter(sess)
            if os.geteuid() != 0:
                focus_by_filter(sess, "a.txt")
                copy_focused(sess, custom_dst=os.path.join(ro, "a.txt"), expect_text="Permission denied")
                clear_filter(sess)
            sess.send(b"q", wait=0.1)
            assert sess.wait_exit(timeout=3.0) == 0
            mode = stat.S_IMODE(os.stat(os.path.join(state, "duop", "ops.log")).st_mode)
        finally:
            make_writable_recursive(tmp)
        log = os.path.join(state, "duop", "ops.log")
        rows = [ln.split("\t")[1:] for ln in open(log, encoding="utf-8").read().splitlines()]
        want = [["COPY", "OK", "5000", "0", os.path.join(left, "a.txt"), os.path.join(right, "a.txt")],
                ["DELETE", "OK", "3", "0", os.path.join(left, "b.txt"), "-"]]
        if os.geteuid() != 0:
            want.append(["COPY", "ERR", "5000", "13", os.path.join(left, "a.txt"), os.path.join(ro, "a.txt")])
        assert rows == want, rows
        assert mode == 0o600, oct(mode)
    print("[PASS] OLU1. a copy, a delete and a refused copy leave COPY OK / DELETE OK / COPY ERR 13 lines in ops.log (0600)")
    print("ALL OPS LOG UI TESTS PASSED.")


if __name__ == "__main__":
    main()
