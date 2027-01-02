#!/usr/bin/env python3
"""Which folder a pane is in, and what is told to others about it, in the real interface.

FP1 `duop sub` and `duop ..`: the panes know whole paths, so the trash can restore, Backspace goes up and the other pane is found
FP2 in a pane that shows an archive --choosedir, Ctrl+O, Ctrl+K and the terminal panel use the folder the archive lies in
FP3 Ctrl+G and ~ are in the history: Alt+Left goes back; a folder that is gone is passed over
FP4 F7 and Ctrl+N take /whole/paths and ~/paths, and a name as before
FP5 the git marks of a subfolder are those of its own files
FP6 a subfolder with many changes takes no mark from the others; a repository where git is too slow takes none from other repositories
"""

import os
import shutil
import subprocess
import tempfile

from fs_reliability_support import BINARY, KEY_DOWN, KEY_ESC, NO_SUDO, PtySession, wait_for_text
from test_bg_tasks import wait_until
from test_list_changes_ui import DELETE, has, keys, rows, title, until, zipped
from test_undo_ui import CTRL_N, CTRL_U, F7, Duop, write

GOTO, SHELL, PALETTE, TERMINAL, ALT_LEFT, ALT_RIGHT, BACKSPACE = b"\x07", b"\x0f", b"\x0b", b"\x00", b"\x1b[1;3D", b"\x1b[1;3C", b"\x7f"


class Started:
    """Duop with the arguments as they are, in folder cwd"""

    def __init__(self, tmp: str, cwd: str, *args: str):
        self.home, self.cwd, self.args = f"{tmp}/home", cwd, list(args)
        os.makedirs(self.home, exist_ok=True)

    def __enter__(self):
        was = os.getcwd()
        os.chdir(self.cwd)
        try:
            self.s = PtySession(BINARY, ["--lang", "en", *self.args], cols=120, rows=35, extra_env={"HOME": self.home, **NO_SUDO})
        finally:
            os.chdir(was)
        self.s.drain(0.3)
        return self

    def __exit__(self, *exc):
        if not exc[0]:
            self.s.send(b"q", wait=0.1)
            assert self.s.wait_exit(timeout=3) == 0


def read(path: str) -> str:
    return open(path).read().strip() if os.path.exists(path) else ""


def test_relative(tmp: str) -> None:
    write(f"{tmp}/w/sub/file")
    write(f"{tmp}/w/sub/in/x")
    with Started(tmp, f"{tmp}/w/sub", "./in/..", "..") as d:
        until(d, lambda: has(d, "file"), "the folder")
        assert f" {tmp}/w/sub " in title(d) and f" {tmp}/w " in d.s.vt.row_text(1)[60:], d.s.vt.row_text(1)
        keys(d, KEY_DOWN * 2, DELETE)
        until(d, lambda: not has(d, "file"), "the file in the trash")
        info = read(f"{d.home}/.local/share/Trash/info/file.trashinfo")
        assert f"Path={tmp}/w/sub/file\n" in info + "\n", info
        keys(d, BACKSPACE)
        until(d, lambda: f" {tmp}/w " in title(d) and has(d, "sub"), "the folder above")
    print("[PASS] FP1. a relative folder on the command line")


def test_in_archive(tmp: str) -> None:
    os.makedirs(f"{tmp}/w w")
    zipped(f"{tmp}/w w/a.zip", **{"d/f1": "abc"})
    with Started(tmp, tmp, f"--choosedir={tmp}/out", f"{tmp}/w w", tmp) as d:
        keys(d, KEY_DOWN + b"\r")
        until(d, lambda: has(d, "d"), "the archive")
        keys(d, KEY_DOWN + b"\r")
        until(d, lambda: has(d, "f1"), "a folder in the archive")
        keys(d, SHELL, f"pwd > {tmp}/shell; exit\r".encode())
        until(d, lambda: read(f"{tmp}/shell") and has(d, "f1"), "back from the shell")
        keys(d, TERMINAL)
        d.s.drain(0.5)
        keys(d, f"pwd > {tmp}/panel\r".encode())
        until(d, lambda: read(f"{tmp}/panel"), "the terminal panel")
        keys(d, TERMINAL)
    got = {n: read(f"{tmp}/{n}") for n in ("shell", "panel", "out")}
    assert set(got.values()) == {f"{tmp}/w w"}, got
    print("[PASS] FP2. the folder of an archive for the shell, the terminal panel and --choosedir")


