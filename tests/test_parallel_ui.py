#!/usr/bin/env python3
"""Several jobs at once on different disks and hosts (src/app/app_task_lane.c, src/fs/task_claim.c): /tmp, /dev/shm and the servers of tests/vfs_fakes.py.

PU1 a copy on the other disk is done while one waits for its source; one on the same disk waits its turn; parallel_jobs = 1 makes every one wait
PU2 the status line counts them, the window goes from one to the other; pause and cancel are for the one that it shows
PU3 a conflict of a job in the back comes to the front, its answer goes to that job; one that failed (SIGKILL) says so, the other one goes on
PU4 Ctrl+Z takes back each job by itself, never while one runs
PU5 quitting asks, says how many there are and stops all of them; after SIGKILL of the interface no worker stays
PU6 two servers at once; a second job for the same one waits; a login that one job needs does not stop the other one
"""

import os
import signal
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_bg_tasks import open_fifo_writer  # noqa: E402
from test_sftp_login import ASK  # noqa: E402
from test_sftp_write_ui import F5, INSERT, Work  # noqa: E402
from test_vfs_packages import put  # noqa: E402
from test_vfs_ui import DOWN, ENTER  # noqa: E402

ESC, ALT_J, CTRL_Z, UP = b"\x1b", b"\x1bj", b"\x1a", b"\x1b[A"
QUEUED = "Queued: starts"


class Two(Work):
    """left: the folder a (on /tmp) with a stream that a copy waits for, and b (on /dev/shm) with one as well"""

    def __init__(self, top: Path, shm: Path, name: str, **env: str) -> None:
        super().__init__(top, name, **env)
        self.wait("hello.txt")
        self.a, self.b_ = top / name / "a", shm / name
        for d in (self.a, self.b_):
            (d / "to").mkdir(parents=True)
            os.mkfifo(d / "stream")
            put(d / "plain.txt", d.parent.name.encode())
        self.go(self.a)

    def go(self, d: Path) -> None:
        self.goto(str(d))
        self.wait("stream")
        self.until(lambda: str(d)[-12:] in self.screen() and "plain.txt" in self.names(), str(d))

    def copy(self, name: str, to: Path) -> None:
        self.on(name)
        self.dialog(F5, "Copy", f"{to}/")

    def stream(self, d: Path) -> int:
        """the copy of the stream of d runs in the background: the writing end"""
        self.go(d)
        self.copy("stream", d / "to")
        fd = open_fifo_writer(str(d / "stream"))
        self.wait(" Background ")
        self.keys(ESC)
        self.wait("stream", " Background ")
        return fd

    def workers(self) -> list[int]:
        return [int(p) for p in Path(f"/proc/{self.s.pid}/task/{self.s.pid}/children").read_text().split()]


def feed(fd: int, data: bytes) -> None:
    os.write(fd, data)
    os.close(fd)


def alive(pid: int) -> bool:
    try:
        return Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[0] not in "ZX"
    except OSError:
        return False


def test_disks(top: Path, shm: Path) -> None:
    ui = Two(top, shm, "disks")
    fd = ui.stream(ui.a)
    ui.copy("plain.txt", ui.a / "to")
    ui.wait(QUEUED)
    ui.go(ui.b_)
    ui.copy("plain.txt", ui.b_ / "to")
    ui.until(lambda: (ui.b_ / "to/plain.txt").exists(), "the other disk is free")
    assert not (ui.a / "to/plain.txt").exists() and len(ui.workers()) >= 1, ui.screen()
    feed(fd, b"A")
    ui.until(lambda: (ui.a / "to/plain.txt").exists(), "the one that waited")
    assert (ui.a / "to/stream").read_bytes() == b"A"
    ui.end()
    print("[PASS] PU1. another disk: at once; the same disk: one after the other")


