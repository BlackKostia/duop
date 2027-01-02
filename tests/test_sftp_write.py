#!/usr/bin/env python3
"""Copying, moving and deleting with a server: the job of the background worker (src/fs/sftp_{client,xfer,side,file,tree,task}.c) with the stand-in for
ssh of tests/vfs_fakes.py. The interface to it is in tests/test_sftp_write_ui.py, a real sshd in tests/sftp_real.py.

SW1 a tree to the server and back: bytes, rights, times, links, odd names, empty and large files; the journal
SW2 conflicts: overwrite, skip, a new name, a cancel; a folder takes a folder in; a file and a folder do not replace each other
SW3 a move: nothing is lost, the source goes last, what is no file stays; on one server it is a rename
SW4 a server that damages, is full, cuts the line, forbids: the old file is whole, no unfinished file stays, the source of a move stays
SW5 a server without the extensions: nothing is overwritten, and it is said that nothing was flushed
SW6 names and links of a hostile server stay in the folder; onto itself, into itself: refused
SW7 delete, mkdir, a new file, rename, rights; the folder named ~ is not the home folder
SW8 a cancel in the middle leaves no unfinished file; SW9 between two servers; SW10 a kill at any moment: whole files only; SW11 mutants
"""

import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import c_harness as H  # noqa: E402
from test_vfs_packages import DUOP, Box, put  # noqa: E402

SFTP = [f"src/fs/sftp_{n}.c" for n in ("client", "xfer", "side", "file", "part", "save", "tree", "task", "conn", "uri", "proto", "login", "text")] + [f"src/fs/sync_{n}.c" for n in ("plan", "compare", "run")]
MODS = [*SFTP, "src/fs/vfs_call.c", "src/fs/vfs_file.c", "src/fs/vfs_task.c", "src/fs/pkg_vfs_job.c", "src/fs/pkg_vfs_pane.c", "src/fs/pkg_vfs.c", "src/fs/pkg_verify.c", "src/fs/pkg_manager.c", "src/fs/pkg_archive.c", "src/fs/proc_stray.c", "src/core/config.c", "src/fs/trash_undo.c", "src/fs/trash_info.c", "src/fs/trash_dirs.c", "src/core/string_datetime.c", "src/core/tz_local.c", "src/fs/proc_find.c", "src/fs/task.c", "src/fs/task_control.c", "src/fs/task_worker.c", "src/fs/task_page.c", "src/fs/task_conflict.c", "src/fs/ops_log.c", "src/fs/file_verify.c",
        "src/fs/file_ops.c", "src/fs/file_ops_copy.c", "src/fs/copy_meta.c", "src/fs/copy_links.c", "src/fs/move_copied.c", "src/fs/move_merge.c", "src/fs/seu_guard.c", "src/fs/file_ops_delete.c", "src/fs/file_ops_overwrite.c", "src/fs/file_ops_read.c",
        "src/core/string.c", "src/core/string_path.c", "src/core/string_format.c", "src/core/mem_prims.c", "src/core/memory.c", "src/core/syscall.c", "src/core/try_rt.c",
        "src/core/tmpfile.c", "src/core/hash.c", "src/core/hash_file.c", "src/core/oop_rt.c", "src/core/utf8.c", "build/i18n_en.c"]
MT = 1_600_000_000
EACCES, EEXIST, EISDIR, EREMOTE, EBADMSG, SAME, CANCEL, NOENT = -13, -17, -21, -121, -74, -9999, -125, -2


def say(text: str) -> None:
    if not threading.current_thread().name.startswith("mut"):              # not from a mutant
        print(text)


class Place(Box):
    """`here` is this computer, `there` the home folder of the server; every host name is the same server in another mood"""

    def __init__(self, t: Path, exe: Path) -> None:
        super().__init__(t)
        (self.pk / "duop-vfs-sftp").mkdir(parents=True)
        (self.pk / "duop-vfs-sftp/duop-vfs-sftp").symlink_to(DUOP)
        self.exe, self.here, self.there = exe, t / "here", self.root / "home/me"
        self.here.mkdir()
        self.env["XDG_STATE_HOME"] = str(t / "state")
        self.clean()

    def run(self, op: str, src: str, dst: str = "", *names: str, answer: str = "none", verify: bool = False, **env: str) -> tuple[int, int, int, str]:
        r = subprocess.run([str(self.exe), answer, "01"[verify], op, src, dst, *names], env={**self.env, **env}, capture_output=True, text=True, timeout=70)
        assert r.returncode == 0 and not r.stderr, r
        w = r.stdout.rstrip("\n").split(" ", 6)
        assert answer != "none" or w[5] == "0", ("a question came", r.stdout)
        return int(w[1]), int(w[3]), int(w[5]), w[6]

    def clean(self) -> None:
        for d in (self.here, self.there):
            shutil.rmtree(d)
            d.mkdir()
        self.log.unlink(missing_ok=True)

    def no_leftovers(self) -> None:
        left = [p for d in (self.here, self.there) for p in d.rglob(".duop-ovw*")]
        assert not left, left


