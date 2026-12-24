#!/usr/bin/env python3
"""Copying, moving and deleting with a provider package: src/fs/vfs_{call,file,task}.c in the background worker, against tests/vfs_box.py.
The interface to it is in tests/test_vfs_write_ui.py, the docker package in tests/test_vfs_packages.py.

VW1 a tree there and back: bytes, rights, times, odd names; links to folders and what is no file are left and counted
VW2 conflicts: overwrite, skip, a new name, a cancel; a folder takes a folder in; a file and a folder do not replace each other
VW3 a move: the source goes last, folders only when they are empty; inside one provider it is a rename
VW4 a provider that damages, lies, dies, refuses, hangs, lists a part: the source of a move stays, no unfinished file, its words are the reason
VW5 names of a hostile provider stay in the folder; into itself, with a server of sftp://: refused
VW6 delete, mkdir, a new file, rename; VW7 saving for F4; VW8 a cancel ends the provider; VW9 between two providers; VW10 what the manifest allows
VW11 mutants
"""

import ast
import os
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import c_harness as H  # noqa: E402
import test_sftp_write as W  # noqa: E402
import vfs_box  # noqa: E402
from test_sftp_write import CANCEL, EEXIST, EISDIR, EREMOTE, MT, SAME, tree  # noqa: E402
from test_vfs_packages import put  # noqa: E402

EBADMSG, UNSUPPORTED, CHANGED = W.EBADMSG, -95, "sftp:"


class Place(W.Place):
    def __init__(self, t: Path, exe: Path) -> None:
        super().__init__(t, exe)
        vfs_box.install(self.pk)
        vfs_box.install(self.pk, "old", "")
        (t / "traced").write_text(f'#!/bin/sh\necho $$ >> {t}/pids\nexec {self.exe} "$@"\n')     # /tmp/duop-<uid>-<pid> is its private folder
        (t / "traced").chmod(0o755)
        self.exe = t / "traced"

    def calls(self) -> list[list[str]]:
        return [ast.literal_eval(x) for x in self.log.read_text().splitlines()] if self.log.exists() else []

    def no_leftovers(self) -> None:
        super().no_leftovers()
        left = [p for p in self.there.rglob("*.part")] + [p for pid in (self.t / "pids").read_text().split() for p in Path(f"/tmp/duop-{os.getuid()}-{pid}").glob("vfs_*") if p.stat().st_mtime >= self.exe.stat().st_mtime]
        assert not left, left
        own = {f"/tmp/duop-{os.getuid()}-{pid}" for pid in (self.t / "pids").read_text().split()}
        strays = {os.path.dirname(a) for c in self.calls() for a in c[1:] if a.startswith("/tmp/duop-")} - own
        assert not strays, f"a worker makes a folder of its own, and nobody removes it: {strays}"


def plant(top: Path) -> dict:
    for name, data in (("big.bin", os.urandom(300_007)), ("empty", b""), ("sub/deep/x.txt", b"deep"), ("sub/a%41;$(id)", b"odd"), ("sub/tab\there \udcff", b"bytes"), ("sub/~", b"tilde"), ("-rf", b"dash")):
        put(top / name, data)
        os.chmod(top / name, 0o640)
        os.utime(top / name, (MT, MT))
    (top / "hollow").mkdir()
    return {k: v if v[0] != "dir" else "dir" for k, v in tree(top).items()}


def same(top: Path, want: dict) -> None:
    got = {k: v if v[0] != "dir" else "dir" for k, v in tree(top).items()}
    assert got == want, (set(got) ^ set(want), [k for k in got if got.get(k) != want.get(k)])


