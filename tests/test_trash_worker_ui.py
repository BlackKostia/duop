#!/usr/bin/env python3
"""Moving to the trash across file systems runs in the background worker (TASK_OP_TRASH: src/app/app_trash.c, src/fs/task_worker.c),
not in the UI thread; a move within one file system stays an instant rename.

TWU1 Del on a file whose trash is on another file system: the copy + delete runs in the worker (its journal line TRASH OK is written only by
     the worker), the file lands in Trash/files with its .trashinfo, the status says "Moved to Trash", and Ctrl+Z brings it back
TWU2 the same file system: an instant rename, no worker (no journal line), Ctrl+Z works as before
TWU3 a copy that is complete but whose original cannot be removed (read-only folder): an error, the trash copy and its .trashinfo stay,
     nothing to undo for it
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fs_reliability_support import BINARY, PtySession, clear_filter, find_exdev_base, focus_by_filter, make_writable_recursive, wait_for_text  # noqa: E402

KEY_DEL = b"\x1b[3~"
KEY_CTRL_Z = b"\x1a"
DATA = bytes((i * 29 + 3) & 0xFF for i in range(3 * 1024 * 1024 + 17))


def journal(state: str) -> list[list[str]]:
    p = os.path.join(state, "duop", "ops.log")
    return [ln.split("\t")[1:] for ln in open(p, encoding="utf-8").read().splitlines()] if os.path.exists(p) else []


def session(left: str, right: str, data_home: str, state: str) -> PtySession:
    s = PtySession(BINARY, ["--lang", "en", left, right], extra_env={"XDG_DATA_HOME": data_home, "XDG_STATE_HOME": state})
    s.drain(0.3)
    return s


def trash_one(sess: PtySession, name: str, expect: str) -> None:
    focus_by_filter(sess, name)
    sess.send(KEY_DEL, wait=0.1)
    wait_for_text(sess, expect, timeout=10.0)
    clear_filter(sess)


def test_cross_fs(tmp: str, other: str) -> None:
    left, right, state = (os.path.join(tmp, n) for n in ("l", "r", "state"))
    for d in (left, right, state):
        os.makedirs(d)
    src = os.path.join(left, "big.bin")
    with open(src, "wb") as f:
        f.write(DATA)
    with tempfile.TemporaryDirectory(prefix="twu_trash_", dir=other) as data_home:
        sess = session(left, right, data_home, state)
        try:
            trash_one(sess, "big.bin", "Moved to Trash")
            item, info = os.path.join(data_home, "Trash/files/big.bin"), os.path.join(data_home, "Trash/info/big.bin.trashinfo")
            assert not os.path.exists(src) and open(item, "rb").read() == DATA and os.path.isfile(info)
            assert journal(state) == [["TRASH", "OK", str(len(DATA)), "0", src, item]], journal(state)
            sess.send(KEY_CTRL_Z, wait=0.2)
            wait_for_text(sess, "Undone", timeout=10.0)
            assert open(src, "rb").read() == DATA and not os.path.exists(item) and not os.path.exists(info), "Ctrl+Z did not bring it back"
            sess.send(b"q", wait=0.1)
            assert sess.wait_exit(timeout=3.0) == 0
        finally:
            make_writable_recursive(tmp)
    print("[PASS] TWU1. a trash on another file system is filled by the worker (TRASH OK in the journal), with its .trashinfo; Ctrl+Z restores")


def test_same_fs(tmp: str) -> None:
    left, right, state, data_home = (os.path.join(tmp, n) for n in ("l", "r", "state", "data"))
    for d in (left, right, state, data_home):
        os.makedirs(d)
    src = os.path.join(left, "small.txt")
    with open(src, "w") as f:
        f.write("small\n")
    sess = session(left, right, data_home, state)
    try:
        trash_one(sess, "small.txt", "Moved to Trash")
        assert os.path.isfile(os.path.join(data_home, "Trash/files/small.txt")) and journal(state) == [], "a same-file-system trash went through the worker"
        sess.send(KEY_CTRL_Z, wait=0.2)
        wait_for_text(sess, "Undone")
        assert os.path.isfile(src)
        sess.send(b"q", wait=0.1)
        assert sess.wait_exit(timeout=3.0) == 0
    finally:
        make_writable_recursive(tmp)
    print("[PASS] TWU2. a trash on the same file system is an instant rename (no worker), Ctrl+Z restores")


def test_original_stays(tmp: str, other: str) -> None:
    left, right, state = (os.path.join(tmp, n) for n in ("l", "r", "state"))
    for d in (left, right, state):
        os.makedirs(d)
    src = os.path.join(left, "keep.bin")
    with open(src, "wb") as f:
        f.write(DATA[:5000])
    os.chmod(left, 0o555)
    with tempfile.TemporaryDirectory(prefix="twu_trash_", dir=other) as data_home:
        sess = session(left, right, data_home, state)
        try:
            trash_one(sess, "keep.bin", "Permission denied")
            item = os.path.join(data_home, "Trash/files/keep.bin")
            assert os.path.isfile(src) and open(item, "rb").read() == DATA[:5000] and os.path.isfile(os.path.join(data_home, "Trash/info/keep.bin.trashinfo"))
            sess.send(KEY_CTRL_Z, wait=0.2)
            wait_for_text(sess, "Nothing to undo")
            sess.send(b"q", wait=0.1)
            assert sess.wait_exit(timeout=3.0) == 0
        finally:
            make_writable_recursive(tmp)
            make_writable_recursive(data_home)
    print("[PASS] TWU3. an original that cannot be removed: an error, the complete trash copy and its .trashinfo stay, no undo entry")


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="twu_") as tmp:
        other = find_exdev_base(os.stat(tmp).st_dev)
        if not other:
            print("[SKIP] TWU1/TWU3: no second writable file system")
        else:
            test_cross_fs(os.path.join(tmp, "a"), other)
            if os.geteuid() != 0:
                test_original_stays(os.path.join(tmp, "c"), other)
        test_same_fs(os.path.join(tmp, "b"))
    print("ALL TRASH WORKER UI TESTS PASSED.")


if __name__ == "__main__":
    main()