def tree(top: Path) -> dict:
    out = {}
    for p in sorted(top.rglob("*"), key=os.fsencode):
        st = p.lstat()
        kind = os.readlink(p) if p.is_symlink() else "dir" if p.is_dir() else p.read_bytes()
        out[os.fsencode(p.relative_to(top))] = (kind,) if p.is_symlink() else (kind, st.st_mode & 0o777, int(st.st_mtime))
    return out


def plant(top: Path) -> dict:
    big = os.urandom(3_300_007)
    for name, data in ((b"big.bin", big), (b"empty", b""), (b"exact", big[:65536]), (b"sub/deep/x.txt", b"deep"), (b"sub/a%41;$(id)", b"odd"), (b"sub/tab\there \xff", b"bytes"),
                       (b"sub/~", b"tilde"), (b"-rf", b"dash")):
        p = top / os.fsdecode(name)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
        os.chmod(p, 0o640)
        os.utime(p, (MT, MT))
    os.chmod(top / "empty", 0o755)
    os.symlink("../nowhere", top / "sub/dangling")
    os.symlink("deep", top / "sub/to_dir")
    (top / "hollow").mkdir()
    for d, m in (("sub/deep", 0o700), ("sub", 0o755), ("hollow", 0o750)):
        os.chmod(top / d, m)
        os.utime(top / d, (MT, MT))
    return tree(top)


def test_trees(p: Place) -> None:
    for host in ("ok", "short", "shuffle"):
        want = plant(p.here / "t")
        os.utime(p.here / "t", (MT, MT))
        assert p.run("COPY", str(p.here), f"sftp://{host}/home/me", "t") == (0, 0, 0, ""), host
        assert tree(p.there / "t") == want, host
        assert p.run("COPY", f"sftp://{host}/home/me/t", str(p.here), "big.bin", "sub", "empty", "hollow", verify=True) == (0, 0, 0, "")
        got = tree(p.here)
        assert {k: v for k, v in got.items() if not k.startswith(b"t")} == {k: v for k, v in want.items() if k not in (b"exact", b"-rf")}
        assert p.run("COPY", f"sftp://{host}/home/me/t/sub", str(p.here / "new name"), "tab%09here \udcff") == (0, 0, 0, "")
        assert (p.here / "new name").read_bytes() == b"bytes"
        assert p.run("COPY", str(p.here), f"sftp://{host}/home/me/one%2525", "new name")[0] == 0 and (p.there / "one%25").read_bytes() == b"bytes"
        assert p.run("COPY", str(p.here / "t"), f"sftp://{host}/~/hollow%20one", "hollow")[0] == 0 and (p.there / "hollow one").is_dir()
        p.no_leftovers()
        p.clean()
    log = (p.t / "state/duop/ops.log").read_text(errors="replace").splitlines()
    assert log[0].split("\t")[1:3] == ["COPY", "OK"] and log[0].endswith("/here/t\tsftp://ok/home/me/t") and int(log[0].split("\t")[3]) > 3_300_000 and len(log) == 24, log
    say("[PASS] SW1. trees arrive whole both ways: bytes, rights, times, links, names")