def test_one_at_a_time(top: Path, shm: Path) -> None:
    conf = top / "conf"
    put(conf / "duop/duoprc", b"parallel_jobs = 1\n")
    ui = Two(top, shm, "single", XDG_CONFIG_HOME=str(conf))
    fd = ui.stream(ui.a)
    ui.go(ui.b_)
    ui.copy("plain.txt", ui.b_ / "to")
    ui.wait(QUEUED)
    assert not (ui.b_ / "to/plain.txt").exists()
    feed(fd, b"A")
    ui.until(lambda: (ui.b_ / "to/plain.txt").exists(), "after the first one")
    ui.end()
    print("[PASS] PU1b. parallel_jobs = 1")


def test_window(top: Path, shm: Path) -> None:
    ui = Two(top, shm, "window")
    fa, fb = ui.stream(ui.a), ui.stream(ui.b_)
    ui.wait("Tasks: 2")
    ui.keys(ALT_J)
    ui.wait("other tasks: 2/2")
    ui.keys(DOWN)
    ui.wait("other tasks: 1/2")
    ui.keys(b"p")                                                     # Pause: the first one
    ui.wait("Resume")
    ui.keys(UP)
    ui.wait("other tasks: 2/2", "Resume")
    feed(fb, b"B")
    ui.until(lambda: (ui.b_ / "to/stream").exists(), "the one that is not paused")
    ui.wait("stream", "Tasks: 2")
    ui.keys(ALT_J)
    ui.wait("Resume", "other tasks")
    ui.keys(b"p")
    ui.wait("Pause", "Resume")
    ui.keys(ESC)
    (ui.b_ / "to/stream").rename(ui.b_ / "to/first")
    fb = ui.stream(ui.b_)
    ui.wait("Tasks: 2")
    ui.keys(ALT_J)
    ui.wait("other tasks: 2/2")
    ui.keys(b"c")
    ui.until(lambda: "Tasks: 2" not in ui.screen() and len(ui.workers()) == 1, "one is canceled")
    os.close(fb)
    feed(fa, b"A")
    ui.until(lambda: (ui.a / "to/stream").exists() and (ui.a / "to/stream").read_bytes() == b"A", "the other one is not")
    assert (ui.b_ / "to/first").read_bytes() == b"B" and os.listdir(ui.b_ / "to") == ["first"]
    ui.end()
    print("[PASS] PU2. the window goes from job to job, pause and cancel are for the one it shows")


def test_conflict(top: Path, shm: Path) -> None:
    ui = Two(top, shm, "conflict")
    put(ui.a / "to/zz.txt", b"OLD")
    put(ui.a / "zz.txt", b"NEW")
    ui.go(ui.a)
    ui.on("stream")
    ui.keys(INSERT, INSERT)
    ui.dialog(F5, "Copy", f"{ui.a}/to/")
    fa = open_fifo_writer(str(ui.a / "stream"))
    ui.wait(" Background ")
    ui.keys(ESC)
    fb = ui.stream(ui.b_)
    feed(fa, b"A")
    ui.wait("zz.txt")
    ui.wait("Overwrite")
    ui.keys(b"s")
    ui.until(lambda: (ui.a / "to/stream").exists() and "Tasks: 2" not in ui.screen() and len(ui.workers()) == 1, "answered")
    assert (ui.a / "to/zz.txt").read_bytes() == b"OLD"
    os.kill(ui.workers()[0], signal.SIGKILL)
    ui.wait("✗")
    os.close(fb)
    assert not ui.workers() and not (ui.b_ / "to/stream").exists(), ui.screen()
    ui.end()
    print("[PASS] PU3. a conflict of the job in the back, a worker that dies")


def test_undo(top: Path, shm: Path) -> None:
    ui = Two(top, shm, "undo")
    fd = ui.stream(ui.a)
    ui.go(ui.b_)
    ui.copy("plain.txt", ui.b_ / "to")
    ui.until(lambda: (ui.b_ / "to/plain.txt").exists(), "copied")
    ui.wait("successfully")
    ui.keys(CTRL_Z)
    ui.wait("Another background operation is running")
    assert (ui.b_ / "to/plain.txt").exists()
    feed(fd, b"A")
    ui.until(lambda: (ui.a / "to/stream").exists() and not ui.workers(), "the stream")
    ui.wait("successfully")
    ui.keys(CTRL_Z)
    ui.until(lambda: not (ui.a / "to/stream").exists(), "the last one that ended")
    assert (ui.b_ / "to/plain.txt").exists()
    ui.wait("Undone")
    ui.keys(CTRL_Z)
    ui.until(lambda: not (ui.b_ / "to/plain.txt").exists(), "the one before")
    ui.end()
    print("[PASS] PU4. Ctrl+Z job by job")


