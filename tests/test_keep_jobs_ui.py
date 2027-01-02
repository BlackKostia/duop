#!/usr/bin/env python3
"""Jobs that go on after Duop has ended (src/app/app_keep.c, app_keep_view.c, src/fs/task_keep.c, task_page.c, src/ui/quit_dialog.c).

KJ1 F10: staying is chosen first; "in the background" ends Duop, and the job and what waits behind it are done without it; the next start says so
KJ2 the terminal closes: the same. With keep_jobs = off it ends the jobs and nothing half done stays
KJ3 a new Duop shows the job: progress, pause, resume, Ctrl+Z after its end; a cancel reaches the worker
KJ4 a conflict while nobody is there waits, overwrites nothing, and is asked by the next Duop
KJ5 SIGKILL: of Duop with a job on pause, of the keeper: no worker stays, no folder in /tmp, the next Duop starts as always
KJ6 a login that a waiting job needs is asked by the next Duop, also after the line broke; a job that failed alone is told
KJ8 a job of root goes on; root and the password of an archive are asked by the next Duop
KJ7 quitting a Duop that only looks: the job goes on once more, or is cancelled together with what waits; the keeper of another setup is left alone
"""

import os
import signal
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_arc_password_ui import ALT_F9, SECRET, make  # noqa: E402
from test_bg_tasks import open_fifo_writer  # noqa: E402
from test_root_job import ASK as ROOT_ASK, ROOT  # noqa: E402
from test_sftp_login import ASK  # noqa: E402
from test_sftp_write_ui import F5, INSERT, Work  # noqa: E402
from test_vfs_packages import DUOP, put  # noqa: E402
from test_vfs_ui import DOWN, ENTER, Ui  # noqa: E402

ESC, ALT_J, CTRL_Z, UP, F10 = b"\x1b", b"\x1bj", b"\x1a", b"\x1b[A", b"\x1b[21~"
BEFORE, RUNNING = "Background jobs from before", "An operation is still running"


def state(pid: int) -> str:
    try:
        return Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[0]
    except OSError:
        return "-"


def kids(pid: int) -> list[int]:
    try:
        return [int(p) for p in Path(f"/proc/{pid}/task/{pid}/children").read_text().split()]
    except OSError:
        return []


def gone(*pids: int) -> bool:
    return all(state(p) in "-ZX" for p in pids)


def soon(what, note: str, timeout: float = 10) -> None:
    end = time.monotonic() + timeout
    while not what():
        assert time.monotonic() < end, note
        time.sleep(0.03)


class Keep(Work):
    """left: a folder with a stream that a copy waits for, and plain files"""

    def __init__(self, top: Path, name: str, rc: str = "", **env: str) -> None:
        super().__init__(top, name, XDG_STATE_HOME=str(top / name / "state"), **env)
        if rc:
            put(Path(self.b.env["HOME"]) / ".config/duop/duoprc", rc.encode())
            self.end()
            self.again()
        self.a = top / name / "a"
        (self.a / "to").mkdir(parents=True)
        os.mkfifo(self.a / "stream")
        for n in ("one.txt", "two.txt"):
            put(self.a / n, n.encode())
        self.goto(str(self.a))
        self.wait("stream")

    def again(self, **env: str) -> None:
        """the next Duop of the same user"""
        self.b.env.update(env)
        Ui.__init__(self, self.b)

    def copy(self, name: str) -> None:
        self.on(name)
        self.dialog(F5, "Copy", f"{self.a}/to/")

    def stream(self) -> int:
        self.copy("stream")
        fd = open_fifo_writer(str(self.a / "stream"))
        self.wait(" Background ")
        self.keys(ESC)
        self.wait("stream", " Background ")
        return fd

    def children(self) -> list[int]:
        return kids(self.s.pid)

    def worker(self) -> int:
        """the child that has the stream open"""
        for p in self.children():
            if any(os.readlink(f"/proc/{p}/fd/{f}").endswith("/stream") for f in os.listdir(f"/proc/{p}/fd")):
                return p
        raise AssertionError("no worker has the stream")

    def leave(self, *keys: bytes) -> None:
        self.keys(F10)
        self.wait(RUNNING)
        self.keys(*keys, ENTER)
        assert self.s.wait_exit(timeout=5) == 0

    def hangup(self) -> None:
        self.s._close()
        os.waitpid(self.s.pid, 0)

    def keeper(self, pid: int) -> int:
        """the process that looks after the jobs which Duop `pid` left"""
        f = Path(f"/tmp/duop-{os.getuid()}-{pid}/keep")
        soon(lambda: f.exists() and f.read_bytes()[:8] != bytes(8), "no record of a keeper")
        return int.from_bytes(f.read_bytes()[24 + 4096 : 28 + 4096], "little")

    def done(self, name: str, data: bytes | None = None) -> None:
        f = self.a / "to" / name
        soon(lambda: f.exists() and (data is None or f.read_bytes() == data), f"{name} was not copied: {os.listdir(self.a / 'to')}")


