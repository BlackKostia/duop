#!/usr/bin/env python3
"""An operation without permission done again as root (src/app/app_root.c, src/fs/task_root.c, task_root_main.c).

The sudo here is a script that asks on the terminal and starts the program with `unshare -r`: root of a user namespace passes the locked folders of
this user as real root would. Where namespaces are forbidden it uses the real sudo, if that asks nothing.

RJ1 every operation: copy, move, delete, a new folder and file, a rename, rights, links; the question names it; only this one runs, in the background
RJ2 no, a wrong password, Ctrl+C, no sudo at all: nothing is done, and that is said
RJ3 a batch goes on from the entry where it stopped; the journal is written by the user; what waited in the queue follows
RJ4 a conflict, a pause and a cancel reach the process of root; it ends with the interface and leaves nothing half done
RJ5 the process of root refuses a job that is not whole, and whoever is not root
"""

import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pty_session import PtySession  # noqa: E402
from test_sftp_write_ui import CTRL_N, F2, F5, F6, F7, F8, INSERT, Work  # noqa: E402
from test_vfs_async import DUOP  # noqa: E402
from test_vfs_ui import ENTER, ESC  # noqa: E402

ASK, DONE, NO_RIGHTS = "Repeat as root", "Done as root", "Permission denied"
TAB, CTRL_C, CTRL_R = b"\t", b"\x03", b"\x12"
PAGE, PATH, JOB = 4096, 4096, 24 + 2 * 4096


def quiet(*cmd: str) -> bool:
    return subprocess.run(cmd, capture_output=True).returncode == 0


ROOT = os.environ["DUOP_TEST_ROOT"].split() if "DUOP_TEST_ROOT" in os.environ else ["unshare", "-r"] if quiet("unshare", "-r", "true") else ["/usr/bin/sudo", "-n"]
REAL = ROOT[0].endswith("/sudo")


class Ui(Work):
    def __init__(self, top: Path, name: str, ask: bool = False, tool: str = "sudo", before: tuple = (DUOP, []), alone: bool = False) -> None:
        self.top = top / name
        self.dir, self.locked, self.bin = self.top / "home", self.top / "locked", self.top / "bin"
        for d in (self.dir, self.locked, self.bin):
            d.mkdir(parents=True)
        (self.dir / "one.txt").write_text("ONE")
        (self.dir / "one.txt").chmod(0o644)
        (self.locked / "old.txt").write_text("OLD")
        (self.locked / "tree").mkdir()
        (self.locked / "tree/leaf").write_text("LEAF")
        self.locked.chmod(0o500)
        self.log = self.top / "sudo.log"
        lines = ["#!/bin/sh", f'echo "$*" >> {self.log}']
        if ask:
            lines += ["printf 'password for me: ' > /dev/tty", "read p < /dev/tty", "[ \"$p\" = sesame ] || { echo 'Sorry, try again.' >&2; exit 1; }"]
        if tool:
            (self.bin / tool).write_text("\n".join([*lines, "PATH=/usr/bin:/bin", f'HOME={self.top}/other XDG_STATE_HOME={self.top}/other exec {" ".join(ROOT)} "$@"\n']))
            (self.bin / tool).chmod(0o755)
        env = {"DUOP_TEST": str(self.top), "HOME": str(self.top), "XDG_CONFIG_HOME": str(self.top), "XDG_STATE_HOME": str(self.top / "state"),
               "PATH": f"{self.bin}:/usr/bin:/bin" if tool and not alone else str(self.bin)}
        self.s = PtySession(before[0], [*before[1], "--lang", "en", str(self.dir), str(self.locked)], cols=120, rows=30, extra_env=env)
        self.wait("old.txt")

    def until(self, what, note: str) -> None:
        end = time.monotonic() + 12
        while not what():
            assert time.monotonic() < end, f"{note}\n{self.screen()}\n{list(self.top.rglob('*'))}"
            self.s.drain(0.05)

    def yes(self, what: str) -> None:
        self.wait(ASK)
        shown = re.search(r"│  (\S.+?): (…?)(\S+(?: \(\+\d+\))?) +│", self.screen().split(ASK, 1)[1])
        assert shown and (what.endswith(shown[3]) if shown[2] else what in shown[0]), (what, self.screen())
        self.keys(ENTER)

    def done(self, what: str) -> None:
        self.yes(what)
        self.wait(DONE, ASK)

    def calls(self) -> list[str]:
        return self.log.read_text().splitlines() if self.log.exists() else []

    def mine(self, proc: Path) -> bool:
        try:
            env = (proc / "environ").read_bytes()
            return f"DUOP_TEST={self.top}".encode() in env or b"SUDO_COMMAND=" in env        # sudo gives an environment of its own
        except PermissionError:
            return True                                                # of the real root: nothing else starts these
        except OSError:
            return False

    def rooted(self) -> list[str]:
        found = []
        for p in Path("/proc").glob("[0-9]*/cmdline"):
            try:
                words = p.read_bytes().split(b"\0")
            except OSError:
                continue
            if b"--root-job" in words and self.mine(p.parent):
                found.append(p.parent.name)
        return found

    def end(self) -> None:
        self.locked.chmod(0o700)
        super().end()


