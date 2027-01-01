#!/usr/bin/env python3
"""Ctrl+Z after a copy, a move, a rename, a new folder or file (src/fs/undo_log.c, undo_run.c, src/app/app_undo.c) on a real process.

UN1 a copied file and a copied tree go to the trash, the originals are untouched; then there is nothing more to undo
UN2 a copy that was changed in any way since stays where it is
UN3 a copy into folders that were there: only what was new goes; an overwritten file stays and is counted
UN4 a move of several entries goes back; what is in the way stays, and the rest can be undone once the place is free
UN5 a move to another disk comes back with everything done to it since, also out of folders that were there; the emptied folders are made again
UN6 a job that failed, was canceled or whose worker was killed: what it did can be undone, and nothing is lost
UN7 a rename, a new folder, a new file, many new names; a folder or file in use stays
UN9 a new file that got the inode of the deleted one (ext4 does this, tmpfs and btrfs never) is not taken for it: after a move, a new file
UN8 not while a job runs; a canceled undo goes on with the next Ctrl+Z; old entries leave no open files
"""

import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_bg_tasks import wait_for_gone, wait_for_text, wait_until  # noqa: E402
from fs_reliability_support import BINARY, NO_SUDO, PtySession, clear_filter, copy_focused, find_exdev_base, focus_by_filter, make_writable_recursive, move_focused  # noqa: E402

UNDO, F2, F7, CTRL_N, CTRL_U = b"\x1a", b"\x1b[12~", b"\x1b[18~", b"\x0e", b"\x15"


STATE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".test-state")          # on the disk of the sources: seldom a tmpfs


def snap(root: str) -> dict:
    out = {}
    for d, dirs, files in os.walk(root):
        for n in dirs + files:
            p = os.path.join(d, n)
            st = os.lstat(p)
            what = os.readlink(p) if os.path.islink(p) else None if n in dirs else (open(p, "rb").read(), st.st_mtime_ns)
            out[os.path.relpath(p, root)] = (oct(st.st_mode), what)
    return out


def write(path: str, data="x\n", mode: int = 0o644) -> str:
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w" if isinstance(data, str) else "wb") as f:
        f.write(data)
    os.chmod(path, mode)
    os.utime(path, ns=(10**18 + 5, 10**18 + 123456789))
    return path


def tree(root: str) -> None:
    write(f"{root}/a", "one\n", 0o640)
    write(f"{root}/sub/deep/b", "two\n" * 1000)
    write(f"{root}/sub/c c", "", 0o755)
    os.link(f"{root}/a", f"{root}/sub/a2")
    os.symlink("a", f"{root}/link")
    os.symlink("/nowhere", f"{root}/sub/dead")
    os.makedirs(f"{root}/empty")
    os.chmod(f"{root}/sub", 0o700)


FILTER = {"en": "filter:", "uk": "фільтр:"}