def clean(pid: int) -> bool:
    return not Path(f"/tmp/duop-{os.getuid()}-{pid}").exists()


def test_quit(top: Path) -> None:
    ui = Keep(top, "quit")
    fd = ui.stream()
    ui.copy("one.txt")
    ui.wait("waiting: 1")
    ui.keys(F10)
    ui.wait(RUNNING)
    assert "waiting: 1" in ui.screen() and "Stay in Duop" in ui.screen(), ui.screen()
    ui.keys(ENTER)
    ui.wait("stream", RUNNING)
    worker, pid = ui.worker(), ui.s.pid
    os.write(fd, b"first ")
    start = time.monotonic()
    ui.leave(DOWN)
    assert time.monotonic() - start < 3, "Duop waits for something at its end"
    keeper = ui.keeper(pid)
    assert state(worker) != "-" and not (ui.a / "to/one.txt").exists() and os.getsid(keeper) == keeper, "the worker ended with Duop"
    assert all(os.readlink(f"/proc/{p}/fd/{n}") == "/dev/null" for p in (keeper, worker) for n in range(3)), "the terminal is still held"
    time.sleep(0.3)
    os.write(fd, b"second")
    os.close(fd)
    ui.done("stream", b"first second")
    ui.done("one.txt", b"one.txt")
    soon(lambda: gone(keeper, worker) and clean(pid), "the keeper stays after the last job")
    ui.again()
    ui.wait("finished without Duop: 2")
    ui.end()
    ui.again()
    ui.s.drain(0.4)
    assert "without Duop" not in ui.screen(), ui.screen()
    ui.end()
    print("[PASS] KJ1. F10: stay, or go on in the background")


def test_hangup(top: Path) -> None:
    ui = Keep(top, "hangup")
    fd = ui.stream()
    ui.copy("one.txt")
    ui.wait("waiting: 1")
    pid = ui.s.pid
    ui.on("two.txt")
    ui.keys(b"\x1bOR")                                                 # F3: a window of its own is open
    ui.wait("File Viewer")
    ui.hangup()
    os.write(fd, b"after the end")
    os.close(fd)
    ui.done("stream", b"after the end")
    ui.done("one.txt")
    soon(lambda: clean(pid), "the keeper stays")
    print("[PASS] KJ2. a closed terminal does not end the jobs")


def test_hangup_off(top: Path) -> None:
    ui = Keep(top, "off", rc="keep_jobs = off\n")
    put(ui.a / "to/stream", b"OLD")
    ui.copy("stream")
    fd = open_fifo_writer(str(ui.a / "stream"))
    ui.wait("Overwrite")
    ui.keys(b"o")
    os.write(fd, b"half")
    soon(lambda: any(n.startswith(".duop") for n in os.listdir(ui.a / "to")), "the copy has not begun")
    worker, pid = ui.worker(), ui.s.pid
    ui.hangup()
    soon(lambda: gone(worker), "a worker stays")
    os.close(fd)
    assert os.listdir(ui.a / "to") == ["stream"] and (ui.a / "to/stream").read_bytes() == b"OLD", os.listdir(ui.a / "to")
    ui.again()
    soon(lambda: clean(pid), "the next Duop leaves the folder in /tmp")
    ui.end()
    print("[PASS] KJ2. keep_jobs = off: it does, and leaves nothing half done")