def test_all(top: Path) -> None:
    ui = Ui(top, "all")
    at = ui.locked
    (ui.dir / "one.txt").chmod(0o6751)                                 # the powers of a program do not go with a copy
    ui.on("one.txt")
    ui.dialog(F5, "Copy")
    ui.done(f"Copying: {ui.dir}/one.txt")
    ui.until(lambda: "one.txt" in ui.names(1) and (at / "one.txt").read_text() == "ONE", "copy")
    st = (at / "one.txt").stat()
    assert st.st_uid == (0 if REAL else os.getuid()) and st.st_mode & 0o7777 == 0o751, oct(st.st_mode)
    assert ui.calls() == [f"{DUOP} --root-job"], ui.calls()
    ui.keys(TAB)
    ui.dialog(F7, "Directory", "made")
    ui.done(f"{at}/made")
    ui.until(lambda: (at / "made").is_dir() and "made" in ui.names(1), "mkdir")
    ui.dialog(CTRL_N, "File", "empty")
    ui.done(f"{at}/empty")
    ui.dialog(F2, "Rename", "named")
    ui.done(f"{at}/empty")
    ui.until(lambda: "named" in ui.names(1) and "empty" not in ui.names(1), "rename")
    ui.on("tree", 1)
    ui.dialog(F6, "Move", str(ui.dir / "tree"))
    ui.done(f"{at}/tree")
    assert (ui.dir / "tree/leaf").read_text() == "LEAF" and not (at / "tree").exists()
    (ui.top / "shut/in").mkdir(parents=True)
    (ui.top / "shut").chmod(0)                                         # only root can see whether the target is a folder
    ui.on("old.txt", 1)
    for to in ("in", "name"):
        ui.dialog(F5, "Copy", str(ui.top / "shut" / to))
        ui.done(f"{at}/old.txt")
    (ui.top / "shut").chmod(0o700)
    assert (ui.top / "shut/in/old.txt").read_text() == (ui.top / "shut/name").read_text() == "OLD"
    ui.on("old.txt", 1)
    ui.dialog(F8, "Delete")
    ui.done(f"{at}/old.txt")
    ui.until(lambda: not (at / "old.txt").exists() and "old.txt" not in ui.names(1), "delete")
    assert len(ui.calls()) == 8 and set(ui.calls()) == {f"{DUOP} --root-job"} and not ui.rooted(), ui.calls()
    ui.end()
    print("[PASS] RJ1. each operation, exactly that one")