class Duop:
    def __init__(self, tmp: str, right: str | None = None, lang: str = "en"):
        self.l, self.r, self.home = f"{tmp}/l", right or f"{tmp}/r", f"{tmp}/home"
        for d in (self.l, self.r, self.home):
            os.makedirs(d, exist_ok=True)
        self.trash = f"{self.home}/.local/share/Trash"
        self.lang = lang

    def __enter__(self):
        env = {"HOME": self.home, "XDG_DATA_HOME": f"{self.home}/.local/share", "XDG_STATE_HOME": f"{self.home}/state", **NO_SUDO}
        self.s = PtySession(BINARY, ["--lang", self.lang, self.l, self.r], cols=120, rows=35, extra_env=env)
        self.s.drain(0.3)
        return self

    def __exit__(self, *exc):
        try:
            if not exc[0]:
                self.s.send(b"\x1b[21~", wait=0.1)
                assert self.s.wait_exit(timeout=3) == 0
        finally:
            for d in (self.l, self.r, self.home):
                make_writable_recursive(d)

    def do(self, how, *names: str, dst: str | None = None, expect: str | None = "successfully") -> None:
        for n in names:
            self.seen(n)                                               # reads the folder again, which drops the marks
        mark = len(names) > 1 or expect in (None, "File Conflict")      # a window is open then, and an Esc would be for that
        for n in names:
            focus_by_filter(self.s, n, mark=mark)
            if mark:
                self.unfilter()
        how(self.s, custom_dst=dst)
        if expect:
            wait_for_text(self.s, expect, timeout=10)
        if not mark:
            self.unfilter()

    def unfilter(self) -> None:                                        # only with a filter on: the wait has to see it go
        clear_filter(self.s)
        wait_for_gone(self.s, FILTER[self.lang])                       # a key that is read together with the Esc would be Alt + that key

    def seen(self, name: str) -> None:
        self.s.send(b"\x12", wait=0.05)
        wait_until(lambda: any(f" {name} " in self.s.vt.row_text(y)[:60] for y in range(3, 31)), f"{name} in the pane", sess=self.s)

    def undo(self, expect: str) -> None:
        self.s.send(UNDO, wait=0.05)
        wait_for_text(self.s, expect, timeout=10)

    def trashed(self) -> list[str]:
        names = sorted(os.listdir(f"{self.trash}/files")) if os.path.isdir(self.trash) else []
        assert [n + ".trashinfo" for n in names] == (sorted(os.listdir(f"{self.trash}/info")) if names else []), "every entry has its .trashinfo"
        return names