def test_history(tmp: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/a/b/x")
        write(f"{d.l}/gone/y")
        d.seen("a")
        for where in ("a/b", "gone"):
            keys(d, GOTO, CTRL_U + f"{d.l}/{where}\r".encode())
            until(d, lambda w=where: f"/l/{w} " in title(d), where)
        keys(d, b"~")
        until(d, lambda: "/home " in title(d), "the home folder")
        shutil.rmtree(f"{d.l}/gone")
        keys(d, ALT_LEFT)
        until(d, lambda: "/l/a/b " in title(d), "past the folder that is gone")
        keys(d, ALT_LEFT)
        until(d, lambda: "/l " in title(d), "where it began")
        keys(d, ALT_RIGHT, ALT_RIGHT)
        until(d, lambda: "/home " in title(d), "forward again")
    print("[PASS] FP3. Ctrl+G and ~ in the history")


def test_paths(tmp: str) -> None:
    with Duop(tmp) as d:
        d.s.drain(0.3)
        keys(d, F7, f"{d.r}/abs\r".encode())
        wait_until(lambda: os.path.isdir(f"{d.r}/abs"), "a whole path", sess=d.s)
        keys(d, F7, b"~/mine\r")
        wait_until(lambda: os.path.isdir(f"{d.home}/mine"), "a path from home", sess=d.s)
        keys(d, CTRL_N, f"{d.l}/new.txt\r".encode())
        until(d, lambda: os.path.isfile(f"{d.l}/new.txt") and "new.txt" in d.s.vt.row_text(33), "the new file under the cursor")
        keys(d, F7, b"plain\r")
        until(d, lambda: has(d, "plain"), "a name")
        assert sorted(os.listdir(d.l)) == ["new.txt", "plain"] and os.listdir(d.r) == ["abs"]
        keys(d, KEY_ESC)
    print("[PASS] FP4. F7 and Ctrl+N with a path")


def test_git(tmp: str) -> None:
    if not shutil.which("git"):
        print("[SKIP] FP5: git is not installed")
        return
    with Duop(tmp) as d:
        write(f"{d.l}/sub/file", "1")
        write(f"{d.l}/sub/same", "1")
        for cmd in (["init", "-q"], ["add", "."], ["-c", "user.name=a", "-c", "user.email=b", "commit", "-qm", "x"]):
            subprocess.run(["git", *cmd], cwd=d.l, check=True, capture_output=True)
        write(f"{d.l}/sub/file", "22")
        write(f"{d.l}/sub/fresh", "3")
        write(f"{d.l}/same", "4")
        d.seen("sub")
        keys(d, GOTO, CTRL_U + f"{d.l}/sub\r".encode())
        until(d, lambda: has(d, "fresh"), "the subfolder")

        def mark(name: str) -> str:
            return next((r[0] for r in rows(d) if f" {name} " in r), "")

        until(d, lambda: (mark("file"), mark("fresh")) == ("M", "?"), "the marks")
        assert mark("same") not in "M?", rows(d)
    print("[PASS] FP5. git marks below the top of the repository")



def test_git_many(tmp: str) -> None:
    if not shutil.which("git"):
        print("[SKIP] FP6: git is not installed")
        return
    with Duop(tmp) as d:
        for repo in ("slow", "good"):
            for i in range(700 if repo == "good" else 0):
                write(f"{d.l}/{repo}/big/a_rather_long_name_of_a_file_{i:04}", "1")
            write(f"{d.l}/{repo}/zed", "1")
            for cmd in (["init", "-q"], ["add", "."], ["-c", "user.name=a", "-c", "user.email=b", "commit", "-qm", "x"]):
                subprocess.run(["git", *cmd], cwd=f"{d.l}/{repo}", check=True, capture_output=True)
            for root, _, files in os.walk(f"{d.l}/{repo}"):
                for n in files if "/.git" not in root else ():
                    write(f"{root}/{n}", "22")
        os.mkfifo(f"{d.l}/slow/.gitignore")                             # git waits for somebody to write

        def mark(name: str) -> str:
            return next((r[0] for r in rows(d) if f" {name} " in r), "")

        for repo, want in (("slow", ("", "")), ("good", ("M", "M"))):
            keys(d, GOTO, CTRL_U + f"{d.l}/{repo}\r".encode())
            until(d, lambda repo=repo: f"/{repo}" in title(d) and has(d, "zed"), repo)
            if want[0]:
                until(d, lambda want=want: (mark("big"), mark("zed")) == want, "the marks")
            else:
                assert mark("zed") != "M", rows(d)
    print("[PASS] FP6. git marks beside many changes and after a slow repository")


def main() -> None:
    for test in (test_relative, test_in_archive, test_history, test_paths, test_git, test_git_many):
        with tempfile.TemporaryDirectory(prefix="duop_place_") as tmp:
            test(os.path.realpath(tmp))
    print("OK: folders and places")


if __name__ == "__main__":
    main()