def test_steps(top: Path) -> None:
    """rights and links: the windows of app_attr.c"""
    ui = Ui(top, "steps")
    ui.on("one.txt")
    for key, name in ((b"\x1bs", "soft"), (b"\x1bh", "hard")):
        ui.keys(key)
        ui.wait("link", timeout=5)
        ui.keys(b"\x7f" * 200, str(ui.locked / name).encode(), ENTER)
        ui.done(f"{ui.dir}/one.txt")
    assert os.readlink(ui.locked / "soft") == str(ui.dir / "one.txt") and (ui.locked / "hard").samefile(ui.dir / "one.txt")
    ui.end()
    refuse = ["-qq", "-o", "/dev/null", "-e", "trace=fchmodat", "-e", "inject=fchmodat:error=EPERM", DUOP]        # the only user here owns every file
    if shutil.which("strace"):
        ui = Ui(top, "rights", before=("/usr/bin/strace", refuse))
        ui.on("one.txt")
        ui.keys(b"\x1ba")
        ui.wait("Permissions (chmod")
        ui.keys(b" ")                                                  # the first box: the owner may read
        ui.keys(ENTER)
        ui.done(f"{ui.dir}/one.txt")                              # too long for the window: the name at the end stays
        assert (ui.dir / "one.txt").stat().st_mode & 0o777 == 0o244, oct((ui.dir / "one.txt").stat().st_mode)
        ui.keys(b"\x1b[21~")
        assert ui.s.wait_exit(5) == 0
        ui.locked.chmod(0o700)
    print("[PASS] RJ1. links and rights")


def test_no(top: Path) -> None:
    ui = Ui(top, "no", ask=True)
    ui.on("one.txt")
    for keys in ((ESC,), (TAB, ENTER)):
        ui.dialog(F5, "Copy")
        ui.wait(ASK)
        ui.keys(*keys)
        ui.wait(NO_RIGHTS, ASK)
    assert not ui.calls()
    ui.dialog(F5, "Copy")
    ui.yes("one.txt")
    ui.wait("password for me:")
    ui.keys(b"wrong\n")
    ui.wait("Enter goes back to Duop")
    assert "Sorry, try again." in ui.screen(), ui.screen()
    ui.keys(ENTER)
    ui.wait("root rights were not given", ASK)
    ui.dialog(F5, "Copy")
    ui.yes("one.txt")
    ui.wait("password for me:")
    ui.keys(CTRL_C)
    ui.wait("root rights were not given", "Enter goes back")
    assert not (ui.locked / "one.txt").exists() and len(ui.calls()) == 2
    ui.dialog(F5, "Copy")
    ui.yes("one.txt")
    ui.wait("password for me:")
    ui.keys(b"sesame\n")
    ui.wait(DONE)
    assert (ui.locked / "one.txt").read_text() == "ONE"
    ui.end()
    ui = Ui(top, "none", tool="")
    ui.on("one.txt")
    ui.dialog(F5, "Copy")
    ui.wait(NO_RIGHTS)
    ui.s.drain(0.4)
    assert ASK not in ui.screen(), ui.screen()
    ui.end()
    ui = Ui(top, "doas", tool="doas", alone=True)
    ui.on("one.txt")
    ui.dialog(F5, "Copy")
    ui.done("one.txt")
    ui.end()
    print("[PASS] RJ2. without a yes or the rights nothing happens")


def test_batch(top: Path) -> None:
    ui = Ui(top, "batch")
    for n in ("a", "b", "c"):
        (ui.dir / n).mkdir()
        (ui.dir / n / "in").write_text(n)
    (ui.dir / "b").chmod(0o500)                                        # its entry cannot be removed: a goes, b stops, c and one.txt are left
    ui.keys(CTRL_R)
    ui.on("a")
    ui.keys(INSERT, INSERT, INSERT)
    ui.dialog(F8, "Delete")
    ui.wait(ASK)
    assert not (ui.dir / "a").exists() and (ui.dir / "c").exists()
    ui.done(f"{ui.dir}/b (+1)")
    assert not (ui.dir / "b").exists() and not (ui.dir / "c").exists() and (ui.dir / "one.txt").exists()
    log = ui.top / "state/duop/ops.log"
    rows = [r.split("\t")[1:6] for r in log.read_text().splitlines()]
    want = [["DELETE", how, "0", err, f"{ui.dir}/{n}"] for how, err, n in (("OK", "0", "a"), ("ERR", "13", "b"), ("OK", "0", "b"), ("OK", "0", "c"))]
    assert rows == want and log.stat().st_uid == os.getuid(), rows
    ui.end()
    print("[PASS] RJ3. a batch goes on where it stopped, with the journal of the user")


