#!/usr/bin/env python3
"""Following a file in the F3 viewer (src/ui/viewer_follow.c) on a real process through a pty.

FV1 F goes to the end and shows [FOLLOW]; what is appended appears by itself, a burst ends with its last line, line numbers stay right
FV2 scrolling up pauses ([PAUSED], the view stays put), End resumes; F again stops
FV3 truncation, rotation (rename + a new file) and a file that is gone for a while ([WAITING]); a file that was empty; a symlink into another folder
FV4 at rest the process does not wake up; Esc and H release the watch
FV5 the Ukrainian layout and badge; no following in Hex mode or of a file that is not on a disk
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_bg_tasks import BINARY, KEY_ESC, ROWS, focus_by_filter, wait_for_gone, wait_for_text  # noqa: E402
from test_pty import PtySession  # noqa: E402

F3, UP, END = b"\x1bOR", b"\x1b[A", b"\x1b[F"


class View:
    """The viewer open on `target` (default: the file itself); the log lies in its own folder, away from both panes"""

    def __init__(self, tmp: str, text: str, lang: str = "en", link: bool = False):
        self.dir, self.logs = os.path.join(tmp, "l"), os.path.join(tmp, "logs")
        for d in (self.dir, self.logs, os.path.join(tmp, "r")):
            os.makedirs(d)
        self.log = os.path.join(self.logs if link else self.dir, "app.log")
        with open(self.log, "w") as f:
            f.write(text)
        if link:
            os.symlink(self.log, os.path.join(self.dir, "app.log"))
        self.s = PtySession(BINARY, ["--lang", lang, self.dir, os.path.join(tmp, "r")], cols=120, rows=ROWS, extra_env={"HOME": tmp})
        self.s.drain(0.3)
        focus_by_filter(self.s, "app.log")
        self.s.send(F3, wait=0.3)

    def append(self, text: str) -> None:
        with open(self.log, "a") as f:
            f.write(text)

    def text(self) -> str:
        return self.s.vt.full_text()

    def watches(self) -> int:
        n, d = 0, f"/proc/{self.s.pid}/fd"
        for fd in os.listdir(d):
            try:
                n += "inotify" in os.readlink(f"{d}/{fd}")
            except OSError:
                pass
        return n

    def wakeups(self) -> int:
        with open(f"/proc/{self.s.pid}/status") as f:
            return sum(int(ln.split()[1]) for ln in f if "ctxt_switches" in ln)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        try:
            os.kill(self.s.pid, 9)
            os.waitpid(self.s.pid, 0)
            os.close(self.s.master)
        except OSError:
            pass


LINES = "".join(f"line {i}\n" for i in range(1, 101))


def test_append(tmp: str) -> None:
    with View(tmp, LINES) as v:
        assert "line 100" not in v.text()
        v.s.send(b"f", wait=0.2)
        wait_for_text(v.s, "[FOLLOW]")
        wait_for_text(v.s, "line 100")
        v.append("fresh one\n")
        wait_for_text(v.s, "101    fresh one")
        for i in range(500):
            v.append(f"burst {i}\n")
        wait_for_text(v.s, "601    burst 499")
        v.append("no newline")
        wait_for_text(v.s, "602    no newline")
        v.append(" yet\n")
        wait_for_text(v.s, "602    no newline yet")
    print("[PASS] FV1. F goes to the end; appended lines, a burst and an unfinished line appear by themselves with the right numbers")


def test_pause(tmp: str) -> None:
    with View(tmp, LINES) as v:
        v.s.send(b"F", wait=0.2)
        wait_for_text(v.s, "line 100")
        v.s.send(UP, wait=0.2)
        wait_for_text(v.s, "[PAUSED]")
        wait_for_gone(v.s, "line 100")
        v.append("later\n")
        v.s.drain(0.5)
        assert "later" not in v.text() and "line 99" in v.text(), v.text()
        v.s.send(END, wait=0.2)
        wait_for_text(v.s, "[FOLLOW]")
        wait_for_text(v.s, "101    later")
        v.s.send(b"f", wait=0.2)
        wait_for_gone(v.s, "[FOLLOW]")
        v.append("unseen\n")
        v.s.drain(0.4)
        assert "unseen" not in v.text()
        assert v.watches() == 1
    print("[PASS] FV2. scrolling up pauses, End resumes with what came meanwhile, F stops")


def test_replaced(tmp: str) -> None:
    for link in (False, True):
        with View(os.path.join(tmp, str(link)), LINES, link=link) as v:
            v.s.send(b"f", wait=0.2)
            wait_for_text(v.s, "line 100")
            with open(v.log, "w") as f:
                f.write("after the cut\n")
            wait_for_text(v.s, "1      after the cut")
            wait_for_gone(v.s, "line 100")
            os.rename(v.log, v.log + ".1")
            wait_for_text(v.s, "[WAITING]")
            assert "after the cut" in v.text()
            with open(v.log, "w") as f:
                f.write("new file\n")
            wait_for_text(v.s, "1      new file")
            wait_for_text(v.s, "[FOLLOW]")
            v.append("goes on\n")
            wait_for_text(v.s, "2      goes on")
            os.unlink(v.log)
            wait_for_text(v.s, "[WAITING]")
            with open(v.log + ".tmp", "w") as f:
                f.write("moved here\n")
            os.rename(v.log + ".tmp", v.log)
            wait_for_text(v.s, "1      moved here")
    with View(os.path.join(tmp, "empty"), "") as v:
        v.s.send(b"f", wait=0.2)
        wait_for_text(v.s, "[FOLLOW]")
        v.append("first\n")
        wait_for_text(v.s, "1      first")
    print("[PASS] FV3. truncation, rotation, a file gone for a while and an empty one; also through a symlink into another folder")


def test_rest(tmp: str) -> None:
    with View(tmp, LINES) as v:
        assert v.watches() == 1
        v.s.send(b"f", wait=0.3)
        wait_for_text(v.s, "[FOLLOW]")
        assert v.watches() == 2
        v.s.drain(6.0 if "aarch64" in BINARY else 0.6)
        before = v.wakeups()
        time.sleep(1.5)
        assert v.wakeups() - before <= 1, "the viewer wakes up at rest"
        v.s.send(b"h", wait=0.2)
        assert v.watches() == 1 and "[FOLLOW]" not in v.text()
        v.s.send(b"f", wait=0.2)                                           # Hex mode: nothing to follow
        assert v.watches() == 1
        v.s.send(b"h", wait=0.2)
        assert "[FOLLOW]" not in v.text()
        v.s.send(b"f", wait=0.2)
        wait_for_text(v.s, "[FOLLOW]")
        v.s.send(KEY_ESC, wait=0.3)
        wait_for_gone(v.s, "[FOLLOW]")
        assert v.watches() == 1
        v.append("still fine\n")
        v.s.drain(0.3)
        v.s.send(F3, wait=0.3)
        wait_for_text(v.s, "line 1")
    print("[PASS] FV4. no wakeups at rest; H and Esc release the watch")


def test_uk_and_refusal(tmp: str) -> None:
    with View(os.path.join(tmp, "uk"), LINES, lang="uk") as v:
        v.s.send("а".encode(), wait=0.2)
        wait_for_text(v.s, "[СТЕЖУ]")
        v.append("рядок\n")
        wait_for_text(v.s, "101    рядок")
    with View(os.path.join(tmp, "proc"), "x\n") as v:
        v.s.send(KEY_ESC, wait=0.2)
        os.unlink(v.log)
        os.symlink("/dev/null", v.log)
        v.s.send(KEY_ESC, wait=0.2)                                        # the filter off
        v.s.send(b"\x12", wait=0.3)
        focus_by_filter(v.s, "app.log")
        v.s.send(F3, wait=0.3)
        wait_for_text(v.s, "F: Follow")
        v.s.send(b"f", wait=0.2)
        wait_for_text(v.s, "[Only a regular file can be followed]")
        assert v.watches() == 1
    print("[PASS] FV5. Ukrainian layout and badge; a file that is not on a disk is refused")


def main() -> None:
    for test in (test_append, test_pause, test_replaced, test_rest, test_uk_and_refusal):
        with tempfile.TemporaryDirectory(prefix="fv_") as tmp:
            test(tmp)
    print("ALL VIEWER FOLLOW UI TESTS PASSED.")


if __name__ == "__main__":
    main()