def test_trees(p: Place) -> None:
    want = plant(p.here / "t")
    assert p.run("COPY", str(p.here), "box://ok", "t") == (0, 0, 0, "")
    same(p.there / "t", want)
    os.symlink("deep", p.there / "t/sub/to_dir")
    os.symlink("deep/x.txt", p.there / "t/sub/to_file")
    assert p.run("COPY", "box://ok", str(p.here / "back"), "t") == (0, 1, 0, "")
    assert (p.here / "back/sub/to_file").read_bytes() == b"deep" and not (p.here / "back/sub/to_file").is_symlink()
    (p.here / "back/sub/to_file").unlink()
    same(p.here / "back", want)
    os.symlink("x", p.here / "t/link")
    os.mkfifo(p.here / "t/pipe")
    (p.here / "into").mkdir()
    assert p.run("COPY", str(p.here), "box://ok/", "t", answer="skip")[:2] == (0, 2)
    assert p.run("COPY", "old://ok/t", str(p.here / "into"), "big.bin", "empty") == (0, 0, 0, ""), "copying from a package that only reads"
    assert sorted(os.listdir(p.here / "into")) == ["big.bin", "empty"]
    assert p.run("COPY", "box://renames/t", str(p.here / "into/r"), "big.bin")[0] == 0 and (p.here / "into/r").read_bytes() == (p.here / "t/big.bin").read_bytes()
    assert p.run("COPY", "old://found", str(p.here / "into"), "t/sub/deep/x.txt")[0] == 0 and (p.here / "into/x.txt").read_bytes() == b"deep", "a result of a search"
    assert p.run("COPY", "old://found", str(p.here / "into"), "t/sub/deep/y.txt", "../x.txt")[0] < 0
    log = (p.t / "state/duop/ops.log").read_text()
    assert "box://ok/t" in log
    p.no_leftovers()
    p.clean()
    W.say("[PASS] VW1. a tree there and back")


def test_conflicts(p: Place) -> None:
    for there_is_target in (True, False):
        src, dst = (p.here, p.there) if there_is_target else (p.there, p.here)
        a, b = (str(p.here), "box://ok") if there_is_target else ("box://ok", str(p.here))
        put(src / "f.txt", b"new")
        put(dst / "f.txt", b"old")
        assert p.run("COPY", a, b, "f.txt", answer="skip") == (0, 0, 1, "") and (dst / "f.txt").read_bytes() == b"old"
        assert p.run("MOVE", a, b, "f.txt", answer="skip") == (0, 0, 1, "") and (src / "f.txt").exists() and (dst / "f.txt").read_bytes() == b"old"
        assert p.run("COPY", a, b, "f.txt", answer="rename")[0] == 0 and (dst / "f.txt").read_bytes() == b"old" and b"new" in [x.read_bytes() for x in dst.iterdir()]
        assert p.run("COPY", a, b, "f.txt", answer="cancel")[0] == CANCEL and (dst / "f.txt").read_bytes() == b"old"
        assert p.run("COPY", a, b, "f.txt", answer="overwrite") == (0, 0, 1, "") and (dst / "f.txt").read_bytes() == b"new"
        put(src / "d/one", b"1")
        put(dst / "d/two", b"2")
        assert p.run("COPY", a, b, "d") == (0, 0, 0, "") and sorted(os.listdir(dst / "d")) == ["one", "two"]
        put(src / "e", b"file")
        (dst / "e").mkdir()
        put(dst / "g", b"file")
        put(src / "g/x", b"x")
        assert p.run("COPY", a, b, "e", "g")[0] == EISDIR and p.run("COPY", a, b, "g", "g")[0] == EEXIST and (dst / "g").read_bytes() == b"file"
        p.no_leftovers()
        p.clean()
    put(p.here / "f", b"x")
    assert p.run("COPY", str(p.here), "box://raced", "f")[0] == EEXIST and not (p.there / "f").exists()
    p.clean()
    W.say("[PASS] VW2. conflicts")


def test_moves(p: Place) -> None:
    want = plant(p.here / "t")
    assert p.run("MOVE", str(p.here), "box://ok", "t") == (0, 0, 0, "") and not (p.here / "t").exists()
    same(p.there / "t", want)
    p.log.unlink()
    (p.there / "d").mkdir()
    assert p.run("MOVE", "box://ok", "box://ok/d", "t") == (0, 0, 0, "") and not (p.there / "t").exists()
    same(p.there / "d/t", want)
    assert [c[0] for c in p.calls()].count("RENAME") == 1 and not {"READ", "WRITE", "REMOVE"} & {c[0] for c in p.calls()}
    os.symlink("deep", p.there / "d/t/sub/to_dir")
    assert p.run("MOVE", "box://ok/d", str(p.here), "t") == (0, 1, 0, "")
    same(p.here / "t", want)
    left = sorted(x.name for x in p.there.rglob("*"))
    assert left == ["d", "sub", "t", "to_dir"], left
    assert all("all" not in c for c in p.calls()), "a move never removes a folder with what is in it"
    put(p.here / "a", b"new")
    put(p.there / "a", b"old")
    assert p.run("MOVE", str(p.here), "box://ok", "a", answer="overwrite") == (0, 0, 1, "") and not (p.here / "a").exists() and (p.there / "a").read_bytes() == b"new"
    os.symlink(p.there, p.t / "alias")
    assert p.run("MOVE", "box://ok", str(p.t / "alias"), "a", answer="overwrite")[0] == SAME and (p.there / "a").read_bytes() == b"new", "the target is the source"
    put(p.there / "d/a", b"another")
    assert p.run("MOVE", "box://ok", "box://ok/d", "a", answer="overwrite")[0] == EEXIST and (p.there / "a").exists() and (p.there / "d/a").read_bytes() == b"another"
    p.no_leftovers()
    p.clean()
    W.say("[PASS] VW3. moves")


