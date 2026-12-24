#!/usr/bin/env python3
"""Two folders made alike (src/fs/sync_{plan,compare,run}.c): folders of this computer and of the stand-in server of tests/vfs_fakes.py in every
combination. The window is in tests/test_sync_ui.py.

SY1 what the rows say: only on one side, newer, different, a file against a folder, links; two seconds are no difference; by the bytes
SY2 every mode ends with what it promises, and a second comparison finds nothing more; other files stay; the trash; the journal
SY3 the user's own choice for a row; what cannot be chosen
SY4 what changed after the comparison is left alone: replaced, gone, new, a folder that got a file
SY5 trouble: a folder that cannot be read never counts as empty; a server that is full, cuts, forbids; a cancel; the same folder, one inside the other
SY6 a kill at any moment leaves whole files; SY7 mutants
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import c_harness as H  # noqa: E402
import test_sftp_write as W  # noqa: E402

MODS = ["tests/harness/sync_cli.c", *W.MODS]
T = 1_600_000_000
PAIRS = (("", ""), ("", "ok"), ("ok", ""), ("ok", "ok"), ("ok", "short"))
Row = tuple[str, str, str, str]


def build(arch: str, t: Path, **replace: Path) -> Path:
    t.mkdir()
    return H.build(arch, t, [str(replace.get(Path(m).stem, m)) for m in MODS], cflags=["-I", str(H.ROOT / "build"), "-I", str(H.ROOT / "src/fs")])


class Pair(W.Place):
    """`l` and `r`, each here or on a server"""

    def sides(self, left: str, right: str) -> None:
        self.clean()
        shutil.rmtree(self.t / "home/.local", ignore_errors=True)
        (self.t / "home/.local/share").mkdir(parents=True)
        shutil.rmtree(self.t / "state", ignore_errors=True)
        self.l, self.r = (self.there if left else self.here) / "l", (self.there if right else self.here) / "r"
        self.l.mkdir(), self.r.mkdir()
        self.at = [f"sftp://{h}/home/me/{n}" if h else str(self.here / n) for h, n in ((left, "l"), (right, "r"))]

    def go(self, mode: str, *acts: str, by: str = "size", between=None, **env: str) -> tuple[list[Row], str]:
        """the rows, and the last line"""
        env = {**self.env, **env, **({"WAIT": "1"} if between else {})}
        p = subprocess.Popen([str(self.exe), *self.at, by, mode, *acts], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        text = ""
        if between:
            while not text.rstrip("\n").split("\n")[-1].startswith("same "):
                line = p.stdout.readline()
                assert line, (text, p.stderr.read())
                text += line
            between()
        out, err = p.communicate("\n", timeout=70)
        assert p.returncode in (0, 1) and not err, (p.returncode, text, out, err)
        lines = (text + out).splitlines()
        rows = [(w[4], w[0], w[1], f"{w[2]} {w[3]}") for w in (x.split(" ", 4) for x in lines if re.match(r"\S+ \S+ \d+:\d+ \d+:\d+ ", x))]
        return rows, lines[-1]

    def kinds(self, *a, **k) -> dict[str, str]:
        return {r[0]: r[1] for r in self.go("-", *a, **k)[0]}


def put(p: Path, data: bytes | str, at: int = T) -> None:
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_bytes(data.encode() if isinstance(data, str) else data)
    os.utime(p, (at, at))


def plant(p: Pair) -> None:
    for d in (p.l, p.r):
        put(d / "same.txt", "same")
        put(d / "sub/same too", "2")
        os.symlink("same.txt", d / "link")
        (d / "empty").mkdir()
    put(p.l / "only l.txt", "left")
    put(p.l / "new/a", "aa")
    put(p.l / "new/deep/b", "bbb")
    put(p.r / "sub/only%41r", "right")
    put(p.l / "sub/l newer", "new", T + 100)
    put(p.r / "sub/l newer", "older")
    put(p.l / "r_newer", "old")
    put(p.r / "r_newer", "newest", T + 100)
    put(p.l / "zdiff", "12")
    put(p.r / "zdiff", "123", T + 1)
    put(p.l / "kind", "file")
    put(p.r / "kind/inner", "x")
    os.symlink("x", p.l / "links")
    os.symlink("y", p.r / "links")


WANT = {"only l.txt": "left", "new": "left", "sub/only%41r": "right", "sub/l newer": "left_new", "r_newer": "right_new", "zdiff": "diff", "kind": "kind", "links": "diff"}


def test_rows(p: Pair) -> None:
    for pair in PAIRS:
        p.sides(*pair)
        plant(p)
        rows, last = p.go("-")
        assert {r[0]: r[1] for r in rows} == WANT and last == "same 3 odd 0", (pair, rows, last)
        assert [r[0] for r in rows if r[0] == "new" and r[3] == "4:5 0:0"], rows
        names = [r[0] for r in rows]
        assert names == sorted(names, key=lambda n: [x.encode() for x in n.split("/")]), names
        put(p.l / "same.txt", "same", T + 2)
        put(p.l / "sub/same too", "3", T)                                  # only the bytes tell
        assert p.kinds() == WANT
        got = p.kinds(by="bytes")
        assert got == {**WANT, "sub/same too": "diff"}, got
        put(p.l / "same.txt", "same", T + 3)
        assert p.kinds()["same.txt"] == "left_new" and "same.txt" not in p.kinds(by="bytes")
    p.sides("", "")
    os.mkfifo(p.l / "pipe")
    put(p.r / ".duop-ovw.0123", "unfinished")
    big = os.urandom(200_000)
    put(p.l / "f", big)
    put(p.r / "f", big[:-1] + bytes([big[-1] ^ 1]))
    assert p.go("-") == ([], "same 1 odd 1") and p.kinds(by="bytes") == {"f": "diff"}
    W.say("[PASS] SY1. what differs, in every combination of here and there")


def content(d: Path) -> dict[str, object]:
    return {str(x.relative_to(d)): os.readlink(x) if x.is_symlink() else None if x.is_dir() else x.read_bytes() for x in sorted(d.rglob("*"))}


def test_modes(p: Pair) -> None:
    for pair in PAIRS:
        for mode in ("newer", "right", "mirror_right", "left", "mirror_left"):
            p.sides(*pair)
            plant(p)
            l, r = content(p.l), content(p.r)
            _, last = p.go(mode)
            assert re.match(r"run 0 copied \d+ deleted \d+ changed 0 failed 0 $", last), (pair, mode, last)
            nl, nr = content(p.l), content(p.r)
            here = {k: v for k, v in (nl if "left" in mode else nr).items() if not k.startswith("kind")}
            want = {k: v for k, v in (r if "left" in mode else l).items() if not k.startswith("kind")}
            if mode == "newer":
                assert nl["r_newer"] == nr["r_newer"] == b"newest" and nl["sub/l newer"] == nr["sub/l newer"] == b"new" and nl["zdiff"] == b"12" and nr["zdiff"] == b"123"
                assert nl["sub/only%41r"] == b"right" and nr["new/deep/b"] == b"bbb" and nr["links"] == "y" and nl["links"] == "x"
            elif "mirror" in mode:
                assert here == want, (pair, mode)
            else:
                assert here == {**{k: v for k, v in (l if "left" in mode else r).items() if not k.startswith("kind")}, **want}, (pair, mode)
            assert (nr if "left" in mode else nl) == (r if "left" in mode else l) or mode == "newer", (pair, mode)
            assert nl["kind"] == b"file" and nr["kind/inner"] == b"x"
            again, _ = p.go(mode)
            assert all(x[2] == "skip" for x in again), (pair, mode, again)
            gone = "sub/only%41r" if mode == "mirror_right" else "only l.txt"
            trash = p.t / "home/.local/share/Trash/files" / Path(gone).name
            assert trash.exists() == ("mirror" in mode and not pair["left" not in mode]), (pair, mode, trash)
            p.no_leftovers()
            log = (p.t / "state/duop/ops.log").read_text().splitlines()
            assert log and all(x.split("\t")[2] == "OK" for x in log) and any(x.split("\t")[5].startswith(tuple(p.at)) for x in log), log
    W.say("[PASS] SY2. every mode gives what it promises, a second run has nothing to do")


def test_choice(p: Pair) -> None:
    p.sides("", "ok")
    plant(p)
    _, last = p.go("newer", "zdiff=2", "r_newer=1", "only l.txt=3", "sub/only%41r=0", "links=1")
    assert last.startswith("run 0 copied 8 deleted 1 changed 0 failed 0"), last
    l, r = content(p.l), content(p.r)
    assert l["zdiff"] == b"123" and r["r_newer"] == b"old" and "only l.txt" not in {**l, **r} and "sub/only%41r" not in l and r["links"] == "x"
    p.sides("", "")
    plant(p)
    for bad in ("kind=1", "kind=3", "zdiff=3", "only l.txt=2", "sub/only%41r=1"):
        assert subprocess.run([str(p.exe), *p.at, "size", "newer", bad], env=p.env, capture_output=True).returncode == 92, bad
    W.say("[PASS] SY3. each row does what was chosen for it")


def test_meanwhile(p: Pair) -> None:
    for pair in PAIRS[:4]:
        p.sides(*pair)
        plant(p)
        put(p.r / "extra/one", "1")
        put(p.r / "extra2/one", "1")

        def meddle() -> None:
            put(p.r / "sub/l newer", "their work", T + 200)
            put(p.r / "only l.txt", "came")
            (p.l / "zdiff").unlink()
            put(p.r / "extra/two", "2")
            shutil.rmtree(p.r / "extra2")
        _, last = p.go("mirror_right", between=meddle)
        assert " changed 5 failed 0" in last and last.startswith("run 0 "), (pair, last)
        r = content(p.r)
        assert r["sub/l newer"] == b"their work" and r["only l.txt"] == b"came" and r["zdiff"] == b"123" and r["extra/two"] == b"2" and r["extra/one"] == b"1", r
        assert r["r_newer"] == b"old" and "sub/only%41r" not in r
        p.no_leftovers()
    W.say("[PASS] SY4. what changed after the comparison is left alone")


def test_trouble(p: Pair) -> None:
    for pair in PAIRS[:4]:
        p.sides(*pair)
        put(p.l / "shut/a", "a")
        put(p.r / "shut/a", "a")
        put(p.r / "shut/b", "b")
        (p.l / "shut").chmod(0)
        try:
            rows, last = p.go("mirror_right")
        finally:
            (p.l / "shut").chmod(0o755)
        assert os.getuid() == 0 or ([r[:3] for r in rows] == [("shut", "unread", "skip")] and (p.r / "shut/b").exists()), (pair, rows, last)
    data = os.urandom(150_000)
    for host, result in (("full", "run 0"), ("cuts", "run -121"), ("readonly", "run 0"), ("plain", "run 0")):
        p.sides("", host)
        put(p.l / "f", data, T + 9)
        put(p.r / "f", "old")
        put(p.r / "gone", "x")
        rows, last = p.go("right")
        assert last.startswith(result) and (host == "cuts" or " failed 1 " in last) and "sftp:" in last and (p.r / "f").read_bytes() == b"old", (host, last)
    p.sides("", "crawls")
    put(p.l / "f", data * 4)
    put(p.r / "old", "x")
    _, last = p.go("mirror_right", CANCEL_AT="1")
    assert last.startswith("run -125") and content(p.r) == {"old": b"x"}, last
    for a, b in (("l", "l"), ("l", "l/sub"), ("l/sub", "l"), ("l", "via")):
        p.sides("", "")
        (p.l / "sub").mkdir()
        os.symlink("l", p.here / "via")
        p.at = [str(p.here / a), str(p.here / b)]
        assert p.go("-")[1] == "compare -9999 ", (a, b)
        shutil.copytree(p.here / "l", p.there / "l", dirs_exist_ok=True)
        p.at = [f"sftp://ok/home/me/{x}" for x in (a, b.replace("via", "l/"))]
        assert p.go("-")[1] == "compare -9999 ", (a, b)
    p.at = [str(p.here / "l"), str(p.here / "nowhere")]
    assert p.go("mirror_left")[1] == "compare -2 "
    W.say("[PASS] SY5. trouble never looks like an empty folder")


def test_kill(p: Pair) -> None:
    data = os.urandom(400_000)
    for i in range(10):
        p.sides("", "" if i % 2 else "ok")
        for k in range(6):
            put(p.l / f"f{k}", data, T + 9)
            put(p.r / f"f{k}", "old")
        ps = subprocess.Popen([str(p.exe), *p.at, "size", "right"], env=p.env, stdout=subprocess.DEVNULL, start_new_session=True)
        time.sleep(0.01 + 0.03 * i)
        os.killpg(ps.pid, 9)
        ps.wait()
        time.sleep(0.05)
        assert all(x.read_bytes() in (b"old", data) for x in p.r.glob("f*")) and len(list(p.r.glob("f*"))) == 6
        p.go("right")
        assert all(x.read_bytes() == data for x in p.r.glob("f*")), i
    W.say("[PASS] SY6. a kill leaves whole files, the next run ends the work")


MUTANTS = [
    ("compare", "unread as empty", "why = unread(why), l.n = r.n = 0", "why = SFTP_OK, l.n = r.n = 0", test_trouble),
    ("compare", "time", "alike = apart <= SAME_TIME", "alike = apart <= SAME_TIME || apart", test_rows),
    ("compare", "bytes", "if (g.head.content) why", "if (g.head.content && a.size > UINT32_MAX) why", test_rows),
    ("compare", "own names", "else if (!sync_unfinished(name)) why", "else why", test_rows),
    ("run", "source seen", "SftpWhy why = as_seen(t->from, t->src, s, r->act == SYNC_DELETE);", "SftpWhy why = SFTP_OK;", test_meanwhile),
    ("run", "target seen", "if (!why) why = as_seen(t->to, t->dst, d, false);", "", test_meanwhile),
    ("run", "whole folder", "if (!whole) return SFTP_OK;", "if (!whole || was) return SFTP_OK;", test_meanwhile),
    ("run", "no trash", "if (t->from) return sftp_delete_tree", "return sftp_delete_tree", test_modes),
    ("plan", "both copies", "return r->kind == SYNC_LEFT || r->kind == SYNC_RIGHT;", "return true;", test_choice),
    ("plan", "kind", "if (r->kind == SYNC_KIND || r->kind == SYNC_UNREAD) return false;", "", test_choice),
]


def mutant(top: Path, i: int) -> bool:
    mod, name, old, new, test = MUTANTS[i]
    text = (H.ROOT / f"src/fs/sync_{mod}.c").read_text()
    assert old in text, f"mutation anchor vanished: {name}"
    d = top / f"m{i}"
    d.mkdir()
    (d / f"sync_{mod}.c").write_text(text.replace(old, new, 1))
    exe = build("x86_64", d / "exe", **{f"sync_{mod}": d / f"sync_{mod}.c"})
    (d / "t").mkdir()
    try:
        test(Pair(d / "t", exe))
    except (AssertionError, LookupError, subprocess.SubprocessError, OSError):
        return True
    return False


def test_mutants(top: Path) -> None:
    with ThreadPoolExecutor(6, "mut") as pool:
        lost = [MUTANTS[i][1] for i, ok in enumerate(pool.map(lambda i: mutant(top, i), range(len(MUTANTS)))) if not ok]
    assert not lost, f"mutants not noticed: {lost}"
    print(f"[PASS] SY7. {len(MUTANTS)}/{len(MUTANTS)} mutants are noticed")


TESTS = (test_rows, test_modes, test_choice, test_meanwhile, test_trouble, test_kill, test_mutants)


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="sy_") as d:
        top = Path(d).resolve()
        chosen = [t for t in TESTS if len(sys.argv) < 2 or t.__name__ in sys.argv[1:]]
        exe = build("x86_64", top / "exe")
        with ThreadPoolExecutor(6) as pool:
            jobs = []
            for t in chosen:
                (top / t.__name__).mkdir()
                if t is not test_mutants:
                    jobs.append(pool.submit(t, Pair(top / t.__name__, exe)))
            for j in jobs:
                j.result()
        if test_mutants in chosen:
            test_mutants(top / "test_mutants")
    print("ALL SYNC TESTS PASSED.")


if __name__ == "__main__":
    main()