def test_copy(tmp: str, other: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/one.txt")
        tree(f"{d.l}/tree")
        before = snap(d.l)
        d.do(copy_focused, "one.txt")
        d.do(copy_focused, "tree")
        d.do(copy_focused, "one.txt", dst=f"{d.r}/named")
        copied = snap(d.r)
        assert {"one.txt", "named", "tree/sub/deep/b"} <= set(copied)
        for text in ("Undone: Copy: one.txt", "Undone: Copy: tree", "Undone: Copy: one.txt"):
            d.undo(text)
            d.s.send(b"\x1b[B", wait=0.05)
        wait_until(lambda: not os.listdir(d.r), "all are gone", sess=d.s)
        assert snap(d.r) == {} and snap(d.l) == before, (snap(d.r).keys())
        names = d.trashed()
        assert "tree" in names and "named" in names and "one.txt" in names, names
        assert snap(f"{d.trash}/files/tree") == snap(f"{d.l}/tree"), "the copy itself lies in the trash"
        d.undo("Nothing to undo")
    print("[PASS] UN1. copies go to the trash, the originals are as they were")


def test_changed(tmp: str, other: str) -> None:
    def replace(p):
        write(p + ".new", "one\n", 0o640)
        os.rename(p + ".new", p)
    changes = {"content": lambda r: open(f"{r}/sub/deep/b", "r+").write("T"), "added": lambda r: write(f"{r}/sub/new"), "gone": lambda r: os.unlink(f"{r}/sub/c c"),
               "size": lambda r: (open(f"{r}/a", "a").write("+"), os.utime(f"{r}/a", ns=(1, 10**18 + 123456789))),
               "time": lambda r: os.utime(f"{r}/a", ns=(1, 10**18 + 123456788)), "replaced": lambda r: replace(f"{r}/a"), "link": lambda r: (os.unlink(f"{r}/link"), os.symlink("b", f"{r}/link")),
               "renamed": lambda r: os.rename(f"{r}/sub/c c", f"{r}/sub/c d"), "other": lambda r: (shutil.move(r, r + ".x"), shutil.copytree(r + ".x", r, symlinks=True))}
    with Duop(tmp) as d:
        tree(f"{d.l}/tree")
        for how, change in changes.items():
            d.do(copy_focused, "tree")
            change(f"{d.r}/tree")
            now = snap(d.r)
            d.undo("Changed since then")
            assert snap(d.r) == now and d.trashed() == [], how
            d.undo("Nothing to undo")
            for n in os.listdir(d.r):
                shutil.rmtree(f"{d.r}/{n}")
        d.do(copy_focused, "tree")
        shutil.rmtree(f"{d.r}/tree")
        d.undo("Changed since then")
        d.do(copy_focused, "tree")
        os.listdir(f"{d.r}/tree/sub"), open(f"{d.r}/tree/a").read(), os.chmod(f"{d.r}/tree/a", 0o600)
        d.undo("Undone: Copy: tree")                                   # read, other rights: the contents are the same
        assert d.trashed() == ["tree"]
    print(f"[PASS] UN2. a copy changed since stays ({len(changes) + 1} ways)")


def test_merge(tmp: str, other: str) -> None:
    with Duop(tmp) as d:
        tree(f"{d.l}/tree")
        write(f"{d.r}/tree/a", "older\n")
        write(f"{d.r}/tree/sub/mine", "mine\n")
        d.do(copy_focused, "tree", expect="File Conflict")
        d.s.send(b"\r", wait=0.1)                                       # overwrite
        wait_for_text(d.s, "Copied successfully")
        assert open(f"{d.r}/tree/a").read() == "one\n"
        d.undo("left as they are: 1")
        left = snap(d.r)
        assert set(left) == {"tree", "tree/a", "tree/sub", "tree/sub/mine"}, left.keys()
        assert d.trashed() == ["a2", "c c", "dead", "deep", "empty", "link"], d.trashed()
        info = open(f"{d.trash}/info/deep.trashinfo").read()
        assert f"Path={d.r}/tree/sub/deep\n" in info, info
    print("[PASS] UN3. out of folders that were there only the new entries go; an overwritten file is counted")


def test_move(tmp: str, other: str) -> None:
    with Duop(tmp) as d:
        tree(f"{d.l}/tree")
        for n in ("m1.txt", "m2.txt", "m3.txt"):
            write(f"{d.l}/{n}", n)
        before = snap(d.l)
        d.do(move_focused, "tree", "m1.txt", "m2.txt", "m3.txt")
        assert os.listdir(d.l) == []
        d.undo("(+3)")
        assert snap(d.l) == before and os.listdir(d.r) == []
        d.do(move_focused, "tree", "m1.txt", "m2.txt")
        write(f"{d.l}/m1.txt", "a new one")
        write(f"{d.r}/m2.txt", "edited")
        d.undo("left as they are: 1")
        assert open(f"{d.l}/m1.txt").read() == "a new one" and open(f"{d.r}/m1.txt").read() == "m1.txt"
        assert open(f"{d.l}/m2.txt").read() == "edited" and os.listdir(d.r) == ["m1.txt"]
        d.undo("already exists")
        os.unlink(f"{d.l}/m1.txt")
        d.undo("Undone: Move")
        assert open(f"{d.l}/m1.txt").read() == "m1.txt" and os.listdir(d.r) == []
        d.undo("Nothing to undo")
        d.do(move_focused, "m3.txt")
        os.unlink(f"{d.r}/m3.txt")
        write(f"{d.r}/m3.txt", "somebody else's")
        d.undo("Changed since then")
        assert open(f"{d.r}/m3.txt").read() == "somebody else's"
    print("[PASS] UN4. moved entries come back; nothing is overwritten, and what was in the way can be tried again")


def replace_same_inode(path: str, data: str) -> bool:
    """Deletes path and puts another file there with the inode number of the old one: False where the file system never gives it out again."""
    ino, spare = os.stat(path).st_ino, []
    os.unlink(path)
    try:
        for i in range(2000):                                          # lower numbers that are free come first
            p = f"{path}.{i}"
            write(p, data)
            if os.stat(p).st_ino == ino:
                os.rename(p, path)
                return True
            spare.append(p)
        return False
    finally:
        for p in spare:
            os.unlink(p)


def reusing_base(*bases: str) -> str | None:
    """A folder on a file system that gives inode numbers out again and knows when a file was created."""
    for b in bases:
        with tempfile.TemporaryDirectory(prefix="duop_un_", dir=b) as d:
            born = subprocess.run(["stat", "-c", "%W", d], capture_output=True, text=True).stdout.strip()
            if born not in ("", "0", "-") and replace_same_inode(write(f"{d}/probe"), "y"):
                return b
    return None


def test_reuse(tmp: str, other: str) -> None:
    os.makedirs(STATE, exist_ok=True)
    base = reusing_base(tmp, other, STATE)
    if not base:
        print("[SKIP] UN9. no file system here gives inode numbers out again (ext4 does)")
        return
    with tempfile.TemporaryDirectory(prefix="duop_un_", dir=base) as here, Duop(here) as d:
        def moved() -> bool:
            write(f"{d.l}/m.txt", "mine")
            d.do(move_focused, "m.txt")
            return replace_same_inode(f"{d.r}/m.txt", "somebody else's")

        def created() -> bool:
            d.s.send(CTRL_N, wait=0.1)
            d.s.send(b"empty.txt\r", wait=0.2)
            wait_until(lambda: os.path.exists(f"{d.l}/empty.txt"), "the new file", sess=d.s)
            return replace_same_inode(f"{d.l}/empty.txt", "")

        # another program on this disk can take the number first: then once more
        if not any(moved() for _ in range(10)):
            print("[SKIP] UN9. others on this disk take every inode number that gets free")
            return
        d.undo("Changed since then")
        assert os.listdir(d.l) == [] and open(f"{d.r}/m.txt").read() == "somebody else's"
        if not any(created() for _ in range(10)):
            print("[SKIP] UN9. (second half) others on this disk take every inode number that gets free")
            return
        d.undo("not found")
        assert os.listdir(d.l) == ["empty.txt"]
    print("[PASS] UN9. another file with the inode of the old one stays where it is")


def test_far(tmp: str, other: str) -> None:
    with tempfile.TemporaryDirectory(prefix="duop_un_", dir=other) as far, Duop(tmp, right=f"{far}/r") as d:
        tree(f"{d.l}/tree")
        write(f"{d.l}/big", os.urandom(3 << 20))
        before = snap(d.l)
        d.do(move_focused, "tree", "big")
        assert os.listdir(d.l) == []
        write(f"{d.r}/tree/added", "later\n")
        d.undo("Undone: Move")
        assert open(f"{d.l}/tree/added").read() == "later\n" and os.listdir(d.r) == []
        os.unlink(f"{d.l}/tree/added")
        assert snap(d.l) == before
        write(f"{d.r}/tree/sub/mine", "mine\n")                         # now into folders that are there
        d.do(move_focused, "tree")
        assert os.listdir(d.l) == ["big"]
        d.undo("Undone: Move")
        assert snap(d.l) == before, {k: v for k, v in snap(d.l).items() if before.get(k) != v}
        assert set(snap(d.r)) == {"tree", "tree/sub", "tree/sub/mine"}
        d.do(copy_focused, "tree", "big")                              # a copy there: into the trash of this disk
        d.undo("Undone: Copy")
        assert set(snap(d.r)) == {"tree", "tree/sub", "tree/sub/mine"} and "big" in d.trashed()
    print("[PASS] UN5. from another disk everything comes back, with what was changed there")


def workers(pid: int) -> list[int]:
    with open(f"/proc/{pid}/task/{pid}/children") as f:
        return [int(x) for x in f.read().split()]


def test_broken(tmp: str, other: str) -> None:
    with tempfile.TemporaryDirectory(prefix="duop_un_", dir=other) as far, Duop(tmp, right=f"{far}/r") as d:
        for i in range(4):
            write(f"{d.l}/qq/f{i}", f"{i}\n")
        write(f"{d.l}/qq/zz/secret", "s", 0o000)
        write(f"{d.l}/a.txt")
        write(f"{d.l}/z.txt")
        before = snap_names(d.l)
        for how in (copy_focused, move_focused):                        # stops at a file it cannot read
            d.do(how, "a.txt", "qq", expect="Permission denied")
            assert os.path.exists(f"{d.r}/qq/zz")
            d.undo("Undone: " + ("Copy" if how is copy_focused else "Move"))
            assert snap_names(d.l) == before and os.listdir(d.r) == [], os.listdir(d.r)
        os.chmod(f"{d.l}/qq/zz/secret", 0o600)
        write(f"{d.l}/half/gone", "1")
        write(f"{d.l}/half/ro/stays", "2")
        os.chmod(f"{d.l}/half/ro", 0o555)
        d.do(move_focused, "half", expect="Permission denied")          # copied whole, the original only in part removed
        there = snap(f"{d.r}/half")
        d.undo("Changed since then")
        assert snap(f"{d.r}/half") == there and {"gone", "ro/stays"} <= set(there) and os.path.exists(f"{d.l}/half/ro/stays")
        for x in (d.l, d.r):
            make_writable_recursive(f"{x}/half")
            shutil.rmtree(f"{x}/half")
        write(f"{d.l}/w0", "w")
        write(f"{d.l}/w2", "w")
        os.mkfifo(f"{d.l}/w1")                                          # nobody writes into it: the job waits there
        for how in (copy_focused, move_focused):
            for end in ("cancel", "kill"):
                d.do(how, "w0", "w1", "w2", expect=None)
                wait_for_text(d.s, "Files: 1 / 3", timeout=10)          # w0 is there before its record is: only now it is done
                if end == "kill":
                    os.kill(workers(d.s.pid)[0], signal.SIGKILL)
                else:
                    d.s.send(b"c", wait=0.1)
                wait_until(lambda: not workers(d.s.pid), "it ended", sess=d.s)
                d.s.drain(0.2)
                d.undo("Undone: " + ("Copy" if how is copy_focused else "Move"))
                assert [os.path.getsize(f"{d.l}/w{n}") for n in range(3)] == [1, 0, 1] and os.listdir(d.r) == [], (how, end, os.listdir(d.r))
    print("[PASS] UN6. what a failed, canceled or killed job did can be undone, and every original is there")


def snap_names(root: str) -> list[str]:
    return sorted(os.path.relpath(os.path.join(d, n), root) for d, ds, fs in os.walk(root) for n in ds + fs)


def test_steps(tmp: str, other: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/old.txt")
        d.seen("old.txt")
        focus_by_filter(d.s, "old.txt")
        d.s.send(F2, wait=0.1)
        d.s.send(CTRL_U + b"new.txt\r", wait=0.2)
        clear_filter(d.s)
        for key, name in ((F7, b"folder"), (CTRL_N, b"empty.txt")):
            d.s.send(key, wait=0.1)
            d.s.send(name + b"\r", wait=0.2)
        assert sorted(os.listdir(d.l)) == ["empty.txt", "folder", "new.txt"]
        for left in (["folder", "new.txt"], ["new.txt"], ["old.txt"]):
            d.undo("Undone")
            assert sorted(os.listdir(d.l)) == left
            d.s.drain(0.1)
        for key, name in ((F7, b"folder"), (CTRL_N, b"used.txt")):
            d.s.send(key, wait=0.1)
            d.s.send(name + b"\r", wait=0.2)
        d.s.send(F7, wait=0.1)
        d.s.send(b"again\r", wait=0.2)
        os.rename(f"{d.l}/again", f"{d.l}/mine")
        os.mkdir(f"{d.l}/again")                                        # another folder of this name
        d.undo("not found")
        assert os.path.isdir(f"{d.l}/again")
        os.rmdir(f"{d.l}/again")
        os.rmdir(f"{d.l}/mine")
        write(f"{d.l}/folder/x")
        write(f"{d.l}/used.txt", "text")
        d.undo("not empty")
        d.s.send(UNDO, wait=0.2)
        assert sorted(os.listdir(d.l)) == ["folder", "old.txt", "used.txt"] and open(f"{d.l}/used.txt").read() == "text"
        d.undo("Nothing to undo")
    print("[PASS] UN7. a rename, a new folder and a new file are taken back; what is in use stays")


def test_bulk(tmp: str, other: str) -> None:
    with Duop(tmp) as d:
        for n in "abc":
            write(f"{d.l}/{n}.txt", n)
        for n in "abc":
            d.seen(f"{n}.txt")
        for n in "abc":
            focus_by_filter(d.s, f"{n}.txt", mark=True)
            d.unfilter()
        d.s.send(b"\x1bb", wait=0.2)
        wait_for_text(d.s, "->")
        d.s.send(b"\x7f" * 20 + b"n{n}.{ext}\r", wait=0.3)
        assert sorted(os.listdir(d.l)) != ["a.txt", "b.txt", "c.txt"], d.s.vt.full_text()
        d.undo("Undone: Rename: a.txt (+2)")
        assert {n: open(f"{d.l}/{n}").read() for n in os.listdir(d.l)} == {"a.txt": "a", "b.txt": "b", "c.txt": "c"}
    print("[PASS] UN7. many new names are taken back at once")


def test_busy(tmp: str, other: str) -> None:
    with tempfile.TemporaryDirectory(prefix="duop_un_", dir=other) as far, Duop(tmp, right=f"{far}/r", lang="uk") as d:
        write(f"{d.l}/small")
        write(f"{d.l}/big", os.urandom(300 << 20))
        fds = len(os.listdir(f"/proc/{d.s.pid}/fd"))
        d.do(move_focused, "small", "big", expect="Успішно")
        os.mkfifo(f"{d.l}/pipe")
        d.do(copy_focused, "pipe", expect=None)
        wait_until(lambda: workers(d.s.pid), "it waits for the pipe", sess=d.s)
        wait_for_text(d.s, "Пауза")
        d.s.send(b"\x1b", wait=0.1)                                    # the window goes to the background
        wait_for_gone(d.s, "Пауза")
        d.undo("Уже виконується")
        d.s.send(b"\x1bj", wait=0.3)
        wait_for_text(d.s, "Пауза")
        d.s.send(b"c", wait=0.1)
        wait_until(lambda: not workers(d.s.pid), "canceled", sess=d.s)
        os.unlink(f"{d.l}/pipe")
        d.s.drain(0.2)
        os.write(d.s.master, UNDO)
        wait_until(lambda: workers(d.s.pid), "undoing")
        kid = workers(d.s.pid)[0]
        os.kill(kid, signal.SIGSTOP)
        wait_for_text(d.s, "Скасування")
        d.s.send(b"c", wait=0.1)
        os.kill(kid, signal.SIGCONT)
        wait_until(lambda: not workers(d.s.pid), "canceled", sess=d.s)
        d.s.drain(0.2)
        assert os.listdir(d.r) and os.path.getsize(f"{d.r}/big") == 300 << 20, os.listdir(d.r)
        d.undo("Скасовано: ")
        assert sorted(os.listdir(d.l)) == ["big", "small"] and os.listdir(d.r) == [] and os.path.getsize(f"{d.l}/big") == 300 << 20
        for _ in range(19):
            d.do(copy_focused, "small", expect=None)
            wait_until(lambda: os.path.exists(f"{d.r}/small") and not workers(d.s.pid), "copied", sess=d.s)
            d.s.drain(0.05)
            os.unlink(f"{d.r}/small")
        assert len(os.listdir(f"/proc/{d.s.pid}/fd")) <= fds + 16
        for _ in range(16):
            d.s.send(UNDO, wait=0.12)
        d.undo("Нічого скасовувати")
        assert len(os.listdir(f"/proc/{d.s.pid}/fd")) == fds
    print("[PASS] UN8. refused while a job runs, goes on after a cancel, sixteen steps and no open files left")


TESTS = [test_copy, test_changed, test_merge, test_move, test_reuse, test_far, test_broken, test_steps, test_bulk, test_busy]


def main() -> None:
    import multiprocessing as mp
    todo = [t for t in TESTS if len(sys.argv) < 2 or t.__name__ in sys.argv[1:]]
    other = find_exdev_base(os.stat(tempfile.gettempdir()).st_dev)
    assert other, "no second disk to test with"

    def one(test) -> None:
        with tempfile.TemporaryDirectory(prefix="duop_un_") as d:
            test(d, other)
    ps = [mp.get_context("fork").Process(target=one, args=(t,)) for t in todo]
    for p in ps:
        p.start()
    for p in ps:
        p.join()
    assert not any(p.exitcode for p in ps), [t.__name__ for t, p in zip(todo, ps) if p.exitcode]
    print("ALL UNDO TESTS PASSED.")


if __name__ == "__main__":
    main()