def test_trouble(p: Place) -> None:
    put(p.here / "f", b"content of a file")
    for mood, code, words in (("damages", EBADMSG, ""), ("liar", EREMOTE, "vfs:box: No such file"), ("dies", EREMOTE, "vfs:"), ("readonly", EREMOTE, "vfs:box: ")):
        got = p.run("MOVE", str(p.here), f"box://{mood}", "f")
        assert got[0] == code and got[3].startswith(words) and "\x1b" not in got[3], (mood, got)
        assert (p.here / "f").read_bytes() == b"content of a file", mood
        p.no_leftovers()
        (p.there / "f").unlink(missing_ok=True)
    assert p.run("COPY", str(p.here), "box://damages", "f", verify=True)[0] == EBADMSG
    (p.here / "f").unlink()
    put(p.there / "f", b"content of a file")
    put(p.here / "f", b"old")
    for mood, op in (("shortens", "COPY"), ("shortens", "MOVE"), ("keeps", "MOVE")):
        got = p.run(op, f"box://{mood}", str(p.here), "f", answer="overwrite")
        assert got[0] == EREMOTE and (p.there / "f").exists(), (mood, got)
        assert (p.here / "f").read_bytes() == (b"content of a file" if mood == "keeps" else b"old"), mood
        p.no_leftovers()
    assert got[3] == "vfs:box: the lid is closed", got
    for name in ("sub/a", "sub/b"):
        put(p.there / "t" / name, b"x")
    assert p.run("MOVE", "box://partial", str(p.here), "t") == (0, 1, 0, "") and (p.there / "t/sub").is_dir() and not (p.there / "t/sub/a").exists()
    assert not any(c[0] == "REMOVE" and c[1].endswith("/sub") for c in p.calls()), "an unseen entry may be in it"
    assert p.run("COPY", "gone://ok", str(p.here), "t")[0] < 0
    p.clean()
    W.say("[PASS] VW4. trouble")


def test_hostile(p: Place) -> None:
    put(p.there / "ok", b"ok")
    put(p.there / "e/ok", b"ok")
    got = p.run("COPY", "box://evil", str(p.here / "x"), "e")
    assert got[0] == 0 and got[1] == 7, got
    (p.here / "x").mkdir(exist_ok=True)
    for name in ("../up", "..", "%2e%2e", "a%2Fb"):
        assert p.run("COPY", "box://evil/e", str(p.here / "x"), name)[0] < 0, name
    assert sorted(x.name for x in p.here.rglob("*")) == ["ok", "x"] and sorted(x.name for x in p.t.iterdir() if x.name == "up") == []
    put(p.there / "t/x", b"x")
    assert p.run("COPY", "box://ok", "box://ok/t", "t")[0] == SAME and p.run("MOVE", "box://ok", "box://ok/t/new", "t")[0] == SAME
    assert p.run("COPY", "box://ok", "box://ok/ok", "ok")[0] == SAME and (p.there / "ok").read_bytes() == b"ok"
    assert p.run("COPY", "box://ok", "sftp://ok/home/me/d", "t")[0] == UNSUPPORTED and p.run("COPY", "sftp://ok/home/me", "box://ok/d", "t")[0] == UNSUPPORTED
    assert sorted(os.listdir(p.there)) == ["e", "ok", "t"]
    p.clean()
    W.say("[PASS] VW5. hostile names, itself")