def test_look(top: Path) -> None:
    ui = Keep(top, "look")
    fd = ui.stream()
    worker, pid = ui.worker(), ui.s.pid
    ui.leave(DOWN)
    keeper = ui.keeper(pid)
    ui.again()
    ui.wait(BEFORE)
    ui.keys(ALT_J)
    ui.wait(" Background ")
    os.write(fd, b"x" * 1000)
    ui.wait("1000")
    ui.keys(b"p")
    ui.wait("Paused")
    os.write(fd, b"y" * 500)
    time.sleep(0.3)
    sizes = [f.stat().st_size for f in (ui.a / "to").iterdir()]
    assert sizes == [1000], f"a job on pause writes: {sizes}"
    ui.keys(b"p")
    ui.wait(" Pause ")
    os.close(fd)
    ui.done("stream", b"x" * 1000 + b"y" * 500)
    ui.wait("successfully")
    soon(lambda: gone(keeper, worker) and clean(pid), "the keeper stays")
    ui.keys(CTRL_Z)
    ui.wait("Undone")
    assert not (ui.a / "to/stream").exists()
    ui.goto(str(ui.a))
    ui.wait("one.txt")
    fd = ui.stream()
    worker, pid = ui.worker(), ui.s.pid
    os.write(fd, b"half")
    ui.leave(DOWN)
    keeper = ui.keeper(pid)
    ui.again()
    ui.wait(BEFORE)
    ui.keys(ALT_J)
    ui.wait(" Background ")
    ui.keys(b"c")
    ui.wait("cancel")
    soon(lambda: gone(keeper, worker) and clean(pid), "the cancel does not reach the worker")
    os.close(fd)
    assert not os.listdir(ui.a / "to"), os.listdir(ui.a / "to")
    ui.end()
    print("[PASS] KJ3. the next Duop shows the job, pauses, cancels and undoes it")


def test_conflict(top: Path) -> None:
    ui = Keep(top, "conflict")
    fd = ui.stream()
    put(ui.a / "to/one.txt", b"OLD")
    ui.on("one.txt")
    ui.keys(INSERT, DOWN, INSERT)                                      # the stream lies between them
    ui.dialog(F5, "Copy", f"{ui.a}/to/")
    ui.wait("waiting: 1")
    pid = ui.s.pid
    ui.hangup()
    os.close(fd)
    ui.done("stream")
    time.sleep(0.6)
    assert (ui.a / "to/one.txt").read_bytes() == b"OLD" and not (ui.a / "to/two.txt").exists(), "nobody was asked"
    ui.again()
    ui.wait("Overwrite")
    assert "one.txt" in ui.screen(), ui.screen()
    ui.keys(b"s")
    ui.done("two.txt")
    soon(lambda: clean(pid), "the keeper stays")
    assert (ui.a / "to/one.txt").read_bytes() == b"OLD"
    ui.end()
    print("[PASS] KJ4. a conflict waits for the next Duop")


def test_kill(top: Path) -> None:
    ui = Keep(top, "kill")
    fd = ui.stream()
    worker = ui.worker()
    ui.keys(ALT_J)
    ui.wait(" Pause ")
    ui.keys(b"p")
    ui.wait("Paused")
    ui.end()
    soon(lambda: gone(worker), "a worker on pause outlives a Duop that was killed")
    os.close(fd)
    assert not os.listdir(ui.a / "to")
    ui.again()
    ui.goto(str(ui.a))
    ui.wait("one.txt")
    fd = ui.stream()
    ui.keys(ALT_J)
    ui.wait(" Pause ")
    ui.keys(b"p")
    ui.wait("Paused")
    ui.keys(ESC)
    worker, pid = ui.worker(), ui.s.pid
    ui.leave(DOWN)
    keeper = ui.keeper(pid)
    time.sleep(0.3)
    assert not gone(worker), "a pause does not survive the end of Duop"
    os.kill(keeper, signal.SIGKILL)
    soon(lambda: gone(worker), "a worker outlives its keeper")
    os.close(fd)
    assert not os.listdir(ui.a / "to")
    ui.again()
    ui.s.drain(0.4)
    assert BEFORE not in ui.screen() and clean(pid), ui.screen()
    ui.end()
    print("[PASS] KJ5. SIGKILL leaves no worker behind")