def test_queue(top: Path) -> None:
    ui = Ui(top, "queue")
    fifo = ui.dir / "a.fifo"
    os.mkfifo(fifo)
    ui.keys(CTRL_R)
    ui.on("a.fifo")
    ui.dialog(F5, "Copy")
    ui.wait("Pause")
    ui.keys(b"b")
    ui.on("one.txt")
    ui.dialog(F8, "Delete")
    fifo.open("wb").close()                                            # lets the copy look at its target, and fail
    ui.wait(ASK)
    ui.s.drain(0.3)
    assert (ui.dir / "one.txt").exists()
    ui.yes("a.fifo")
    fifo.write_bytes(b"SECOND")
    ui.until(lambda: not (ui.dir / "one.txt").exists(), "the next of the queue")
    assert (ui.locked / "a.fifo").read_bytes() == b"SECOND"
    ui.end()
    print("[PASS] RJ3. the queue waits for the answer")


def test_one(top: Path) -> None:
    ui = Ui(top, "one")
    fifo = slow(ui)
    ui.keys(b"b", TAB)
    ui.dialog(F7, "Directory", "meanwhile")
    ui.wait(NO_RIGHTS)
    fifo.write_bytes(b"X")
    ui.wait(DONE)
    ui.s.drain(0.3)
    assert ASK not in ui.screen() and not (ui.locked / "meanwhile").exists() and (ui.locked / "two.fifo").exists(), ui.screen()
    ui.end()
    print("[PASS] RJ3. one question at a time: a step that fails during a job of root only says so")


def slow(ui: Ui) -> Path:
    """a copy as root that stands at a FIFO without a writer"""
    os.mkfifo(ui.dir / "two.fifo")
    ui.keys(CTRL_R)
    ui.wait("two.fifo")
    ui.on("one.txt")
    ui.keys(INSERT, INSERT)
    ui.dialog(F5, "Copy")
    ui.yes("one.txt (+1)")
    ui.until(lambda: (ui.locked / "one.txt").exists(), "the first entry")
    ui.wait("Pause")
    return ui.dir / "two.fifo"


def test_control(top: Path) -> None:
    ui = Ui(top, "control")
    ui.locked.chmod(0o700)
    (ui.locked / "one.txt").write_text("BEFORE")
    ui.locked.chmod(0o500)
    (ui.locked / "one.txt").chmod(0o400)
    ui.on("one.txt")
    ui.dialog(F5, "Copy")
    ui.wait("Skip")
    ui.keys(b"o")
    ui.yes("one.txt")
    ui.wait("Skip")
    ui.keys(b"o")
    ui.wait(DONE)
    assert (ui.locked / "one.txt").read_text() == "ONE" and (ui.locked / "one.txt").stat().st_uid == os.getuid()    # as the file it replaced
    ui.end()
    ui = Ui(top, "pause")
    fifo = slow(ui)
    ui.until(lambda: len(ui.rooted()) == 2, "the one that sudo waited for has left")
    pids = ui.rooted()
    assert os.getsid(ui.s.pid) not in {os.getsid(int(p)) for p in pids}, pids       # what sudo ends does not end them
    ui.keys(b"p")
    ui.until(lambda: any(Path(f"/proc/{p}/stat").read_text().rsplit(")", 1)[1].split()[0] == "T" for p in pids), "paused")
    ui.keys(b"p")
    ui.until(lambda: not any(Path(f"/proc/{p}/stat").read_text().rsplit(")", 1)[1].split()[0] == "T" for p in pids), "resumed")
    fifo.write_bytes(b"THROUGH")
    ui.wait(DONE, "Pause")
    assert (ui.locked / "two.fifo").read_bytes() == b"THROUGH" and not ui.rooted()
    ui.end()
    for how in ("cancel", "kill"):
        ui = Ui(top, how)
        slow(ui)
        if how == "cancel":
            ui.keys(b"c")
            ui.wait("Operation canceled", "Pause")
        else:
            os.kill(ui.s.pid, 9)
        end = time.monotonic() + 5
        while ui.rooted():
            assert time.monotonic() < end, "the process of root is still there"
            time.sleep(0.05)
        assert not list(ui.locked.glob(".duop*")) and not (ui.locked / "two.fifo").exists()
        ui.end()
    print("[PASS] RJ4. a conflict, a pause, a cancel; it ends with the interface")