def test_conflicts(p: Place) -> None:
    def fresh(up: bool) -> tuple[Path, Path, str, str]:
        p.clean()
        a, b = (p.here, p.there) if up else (p.there, p.here)
        put(a / "d/f.txt", b"new content")
        put(a / "d/g.txt", b"g")
        put(b / "d/f.txt", b"old")
        put(b / "d/mine.txt", b"mine")
        return a, b, *((str(a), "sftp://ok/home/me") if up else ("sftp://ok/home/me", str(b)))

    for up in (True, False):
        for op in ("COPY", "MOVE"):
            for answer, f, n in (("overwrite", b"new content", 3), ("skip", b"old", 3), ("rename", b"old", 4)):
                a, b, src, dst = fresh(up)
                assert p.run(op, src, dst, "d", answer=answer) == (0, 0, 1, ""), (up, op, answer)
                assert (b / "d/f.txt").read_bytes() == f and (b / "d/mine.txt").read_bytes() == b"mine" and (b / "d/g.txt").read_bytes() == b"g"
                assert len(list((b / "d").iterdir())) == n and (answer != "rename" or (b / "d/f_1.txt").read_bytes() == b"new content")
                assert (a / "d").exists() == (op == "COPY" or answer == "skip") and (a / "d/f.txt").exists() == (op == "COPY" or answer == "skip")
                p.no_leftovers()
        a, b, src, dst = fresh(up)
        assert p.run("MOVE", src, dst, "d", answer="cancel")[0] == CANCEL and (b / "d/f.txt").read_bytes() == b"old" and (a / "d/f.txt").exists()
        put(a / "x", b"file")
        put(a / "w", b"file")
        (b / "x").mkdir()
        assert p.run("COPY", src, dst, "x", "w", answer="overwrite")[0] == EISDIR and not list((b / "x").iterdir())
        put(a / "y/z", b"in a folder")
        put(b / "y", b"a file")
        assert p.run("COPY", src, dst, "y", answer="overwrite")[0] == EEXIST and (b / "y").read_bytes() == b"a file"
        os.symlink("elsewhere", a / "l")
        os.symlink("old", b / "l")
        assert p.run("COPY", src, dst, "l", answer="overwrite")[:3] == (0, 0, 1) and os.readlink(b / "l") == "elsewhere"
        p.no_leftovers()
    p.clean()
    say("[PASS] SW2. every answer to a conflict, both ways")


def test_moves(p: Place) -> None:
    for up in (True, False):
        a, b = (p.here, p.there) if up else (p.there, p.here)
        want = plant(a / "t")
        src, dst = (str(a), "sftp://ok/home/me") if up else ("sftp://ok/home/me", str(b))
        assert p.run("MOVE", src, dst, "t") == (0, 0, 0, "") and tree(b / "t") == want and not list(a.iterdir())
        os.mkfifo(b / "t/sub/pipe")
        os.utime(b / "t/sub", (MT, MT))
        src, dst = ("sftp://ok/home/me", str(a)) if up else (str(b), "sftp://ok/home/me")
        assert p.run("MOVE", src, dst, "t")[:2] == (0, 1)
        assert tree(a / "t") == want and [x.name for x in b.rglob("*")] == ["t", "sub", "pipe"], list(b.rglob("*"))
        p.clean()
    put(p.there / "a/f", b"1")
    (p.there / "b").mkdir()
    ino = (p.there / "a").stat().st_ino
    assert p.run("MOVE", "sftp://ok/home/me", "sftp://ok/home/me/b", "a")[0] == 0 and (p.there / "b/a").stat().st_ino == ino
    p.clean()
    say("[PASS] SW3. a move: everything arrives, only then the source goes")


def test_trouble(p: Place) -> None:
    data = os.urandom(700_000)
    for host, result, word in (("damages", EBADMSG, ""), ("full", EREMOTE, "sftp:6:text ?[31m"), ("cuts", EREMOTE, "sftp:17:"), ("readonly", EACCES, "")):
        for old in (None, b"the old content"):
            p.clean()
            put(p.here / "f", data)
            if old:
                put(p.there / "f", old)
            r = p.run("MOVE", str(p.here), f"sftp://{host}/home/me", "f", answer="overwrite")
            assert r[0] == result and r[3] == word, (host, old, r)
            assert (p.here / "f").read_bytes() == data and ((p.there / "f").read_bytes() if (p.there / "f").exists() else None) == old, host
            if host != "cuts":
                assert [x.name for x in p.there.iterdir()] == ["f"] * bool(old), host
    p.clean()
    put(p.here / "f", data)
    assert p.run("COPY", str(p.here), "sftp://damages/home/me", "f", verify=True)[0] == EBADMSG and not (p.there / "f").exists()
    p.clean()
    put(p.there / "big", data * 3)
    put(p.here / "big", b"old")
    r = p.run("MOVE", "sftp://drops/home/me", str(p.here), "big", answer="overwrite")
    assert r[0] == EREMOTE and (p.here / "big").read_bytes() == b"old" and (p.there / "big").exists() and r[3].startswith("sftp:17:"), r
    [kept] = p.here.glob(".duop-ovw*")                                     # for the next time: tests/test_sftp_part.py
    kept.unlink()
    assert p.run("COPY", str(p.here), "sftp://unknown/home/me", "big")[::3] == (EREMOTE, "sftp:11:Host key verification failed.?[31m")
    assert p.run("COPY", str(p.here), "sftp://ok/no/such/folder/x", "big")[0] == NOENT
    assert p.run("COPY", "sftp://ok/home/me", str(p.here), "missing")[0] == NOENT
    p.clean()
    say("[PASS] SW4. trouble leaves the old file, the source and nothing unfinished")