def test_changes(p: Place) -> None:
    assert p.run("MKDIR", "box://ok/new%41")[0] == 0 and (p.there / "newA").is_dir() and p.run("MKDIR", "box://ok/newA")[0] == EEXIST
    assert p.run("NEWFILE", "box://ok/f")[0] == 0 and (p.there / "f").read_bytes() == b"" and (p.there / "f").stat().st_mode & 0o777 == 0o644
    put(p.there / "f", b"full")
    assert p.run("NEWFILE", "box://ok/f")[0] == EEXIST and (p.there / "f").read_bytes() == b"full"
    assert p.run("RENAME", "box://ok/f", "box://ok/g")[0] == 0 and (p.there / "g").read_bytes() == b"full"
    put(p.there / "h", b"h")
    assert p.run("RENAME", "box://ok/g", "box://ok/h")[0] == EEXIST and (p.there / "h").read_bytes() == b"h"
    assert p.run("RENAME", "box://ok/g", "box://other/i")[0] == -18
    put(p.there / "newA/deep/x", b"x")
    assert p.run("DELETE", "box://ok", "", "newA", "h") == (0, 0, 0, "") and os.listdir(p.there) == ["g"]
    assert p.run("DELETE", "box://keeps", "", "g") == (EREMOTE, 0, 0, "vfs:box: the lid is closed") and (p.there / "g").exists()
    assert p.run("MKDIR", "box://flat/seen") == (EREMOTE, 0, 0, "vfs:no empty folders here")
    put(p.here / "t/sub/x", b"x")
    (p.here / "t/hollow").mkdir()
    assert p.run("MOVE", str(p.here), "box://flat", "t") == (0, 1, 0, "") and (p.here / "t/hollow").is_dir() and not (p.here / "t/sub").exists(), "a folder that would be lost stays"
    (p.here / "t/hollow").rmdir()
    assert p.run("MOVE", "box://flat", str(p.here), "t") == (0, 0, 0, "") and (p.here / "t/sub/x").exists() and os.listdir(p.there) == ["g"], "folders that went with their last file"
    p.no_leftovers()
    p.clean()
    W.say("[PASS] VW6. small changes, a storage without empty folders")


def test_save(p: Place) -> None:
    f, new, was = p.there / "f", p.here / "new", p.here / "was"

    def save(text: bytes, before: bytes | None, mood: str = "ok") -> tuple:
        put(new, text)
        put(was, before or b"")
        return p.run("SAVE", f"box://{mood}/f", str(new), *([str(was)] if before is not None else []))

    put(f, b"old")
    f.chmod(0o751)
    assert save(b"new", b"old")[0] == 0 and f.read_bytes() == b"new" and f.stat().st_mode & 0o777 == 0o751
    for theirs in (b"their text", b"neW", b""):
        put(f, theirs)
        assert save(b"mine", b"new") == (EREMOTE, 0, 0, "sftp:15:0") and f.read_bytes() == theirs
    assert save(b"mine", None)[0] == 0 and f.read_bytes() == b"mine"
    assert save(b"more", b"mine", "damages")[0] == EBADMSG and new.read_bytes() == b"more"
    f.unlink()
    assert save(b"x", b"mine")[3] == "sftp:15:0" and not f.exists() and save(b"x", None)[0] == 0 and f.read_bytes() == b"x"
    f.unlink()
    f.mkdir()
    assert save(b"x", None)[3] == "sftp:7:0"
    p.no_leftovers()
    p.clean()
    W.say("[PASS] VW7. saving")


def test_cancel(p: Place) -> None:
    put(p.here / "big", os.urandom(4_000_000))
    put(p.there / "far", os.urandom(4_000_000))
    for a, b, name in ((str(p.here), "box://crawls", "big"), ("box://crawls", str(p.here), "far")):
        t0 = time.monotonic()
        assert p.run("MOVE", a, b, name, CANCEL_AT="200000")[0] == CANCEL and time.monotonic() - t0 < 3
        assert (p.here / "big").exists() and (p.there / "far").exists() and not (p.here / "far").exists() and not (p.there / "big").exists()
    size = (p.there / "big.part").stat().st_size
    time.sleep(0.3)
    assert (p.there / "big.part").stat().st_size == size, "the provider still runs"
    (p.there / "big.part").unlink()
    p.no_leftovers()
    p.clean()
    W.say("[PASS] VW8. a cancel ends the provider")


def test_two(p: Place) -> None:
    want = plant(p.there / "t")
    assert p.run("COPY", "old://ok", "box://ok/copy", "t") == (0, 0, 0, "")
    same(p.there / "copy", want)
    (p.there / "d").mkdir()
    assert p.run("MOVE", "box://ok", "box://other/d", "t") == (0, 0, 0, "") and not (p.there / "t").exists()
    same(p.there / "d/t", want)
    p.no_leftovers()
    p.clean()
    W.say("[PASS] VW9. between two providers")