def box(op: int = 3, src: bytes = b"", dst: bytes = b"", names: bytes = b"victim\0", **odd: int) -> bytes:
    job = struct.pack("<QIIII", odd.get("names_len", len(names)), op, odd.get("count", 1), 1, 0) + src.ljust(PATH, b"\0") + dst.ljust(PATH, b"\0") + names
    head = struct.pack("<QQII", odd.get("magic", 0x31544F4F52504F44), odd.get("len", len(job)), 0, 0)
    return bytes(PAGE) + head + job


def test_refuses(top: Path) -> None:
    here = top / "direct"
    here.mkdir()
    victim, box_file = here / "victim", here / "box"

    def run(data: bytes, root: bool = True, stdin=None) -> int:
        victim.write_text("V")
        box_file.write_bytes(data)
        with open(box_file, "r+b") as f:
            p = subprocess.Popen([*(ROOT if root else []), DUOP, "--root-job"], stdin=stdin or f, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, cwd=here)
            p.stdout.read()
            return p.wait(10)
    src = str(here).encode()
    assert run(box(src=src)) == 0 and not victim.exists()
    assert run(box(src=src), root=False) == 2 and victim.exists()
    bad = {"magic": box(src=src, magic=1), "short": box(src=src)[:-3], "long": box(src=src) + b"x", "length": box(src=src, len=10), "huge": box(src=src, len=1 << 62),
           "relative": box(src=b"."), "open path": box(src=b"/" + b"x" * (PATH - 1)), "names": box(src=src, names=b"victim"), "more names": box(src=src, count=2),
           "names length": box(src=src, names_len=1), "relative dst": box(1, src, b"there"), "open dst": box(1, src, b"/" + b"y" * (PATH - 1)),
           "empty": b"", "page": bytes(PAGE)}
    for name, data in bad.items():
        assert run(data) == 3 and victim.exists(), name
    for op in (0, 4, 9, 16, 24, 26, 99):
        assert run(box(op, src, b"/tmp")) == 0 and victim.exists(), op          # it starts, and reports that it knows no such job
        assert struct.unpack_from("<q", box_file.read_bytes(), 32)[0] < 0, op
    assert run(b"", stdin=subprocess.DEVNULL) == 3
    print(f"[PASS] RJ5. {len(bad)} broken jobs refused")


TESTS = (test_all, test_steps, test_no, test_batch, test_queue, test_one, test_control, test_refuses)


def main() -> None:
    if not quiet(*ROOT, "true"):
        print("[SKIP] neither user namespaces nor a sudo without a password: no root to test with")
        return
    with tempfile.TemporaryDirectory(prefix="rj_") as d:
        for test in TESTS:
            if len(sys.argv) < 2 or test.__name__ in sys.argv[1:]:
                test(Path(d).resolve())
    print("ALL ROOT JOB TESTS PASSED.")


if __name__ == "__main__":
    main()