def test_plain(p: Place) -> None:
    put(p.here / "f", b"new")
    assert p.run("COPY", str(p.here), "sftp://plain/home/me", "f") == (0, 0, 0, "sftp:14:0") and (p.there / "f").read_bytes() == b"new"
    put(p.there / "f", b"old")
    assert p.run("COPY", str(p.here), "sftp://plain/home/me", "f", answer="overwrite")[::3] == (EREMOTE, "sftp:13:0") and (p.there / "f").read_bytes() == b"old"
    assert p.run("COPY", str(p.here), "sftp://plain/home/me", "f", answer="rename")[0] == 0 and (p.there / "f_1").read_bytes() == b"new"
    p.clean()
    put(p.here / "f", b"new")
    assert p.run("COPY", str(p.here), "sftp://ok/home/me", "f")[0] == 0 and "fsync@openssh.com" in p.log.read_text()
    p.clean()
    say("[PASS] SW5. a server without the extensions replaces nothing")


def test_hostile(p: Place) -> None:
    good = [b"tab\there", b"esc\x1b[2J", b"line\nfeed\t9\t9", b"50%", b"a%41", b"ok"]
    (p.there / "d/x").mkdir(parents=True)
    for name in (*good, b"../up", b"a/b", b"etc"):                      # all of it is there, so only the names can be the reason
        put(p.there / "d/x" / os.fsdecode(b"../" + name), b"evil")
    assert p.run("COPY", "sftp://evil/home/me", str(p.here), "d") == (0, 5, 0, "")
    assert sorted(os.listdir(os.fsencode(p.here / "d"))) == sorted(good) and os.listdir(p.here) == ["d"], list(p.here.rglob("*"))
    p.clean()
    outside = p.t / "outside"
    outside.mkdir()
    put(p.there / "d/link/f", b"through the link")                      # the server first gave a link of this name, now it is a folder
    (p.here / "d").mkdir()
    os.symlink(outside, p.here / "d/link")
    assert p.run("COPY", "sftp://ok/home/me", str(p.here), "d", answer="overwrite")[0] == EEXIST and not list(outside.iterdir())
    p.clean()
    put(p.there / "a/b/f", b"keep")
    os.symlink("a", p.there / "same")
    for op in ("COPY", "MOVE"):
        for dst, name in (("home/me", "a"), ("home/me/a", "a"), ("home/me/a/b/c", "a"), ("home/me/same/b", "a")):
            assert p.run(op, "sftp://ok/home/me", f"sftp://ok/{dst}", name)[0] == SAME, (op, dst)
        assert p.run(op, "sftp://ok/home/me/a/b", "sftp://ok/home/me/same/b", "f", answer="overwrite")[0] == SAME
    assert p.run("MOVE", "sftp://ok/home/me/a/b", str(p.there / "a/b"), "f", answer="overwrite")[0] == SAME      # this computer under two addresses
    assert p.run("MOVE", str(p.there / "a/b"), "sftp://ok/home/me/a/b", "f", answer="overwrite")[0] == SAME
    assert (p.there / "a/b/f").read_bytes() == b"keep"
    for name in ("..", ".", "%2e%2e", "a%2Fb", "%2Fetc"):
        assert p.run("DELETE", "sftp://ok/home/me/a", "", name)[0] == -22, name
    assert (p.there / "a/b/f").exists()
    p.no_leftovers()
    p.clean()
    say("[PASS] SW6. nothing leaves its folder, nothing is moved onto itself")