MUTANTS = (
    ("vfs_call", "a status 17 is a failure like others", "g_job.code == VFS_STATUS_EXISTS", "g_job.code == 99", "changes"),
    ("vfs_call", "what is missing is not noticed", "g_job.why[0] != 0}", "false}", "trouble"),
    ("vfs_call", "a slash in a name", "if (!c || c == '/' || n + 1 >= cap)", "if (!c || n + 1 >= cap)", "hostile"),
    ("vfs_call", "a cancel does not end the provider", "            vfs_job_stop(&g_job);\n            return SFTP_CANCELLED;", "            continue;", "cancel"),
    ("vfs_file", "the size is not compared", "(uint64_t)st.size != e->size", "false", "trouble"),
    ("vfs_file", "a move does not read back", "if (!why && t->verify) why = same_bytes(t->last, file);", "", "trouble"),
    ("vfs_file", "the target may be the source", "if (!why && t->move && replace) why = not_itself(t);", "", "moves"),
    ("vfs_file", "overwriting between two names of a provider", "if (t->move && t->from && t->to) return", "if (false) return", "moves"),
    ("vfs_file", "saving over somebody's work", "if (original) why = same_bytes(uri, original);", "", "save"),
    ("vfs_file", "a skipped file is moved", "if (!why && !skip) why", "if (!why) why", "conflicts"),
    ("vfs_file", "an unfinished file stays", "if (t->tmp[0]) (void)os_unlinkat(AT_FDCWD, t->tmp, 0);", "", "trouble"),
    ("sftp_task", "a worker makes a folder of its own", "(void)tmp_ensure_dir(nullptr, 0);", "", "moves"),
    ("vfs_file", "the copy read back stays", "(void)os_unlinkat(AT_FDCWD, back, 0);", "", "moves"),
    ("vfs_task", "an empty folder is lost", "&& files == g_fs_progress->done_files", "&& false", "changes"),
    ("vfs_task", "a folder that is gone counts", "if (!t->from || !gone(t->src)) t->left++;", "t->left++;", "changes"),
    ("vfs_task", "into itself", "path_is_same_or_descendant(t->src, t->dst)", "false", "hostile"),
    ("vfs_task", "a folder with something left goes", "t->move && t->left + t->kept == stay", "t->move", "trouble"),
    ("vfs_task", "a link to a folder is followed", "kind == S_IFDIR && !e->link) return copy", "kind == S_IFDIR) return copy", "trees"),
    ("vfs_task", "a rename where something is", "&& !vfs_find(&there, path_basename(t->dst), &old)", "", "moves_seen"),
    ("vfs_task", "a rename to another place", "return same_place(job->src_dir, job->dst) ?", "return true ?", "changes"),
)


def mutant(top: Path, i: int) -> bool:
    module, name, old, new, test = MUTANTS[i]
    text = (H.ROOT / f"src/fs/{module}.c").read_text()
    assert old in text, f"mutation anchor vanished: {name}"
    d = top / f"m{i}"
    d.mkdir()
    (d / f"{module}.c").write_text(text.replace(old, new, 1))
    try:
        exe = W.build("x86_64", d / "exe", **{module: d / f"{module}.c"})
        (d / "t").mkdir()
        globals()[f"test_{test}"](Place(d / "t", exe))
    except (AssertionError, subprocess.SubprocessError, OSError, ValueError):
        return True
    return False


def test_mutants(p: Place) -> None:
    with ThreadPoolExecutor(8, "mut") as pool:
        lost = [MUTANTS[i][1] for i, ok in enumerate(pool.map(lambda i: mutant(p.t, i), range(len(MUTANTS)))) if not ok]
    assert not lost, f"mutants not noticed: {lost}"
    print(f"[PASS] VW11. {len(MUTANTS)}/{len(MUTANTS)} mutants are noticed")


TESTS = (test_trees, test_conflicts, test_moves, test_trouble, test_hostile, test_changes, test_save, test_cancel, test_two, test_mutants)


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="vw_") as d:
        top = Path(d).resolve()
        exe = W.build("x86_64", top / "x86")
        for i, test in enumerate(TESTS):
            if len(sys.argv) < 2 or test.__name__ in sys.argv[1:]:
                (top / str(i)).mkdir()
                test(Place(top / str(i), exe))
    print("ALL VFS WRITE TESTS PASSED.")


if __name__ == "__main__":
    main()