def test_login(top: Path) -> None:
    ui = Keep(top, "login")
    fd = ui.stream()
    ui.on("one.txt")
    ui.dialog(F5, "Copy", "sftp://pass/home/me/")
    ui.wait(ASK)
    pid = ui.s.pid
    ui.hangup()
    keeper = ui.keeper(pid)
    os.close(fd)
    ui.done("stream")
    time.sleep(0.5)
    assert not gone(keeper) and not ui.logins(), "the job that waits for a login was dropped"
    ui.again()
    ui.wait(ASK)
    ui.keys(ENTER)
    ui.wait("me@pass's password:")
    ui.keys(b"sesame\n")
    ui.until(lambda: (ui.there / "one.txt").exists(), "after the login")
    soon(lambda: gone(keeper) and clean(pid), "the keeper stays")
    ui.end()
    print("[PASS] KJ6. a login waits for the next Duop")


def test_cut(top: Path) -> None:
    """the line to a server with a password breaks while nobody is there"""
    ui = Keep(top, "cut")
    data = os.urandom(1 << 20) * 384                                    # enough that a fast machine is still sending
    put(ui.a / "one.txt", data)
    ui.goto("sftp://pass/home/me")
    ui.wait(ASK)
    ui.keys(ENTER)
    ui.wait("me@pass's password:")
    ui.keys(b"sesame\n")
    ui.wait("hello.txt")
    ui.goto(str(ui.a))
    ui.on("one.txt")
    ui.dialog(F5, "Copy", "sftp://pass/home/me/")
    line = 0

    def sends() -> bool | int:
        nonlocal line
        line = next((c for w in ui.children() for c in kids(w) if "sftp" in Path(f"/proc/{c}/cmdline").read_text()), 0)
        return line and any(f.stat().st_size > 1 << 18 for f in ui.there.iterdir() if f.is_file())     # kill(0) would stop the test itself

    soon(sends, "nothing is sent")
    os.kill(line, signal.SIGSTOP)
    pid = ui.s.pid
    ui.hangup()
    keeper = ui.keeper(pid)
    (ui.b.root.parent / "connected-pass").unlink()
    os.kill(line, signal.SIGKILL)
    time.sleep(1)
    assert not gone(keeper), "the job was dropped"
    assert not (ui.there / "one.txt").exists()
    ui.again()
    ui.wait(ASK)
    ui.keys(ENTER)
    ui.wait("me@pass's password:")
    ui.keys(b"sesame\n")
    soon(lambda: (ui.there / "one.txt").exists(), "the copy does not go on")
    assert (ui.there / "one.txt").read_bytes() == data
    soon(lambda: gone(keeper) and clean(pid), "the keeper stays")
    ui.end()
    print("[PASS] KJ6. a broken line: the copy goes on after the login")


def test_failed(top: Path) -> None:
    ui = Keep(top, "failed")
    fd = ui.stream()
    ui.copy("one.txt")
    ui.wait("waiting: 1")
    ui.leave(DOWN)
    (ui.a / "one.txt").unlink()
    os.close(fd)
    time.sleep(0.5)
    ui.again()
    ui.wait("failed: 1: ")
    assert "not found" in ui.screen(), ui.screen()
    ui.end()
    print("[PASS] KJ6. a job that failed without Duop is told")