def test_changes(p: Place) -> None:
    put(p.there / "d/e/f", b"1")
    put(p.there / "keep", b"1")
    put(p.root / "outside/f", b"1")
    os.symlink(p.root / "outside", p.there / "d/out")
    assert p.run("DELETE", "sftp://ok/home/me", "", "d")[0] == 0 and os.listdir(p.there) == ["keep"] and (p.root / "outside/f").exists()
    put(p.root / "~/f", b"tilde")
    assert b"%7E" in p.ls("sftp://ok/") and b"~" not in p.ls("sftp://ok/")
    assert p.run("DELETE", "sftp://ok/", "", "%7E")[0] == 0 and not (p.root / "~").exists() and (p.there / "keep").exists()
    assert p.run("DELETE", "sftp://ok/home/me", "", "gone")[0] == NOENT and p.run("DELETE", "sftp://readonly/home/me", "", "keep")[0] == EACCES
    for op, name in (("MKDIR", "dir%20one"), ("NEWFILE", "file%20one")):
        assert p.run(op, f"sftp://ok/home/me/{name}")[0] == 0 and p.run(op, f"sftp://ok/home/me/{name}")[0] in (EEXIST, EREMOTE)
        assert p.run(op, "sftp://ok/home/me/no/x")[0] == NOENT and p.run(op, "sftp://readonly/home/me/x")[0] == EACCES
    assert (p.there / "dir one").is_dir() and (p.there / "file one").read_bytes() == b"" and (p.there / "file one").stat().st_mode & 0o777 == 0o644
    assert p.run("RENAME", "sftp://ok/home/me/keep", "sftp://ok/home/me/kept")[0] == 0 and (p.there / "kept").read_bytes() == b"1"
    assert p.run("RENAME", "sftp://ok/home/me/kept", "sftp://ok/home/me/file%20one")[0] == EEXIST and (p.there / "file one").read_bytes() == b""
    assert p.run("RENAME", "sftp://ok/home/me/kept", "sftp://other/home/me/x")[0] == EREMOTE
    assert p.run("CHMOD", "sftp://ok/home/me/kept", "4751")[0] == 0 and (p.there / "kept").stat().st_mode & 0o7777 == 0o4751
    assert p.run("CHMOD", "sftp://ok/home/me/kept", f"600:{os.getuid()}:{os.getgid()}")[0] == 0 and (p.there / "kept").stat().st_mode & 0o7777 == 0o600
    p.clean()
    say("[PASS] SW7. delete, new folders and files, names and rights")


def test_cancel(p: Place) -> None:
    put(p.here / "big", os.urandom(6_000_000))
    put(p.there / "back", os.urandom(6_000_000))
    assert p.run("MOVE", str(p.here), "sftp://crawls/home/me", "big", CANCEL_AT="100000")[0] == CANCEL and not (p.there / "big").exists() and (p.here / "big").exists()
    assert p.run("MOVE", "sftp://ok/home/me", str(p.here), "back", CANCEL_AT="1")[0] in (CANCEL, 0)
    assert (p.there / "back").exists() != (p.here / "back").exists()
    p.no_leftovers()
    p.clean()
    say("[PASS] SW8. a cancel tidies up on the server too")


def test_two(p: Place) -> None:
    want = plant(p.there / "t")
    (p.there / "to").mkdir()
    for op in ("COPY", "MOVE"):
        assert p.run(op, "sftp://ok/home/me", "sftp://other/home/me/to", "t") == (0, 0, 0, "") and tree(p.there / "to/t") == want
        assert (p.there / "t").exists() == (op == "COPY")
        shutil.rmtree(p.there / "to/t")
    p.clean()
    say("[PASS] SW9. from one server to another")


def test_kill(p: Place) -> None:
    data = os.urandom(900_000)
    for i in range(6):
        put(p.here / "f", data)
        put(p.there / "f", b"old")
        run = subprocess.Popen([str(p.exe), "overwrite", "0", "MOVE", str(p.here), "sftp://crawls/home/me", "f"], env=p.env, stdout=subprocess.DEVNULL, start_new_session=True)
        time.sleep(0.15 + 0.35 * i)
        os.killpg(run.pid, 9)
        run.wait()
        time.sleep(0.3)
        assert (p.there / "f").read_bytes() in (b"old", data) and ((p.here / "f").exists() or (p.there / "f").read_bytes() == data), i
        p.clean()
    say("[PASS] SW10. a kill at any moment leaves whole files")