def test_quit(top: Path, shm: Path) -> None:
    for how in ("quit", "kill"):
        ui = Two(top, shm, how)
        fds = ui.stream(ui.a), ui.stream(ui.b_)
        pids = ui.workers()
        assert len(pids) == 2, pids
        if how == "quit":
            ui.keys(b"q")
            ui.wait("still running")
            assert "(+1)" in ui.screen(), ui.screen()
            ui.keys(UP, ENTER)                # from "Stay" up to "Cancel the jobs and quit"
            assert ui.s.wait_exit(timeout=8) == 0
        else:
            ui.end()
        end = time.monotonic() + 8
        while any(map(alive, pids)):
            assert time.monotonic() < end, f"a worker stays after {how}"
            time.sleep(0.05)
        for fd in fds:
            os.close(fd)
        left = os.listdir(ui.a / "to") + os.listdir(ui.b_ / "to")
        assert "stream" not in left and (how == "kill" or not left), left
    print("[PASS] PU5. quitting and SIGKILL end every worker, no half of a file has a real name")


def test_hosts(top: Path) -> None:
    ui = Work(top, "hosts", host="held")
    hold = top / "hosts/hold"
    put(hold, b"")
    ui.wait("hello.txt")
    ui.on("hello.txt")
    ui.dialog(F5, "Copy", f"{ui.dir}/one.txt")
    ui.wait(" Background ")
    ui.keys(ESC)
    ui.dialog(F5, "Copy", f"{ui.dir}/same.txt")
    ui.wait(QUEUED)
    ui.goto("sftp://ok/home/me")
    ui.wait("hello.txt", "sftp://held")
    ui.on("hello.txt")
    ui.dialog(F5, "Copy", f"{ui.dir}/two.txt")
    ui.until(lambda: (ui.dir / "two.txt").exists(), "from the other server")
    ui.goto(str(ui.dir))
    ui.wait("at_home.txt", "sftp://ok")
    ui.on("at_home.txt")
    ui.dialog(F5, "Copy", "sftp://pass/home/me/")
    ui.wait(ASK)
    assert len(ui.names(1)) > 1 and not (ui.dir / "one.txt").exists() and not (ui.dir / "same.txt").exists(), ui.screen()
    hold.unlink()
    ui.until(lambda: (ui.dir / "one.txt").exists(), "from the first one, while the question is open")
    ui.keys(ENTER)
    ui.wait("me@pass's password:")
    ui.keys(b"sesame\n")
    ui.until(lambda: (ui.there / "at_home.txt").exists() and (ui.dir / "same.txt").exists(), "after the login, and the one that waited")
    ui.end()
    print("[PASS] PU6. two servers at once, one of them twice, a login in between")


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="pu_", dir="/tmp") as d, tempfile.TemporaryDirectory(prefix="pu_", dir="/dev/shm") as m:
        top, shm = Path(d).resolve(), Path(m).resolve()
        jobs = [lambda: test_hosts(top)]
        if os.stat(top).st_dev == os.stat(shm).st_dev:
            print("[SKIP] /tmp and /dev/shm are one filesystem here")
        else:
            tests = (test_disks, test_one_at_a_time, test_window, test_conflict, test_undo, test_quit)
            jobs += [lambda f=f: f(top, shm) for f in tests]
        with ThreadPoolExecutor(4) as pool:                           # each has a Duop and folders of its own
            for done in [pool.submit(j) for j in jobs]:
                done.result()
    print("ALL PARALLEL JOB TESTS PASSED.")


if __name__ == "__main__":
    main()
