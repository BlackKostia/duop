#!/usr/bin/env python3
"""Alt+O, who uses the file (src/app/app_locks.c, src/ui/locks_dialog.c) on a real process through a pty.

LU1 the window shows PID, program and access of every holder;  Esc closes it and leaves no child process or wake-up behind
LU2 T asks first: any key but Enter leaves the process alone, Enter ends exactly the chosen one and the list is made anew;  R refreshes
LU3 on ".." the folder that is shown; through the palette; a small terminal;  LU4 a mount point: F6 says why it is busy, the window says so too
LU5 Ukrainian, with the Ukrainian layout
"""

import os
import signal
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_bg_tasks import BINARY, KEY_ESC, ROWS, focus_by_filter, wait_for_gone, wait_for_text  # noqa: E402
from test_pty import PtySession  # noqa: E402

ALT_O, ENTER, DOWN, F2 = b"\x1bo", b"\r", b"\x1b[B", b"\x1bOQ"
HOLD = "import os,signal,sys;f=os.open(sys.argv[1],int(sys.argv[2]));print(1,flush=True);signal.pause()"


class Session:
    def __init__(self, tmp: str, lang: str = "en", cols: int = 120, rows: int = ROWS, binary: str = BINARY, args=()):
        self.dir = os.path.join(tmp, "l")
        os.makedirs(self.dir, exist_ok=True)
        os.makedirs(os.path.join(tmp, "r"), exist_ok=True)
        self.file, self.kids = os.path.join(self.dir, "held.txt"), []
        with open(self.file, "w") as f:
            f.write("text\n")
        self.s = PtySession(binary, [*args, "--lang", lang, self.dir, os.path.join(tmp, "r")], cols=cols, rows=rows, extra_env={"HOME": tmp})
        self.s.drain(0.3)

    def hold(self, flags: int) -> subprocess.Popen:
        p = subprocess.Popen([sys.executable, "-c", HOLD, self.file, str(flags)], stdout=subprocess.PIPE, cwd="/")
        assert p.stdout.readline() == b"1\n"
        self.kids.append(p)
        return p

    def text(self) -> str:
        return self.s.vt.full_text()

    def key(self, key: bytes, wait: str) -> str:
        self.s.send(key, wait=0.05)
        wait_for_text(self.s, wait)
        return self.text()

    def row(self, pid: int) -> str:
        return next((ln for ln in self.text().splitlines() if f" {pid} " in ln), "")

    def children(self) -> list[str]:
        with open(f"/proc/{self.s.pid}/task/{self.s.pid}/children") as f:
            return f.read().split()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        for p in self.kids:
            p.kill()
            p.wait()
        try:
            os.kill(self.s.pid, 9)
            os.waitpid(self.s.pid, 0)
            os.close(self.s.master)
        except OSError:
            pass


def switches(pid: int) -> int:
    with open(f"/proc/{pid}/status") as f:
        return sum(int(ln.split()[1]) for ln in f if "ctxt_switches" in ln)


def test_list(tmp: str) -> None:
    with Session(tmp) as c:
        kids = c.children()
        a, b = c.hold(os.O_RDONLY), c.hold(os.O_RDWR)
        focus_by_filter(c.s, "held")
        c.key(ALT_O, "Programs: 2")
        assert "python" in c.row(a.pid) and c.row(a.pid).split("python")[1].split()[1] == "reads", c.row(a.pid)
        assert "reads, writes" in c.row(b.pid) and "held.txt" in c.text(), c.row(b.pid)
        time.sleep(0.2)
        n = switches(c.s.pid)
        time.sleep(1)
        assert switches(c.s.pid) - n <= 3, "the window wakes up at rest"
        c.s.send(KEY_ESC)
        wait_for_gone(c.s, "Who Uses")
        assert c.children() == kids, (kids, c.children())
        for _ in range(5):                                              # closed while the scan runs
            c.s.send(ALT_O, wait=0.0)
            c.s.send(KEY_ESC, wait=0.1)
        c.key(ALT_O, "Programs: 2")
        c.s.send(KEY_ESC, wait=0.2)
        assert c.children() == kids and "Who Uses" not in c.text(), (kids, c.children())
    print("[PASS] LU1. PID, program and access of every holder; nothing is left when the window closes")