# (module, name, old, new, the test that has to notice)
MUTANTS = [
    ("sftp_file", "unverified move", "t->verify) why = sftp_get(t->to, t->tmp, fd, SFTP_COMPARE", "false) why = sftp_get(t->to, t->tmp, fd, SFTP_COMPARE", "trouble"),
    ("sftp_file", "alias", "return !why ? sftp_fail(-FS_ERR_SAME) :", "return !why ? SFTP_OK :", "hostile"),
    ("sftp_file", "silent replace", "return *replace && t->to && !t->to->can_replace ? SFTP_NO_REPLACE : SFTP_OK;", "return SFTP_OK;", "plain"),
    ("sftp_file", "leftover", "    (void)side_remove(t->to, t->tmp, false);  ", "    (void)0;  ", "trouble"),
    ("sftp_file", "rights", "a.mode ? a.mode & 0777 : 0644", "0644", "trees"),
    ("sftp_tree", "through a link", "(there.mode & S_IFMT) != S_IFDIR", "false", "hostile"),
    ("sftp_tree", "folder too early", "t->move && t->left + t->kept == stay", "t->move && false", "moves"),
    ("sftp_tree", "link followed", "case S_IFLNK: return sftp_copy_link(t, fresh);", "case S_IFLNK: return sftp_copy_file(t, a, fresh);", "trees"),
    ("sftp_side", "clobber", "if (sftp_stat(c, to, false, &a) == SFTP_OK) return sftp_fail(-EEXIST);", "", "changes"),
    ("sftp_side", "slash in a name", "name.p[i] && name.p[i] != '/'", "name.p[i]", "hostile"),
    ("sftp_task", "into itself", "return path_is_same_or_descendant(a, b) ? sftp_fail(-FS_ERR_SAME) : SFTP_OK;", "return SFTP_OK;", "hostile"),
    ("sftp_task", "dots", "!str_cmp(last, \"..\") ||", "", "hostile"),
    ("sftp_task", "no word on the flush", "!t->to->can_flush ? SFTP_NO_FLUSH", "false ? SFTP_NO_FLUSH", "plain"),
    ("sftp_xfer", "lost answers", "    c->stray += busy;\n    if (!attrs_id)", "    if (!attrs_id)", "cancel"),
]


def mutant(top: Path, i: int) -> bool:
    module, name, old, new, test = MUTANTS[i]
    src = next(m for m in MODS if Path(m).stem == module)
    text = (H.ROOT / src).read_text()
    assert old in text, f"mutation anchor vanished: {name}"
    d = top / f"m{i}"
    d.mkdir()
    (d / f"{module}.c").write_text(text.replace(old, new, 1))
    try:
        exe = build("x86_64", d / "exe", **{module: d / f"{module}.c"})
        (d / "t").mkdir()
        globals()[f"test_{test}"](Place(d / "t", exe))
    except (AssertionError, subprocess.SubprocessError, OSError, ValueError):
        return True
    return False


def test_mutants(p: Place) -> None:
    with ThreadPoolExecutor(8, "mut") as pool:
        lost = [MUTANTS[i][1] for i, ok in enumerate(pool.map(lambda i: mutant(p.t, i), range(len(MUTANTS)))) if not ok]
    assert not lost, f"mutants not noticed: {lost}"
    print(f"[PASS] SW11. {len(MUTANTS)}/{len(MUTANTS)} mutants are noticed")


def build(arch: str, t: Path, **replace: Path) -> Path:
    t.mkdir()
    return H.build(arch, t, ["tests/harness/sftp_task_cli.c", *(str(replace.get(Path(m).stem, m)) for m in MODS)], cflags=["-I", str(H.ROOT / "build"), "-I", str(H.ROOT / "src/fs")])


TESTS = (test_trees, test_conflicts, test_moves, test_trouble, test_plain, test_hostile, test_changes, test_cancel, test_two, test_kill, test_mutants)


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="sw_") as d:
        top = Path(d).resolve()
        exe = build("x86_64", top / "x86")
        for i, test in enumerate(TESTS):
            if len(sys.argv) < 2 or test.__name__ in sys.argv[1:]:
                (top / str(i)).mkdir()
                test(Place(top / str(i), exe))
    print("ALL SFTP WRITE TESTS PASSED.")


if __name__ == "__main__":
    main()
