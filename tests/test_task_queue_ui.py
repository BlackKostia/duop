#!/usr/bin/env python3
"""A task started while another one runs waits its turn (src/app/app_task_queue.c, src/fs/task_queue.c) instead of being refused as busy.

TQU1 a copy streams from a FIFO; a copy and then a delete started meanwhile are queued (the status line says so, nothing runs yet); when the
     stream ends they run on their own, in the order they were started (the copy finds the file the delete removes afterwards)
TQU2 quitting while a task runs drops what waits: the queued copy never happens
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_bg_tasks import (BINARY, KEY_ESC, KEY_F8, ROWS, focus_by_filter, open_fifo_writer, safe_close, start_copy,  # noqa: E402
                           wait_for_gone, wait_for_text, wait_until)
from test_pty import PtySession  # noqa: E402


def kill(sess: PtySession) -> None:
    try:
        os.kill(sess.pid, 9)
        os.waitpid(sess.pid, 0)
    except OSError:
        pass


def setup(tmp: str):
    left, right = os.path.join(tmp, "l"), os.path.join(tmp, "r")
    os.makedirs(left)
    os.makedirs(right)
    fifo = os.path.join(left, "slow.fifo")
    os.mkfifo(fifo)
    with open(os.path.join(left, "a.txt"), "w") as f:
        f.write("alpha\n")
    sess = PtySession(BINARY, ["--lang", "en", left, right], rows=ROWS)
    sess.drain(0.3)
    focus_by_filter(sess, "slow.fifo")
    start_copy(sess)
    wfd = open_fifo_writer(fifo)
    wait_for_text(sess, " Background ")
    sess.send(KEY_ESC, wait=0.1)                                      # the progress dialog goes to the background
    wait_for_gone(sess, " Background ")
    sess.send(KEY_ESC, wait=0.05)                                     # the filter goes
    return sess, wfd, left, right


def test_queued_in_order() -> None:
    with tempfile.TemporaryDirectory(prefix="tqu1_") as tmp:
        sess, wfd, left, right = setup(tmp)
        try:
            focus_by_filter(sess, "a.txt")
            start_copy(sess)
            wait_for_text(sess, "Queued: starts when the running task ends; waiting: 1")
            sess.send(KEY_F8, wait=0.06)
            wait_for_text(sess, "Confirm Delete")
            sess.send(b"\r", wait=0.1)
            wait_for_text(sess, "Queued: starts when the running task ends; waiting: 2")
            time.sleep(0.3)
            assert not os.path.exists(os.path.join(right, "a.txt")) and os.path.exists(os.path.join(left, "a.txt")), "a queued task ran early"
            os.write(wfd, b"stream data\n")
            os.close(wfd)
            wfd = -1
            wait_until(lambda: not os.path.exists(os.path.join(left, "a.txt")), "the queued tasks ran", 5.0, sess)
            assert open(os.path.join(right, "a.txt")).read() == "alpha\n", "the queued copy did not run before the queued delete"
            assert open(os.path.join(right, "slow.fifo"), "rb").read() == b"stream data\n"
            wait_for_text(sess, "Deleted successfully")
        finally:
            safe_close(wfd)
            kill(sess)
    print("[PASS] TQU1. tasks started while one runs are queued and then run by themselves, in the order they were started")


def test_quit_drops_queue() -> None:
    with tempfile.TemporaryDirectory(prefix="tqu2_") as tmp:
        sess, wfd, left, right = setup(tmp)
        try:
            focus_by_filter(sess, "a.txt")
            start_copy(sess)
            wait_for_text(sess, "waiting: 1")
            sess.send(KEY_ESC, wait=0.05)
            sess.send(b"q", wait=0.1)
            wait_for_text(sess, "An operation is still running")
            sess.send(b"\x1b[A", wait=0.1)            # "Cancel the jobs and quit"
            sess.send(b"\r", wait=0.2)
            assert sess.wait_exit(timeout=5.0) == 0
            time.sleep(0.3)
            assert not os.path.exists(os.path.join(right, "a.txt")), "a queued task ran after quitting"
        finally:
            safe_close(wfd)
    print("[PASS] TQU2. cancelling the jobs at the exit drops the queued ones too")


def main() -> None:
    test_queued_in_order()
    test_quit_drops_queue()
    print("ALL TASK QUEUE UI TESTS PASSED.")


if __name__ == "__main__":
    main()