def test_term(tmp: str) -> None:
    with Session(tmp) as c:
        a, b = sorted((c.hold(os.O_RDONLY), c.hold(os.O_WRONLY)), key=lambda p: p.pid)
        focus_by_filter(c.s, "held")
        c.key(ALT_O, "Programs: 2")
        c.key(b"t", f"({a.pid})?")
        c.s.send(b"y", wait=0.2)
        assert "SIGTERM" not in c.text() and a.poll() is None, c.text()
        c.s.send(ENTER, wait=0.2)                                       # without a question Enter does nothing
        assert "Programs: 2" in c.text() and a.poll() is None
        c.s.send(DOWN, wait=0.05)
        c.key(b"t", f"({b.pid})?")
        c.key(ENTER, "SIGTERM is sent")
        assert b.wait(5) == -signal.SIGTERM and a.poll() is None
        wait_for_text(c.s, "Programs: 1")
        assert c.row(a.pid) and not c.row(b.pid)
        c.key(b"t", f"({a.pid})?")
        a.kill()
        a.wait()
        c.key(ENTER, "It had already ended")
        wait_for_text(c.s, "No program was seen")
        d = c.hold(os.O_RDONLY)
        c.key(b"r", "Programs: 1")
        assert c.row(d.pid) and "already ended" not in c.text()
    print("[PASS] LU2. SIGTERM only after Enter, only to the chosen process; the list is made anew")


def test_ways(tmp: str) -> None:
    with Session(tmp, cols=60, rows=14) as c:
        a = c.hold(os.O_RDONLY)
        c.key(ALT_O, "Programs: 1")                                     # the cursor is on ".."
        assert c.row(a.pid) and "/l/.." not in c.text() and "mount point" not in c.text(), c.text()
        c.s.send(KEY_ESC)
        wait_for_gone(c.s, "Programs")
        focus_by_filter(c.s, "held")
        c.s.send(b"\x0b", wait=0.2)
        c.s.send(b"Who Uses", wait=0.2)
        c.key(ENTER, "Programs: 1")
    print("[PASS] LU3. the folder shown on '..', the palette, a small terminal")


def test_mount(tmp: str) -> None:
    if subprocess.run(["unshare", "-Urm", "true"], capture_output=True).returncode:
        print("[SKIP] LU4: user namespaces are not allowed here")
        return
    mnt = os.path.join(tmp, "l", "mnt")
    os.makedirs(mnt)
    with Session(tmp, binary="/usr/bin/unshare", args=["-Urm", "sh", "-c", 'mount -t tmpfs t "$0" && exec "$@"', mnt, BINARY]) as c:
        focus_by_filter(c.s, "mnt")
        c.s.send(F2, wait=0.2)
        c.s.send(b"x\r", wait=0.2)
        wait_for_text(c.s, "Alt+O shows who")
        c.key(ALT_O, "It is a mount point")
    print("[PASS] LU4. a mount point: the error leads to Alt+O, the window tells why")


def test_uk(tmp: str) -> None:
    with Session(tmp, lang="uk") as c:
        a = c.hold(os.O_RDONLY)
        focus_by_filter(c.s, "held")
        c.key("\x1bщ".encode(), "Програм: 1")
        assert "читає" in c.row(a.pid) and "Хто тримає файл" in c.text()
        c.key("е".encode(), f"({a.pid})?")
        c.key(ENTER, "SIGTERM надіслано")
        assert a.wait(5) == -signal.SIGTERM
    print("[PASS] LU5. Ukrainian texts and layout")


def main() -> int:
    for test in (test_list, test_term, test_ways, test_mount, test_uk):
        with tempfile.TemporaryDirectory(prefix="duop_lu_") as tmp:
            test(tmp)
    print("ALL FILE HOLDER UI TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