def test_root(top: Path) -> None:
    """a job of root goes on as well; one that turns out to need root is asked by the next Duop"""
    ui = Keep(top, "root")
    (ui.b.bin / "sudo").write_text(f'#!/bin/sh\nPATH=/usr/bin:/bin exec {" ".join(ROOT)} "$@"\n')
    (ui.b.bin / "sudo").chmod(0o755)
    (ui.a / "to").chmod(0o500)
    ui.copy("stream")
    os.close(open_fifo_writer(str(ui.a / "stream")))
    ui.wait(ROOT_ASK)
    ui.keys(ENTER)
    fd = open_fifo_writer(str(ui.a / "stream"))
    ui.wait(" Background ")
    ui.keys(ESC)
    ui.wait("stream", " Background ")
    ui.copy("one.txt")
    ui.wait("waiting: 1")
    os.write(fd, b"half ")
    pid = ui.s.pid
    ui.hangup()
    keeper = ui.keeper(pid)
    time.sleep(0.5)
    os.write(fd, b"whole")
    os.close(fd)
    ui.done("stream", b"half whole")
    time.sleep(0.5)
    assert not gone(keeper) and not (ui.a / "to/one.txt").exists(), "the job that needs root was dropped"
    ui.again()
    ui.wait(ROOT_ASK)
    ui.keys(ENTER)
    ui.done("one.txt", b"one.txt")
    soon(lambda: gone(keeper) and clean(pid), "the keeper stays")
    (ui.a / "to").chmod(0o700)
    ui.end()
    print("[PASS] KJ8. root")


def test_secret(top: Path) -> None:
    ui = Keep(top, "secret")
    put(ui.a / "e.zip", make(str(top)))
    ui.goto(str(ui.a))
    ui.wait("e.zip")
    fd = ui.stream()
    ui.on("e.zip")
    ui.dialog(ALT_F9, "Unpack", f"{ui.a}/to/")
    ui.wait("waiting: 1")
    pid = ui.s.pid
    ui.leave(DOWN)
    os.close(fd)
    ui.done("stream")
    time.sleep(0.5)
    assert os.listdir(ui.a / "to") == ["stream"]
    ui.again()
    ui.wait("Encrypted Archive")
    ui.keys(SECRET.encode(), ENTER)
    soon(lambda: len(os.listdir(ui.a / "to")) > 1, "nothing was unpacked")
    soon(lambda: clean(pid), "the keeper stays")
    ui.end()
    print("[PASS] KJ8. the password of an archive")


def test_quit_again(top: Path) -> None:
    ui = Keep(top, "twice")
    fd = ui.stream()
    ui.copy("one.txt")
    ui.wait("waiting: 1")
    worker, pid = ui.worker(), ui.s.pid
    ui.leave(DOWN)
    keeper = ui.keeper(pid)
    other = Work(top, "other", XDG_STATE_HOME=str(top / "other/state"))
    other.s.drain(0.4)
    assert BEFORE not in other.screen(), other.screen()
    other.end()
    for _ in range(2):
        ui.again()
        ui.wait(BEFORE)
        ui.leave(DOWN)
        assert not gone(keeper) and not gone(worker), "looking on ended the job"
    ui.again()
    ui.wait(BEFORE)
    ui.hangup()
    time.sleep(0.3)
    assert not gone(keeper) and not gone(worker), "a second closed terminal ended the job"
    ui.again()
    ui.wait(BEFORE)
    ui.leave(UP)
    soon(lambda: gone(keeper, worker) and clean(pid), "the jobs were not cancelled")
    os.close(fd)
    assert not os.listdir(ui.a / "to"), os.listdir(ui.a / "to")
    print("[PASS] KJ7. quitting once more")


TESTS = [test_quit, test_hangup, test_hangup_off, test_look, test_conflict, test_kill, test_login, test_cut, test_failed, test_quit_again, test_root, test_secret]


def main() -> None:
    chosen = [t for t in TESTS if not sys.argv[1:] or t.__name__[5:] in sys.argv[1:]]
    assert Path(DUOP).exists()
    with tempfile.TemporaryDirectory(prefix="kj_", dir="/tmp") as d, ThreadPoolExecutor(3) as pool:
        jobs = [(t.__name__, pool.submit(t, Path(d).resolve())) for t in chosen]
        bad = [(n, e) for n, j in jobs if (e := j.exception())]
        for n, e in bad:
            print(f"[FAIL] {n}: {type(e).__name__}: {e}")
    assert not bad, [n for n, _ in bad]
    print("ALL KEPT JOB TESTS PASSED.")


if __name__ == "__main__":
    main()
