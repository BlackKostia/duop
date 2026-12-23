#!/usr/bin/env python3
"""src/ui/viewer_follow.c on real files and real inotify, with the clock of the script.

VF1 appended text: only the new part is counted, a refresh at most every 100 ms (the descriptor leaves the wait meanwhile), the shortened timeout
VF2 cut, cut and rewritten longer than before, renamed away, removed, a new file under the name; a paused view keeps its place and its file
VF3 refusals (a text that was read, a missing folder, a folder) leave no descriptor; stop closes it; the badges
VF4 qemu-aarch64 gives the x86_64 output;  VF5 mutation check
"""

import os
import shutil
import subprocess
import sys
from pathlib import Path

import c_harness as H

ROOT = H.ROOT
SRC = "src/ui/viewer_follow.c"
CORE = ["src/core/string.c", "src/core/string_path.c", "src/core/utf8.c", "src/core/memory.c", "src/core/mem_prims.c", "build/i18n_en.c"]

# (script line, what it prints) - @ is the folder of the run
STEPS = [
    # VF1
    ("N @/log", "S len=8 total=-1 top=0/0 redraw=0 data=two"),
    ("W -1", "W -1"),
    ("T", "S len=8 total=-1 top=0/0 redraw=0 data=two"),
    ("K", "end aux4+ S len=8 total=2 top=1/7 redraw=1 data=two"),
    ("G", "G accent 70,1=[:1 71,1=FOLLOW:6 77,1=]:1 "),
    ("W -1", "W 100"), ("W 30", "W 30"), ("J 40", None), ("W 90", "W 60"), ("J 70", None), ("W 90", "W 0"),
    ("T", "aux4+ end S len=8 total=2 top=1/7 redraw=1 data=two"),
    ("J 200", None),
    ("T", "S len=8 total=2 top=1/7 redraw=0 data=two"), ("W -1", "W -1"),
    ("A @/log three", None),
    ("T", "aux4+ end S len=14 total=3 top=2/13 redraw=1 data=three"),
    ("A @/log four_", None),
    ("T", "aux4- S len=14 total=3 top=2/13 redraw=0 data=three"), ("W -1", "W 100"),
    ("J 99", None), ("T", "aux4- S len=14 total=3 top=2/13 redraw=0 data=three"),
    ("J 1", None), ("T", "aux4+ end S len=18 total=4 top=3/17 redraw=1 data=four"),
    ("J 200", None), ("T", "S len=18 total=4 top=3/17 redraw=0 data=four"),
    ("A @/log +", None), ("T", "aux4+ end S len=20 total=4 top=3/19 redraw=1 data=four+"),
    # VF2
    ("J 200", None), ("U @/log 4", None), ("T", "aux4+ end S len=4 total=1 top=0/3 redraw=1 data=one"),
    ("J 200", None), ("U @/log 0", None), ("T", "aux4+ end S len=0 total=0 top=0/0 redraw=1 data="),
    ("A @/log a", None), ("J 200", None), ("T", "aux4+ end S len=2 total=1 top=0/1 redraw=1 data=a"),
    ("J 200", None), ("U @/log 0", None), ("A @/log bbb", None), ("A @/log c", None), ("A @/log d", None),
    ("T", "aux4+ end S len=8 total=3 top=2/7 redraw=1 data=d"),
    ("O 2", None), ("P", "S len=8 total=3 top=2/2 redraw=0 data=d"),
    ("G", "G warn 70,1=[:1 71,1=PAUSED:6 77,1=]:1 "),
    ("A @/log e", None), ("J 200", None), ("T", "aux4+ S len=10 total=4 top=2/2 redraw=1 data=e"),
    ("U @/log 2", None), ("J 200", None), ("T", "aux4+ S len=2 total=1 top=0/0 redraw=1 data=bb"),
    ("M @/log @/log.1", None), ("J 200", None), ("T", "aux4+ S len=2 total=1 top=0/0 redraw=1 data=bb"),
    ("A @/log new", None), ("J 200", None), ("T", "aux4+ S len=2 total=1 top=0/0 redraw=1 data=bb"),
    ("E", "S len=2 total=1 top=0/0 redraw=0 data=bb"),
    ("J 200", None), ("T", "aux4+ end S len=4 total=1 top=0/3 redraw=1 data=new"),
    ("J 200", None), ("T", "aux4+ end S len=4 total=1 top=0/3 redraw=1 data=new"),     # the look after the watch was set
    ("A @/log.1 old", None), ("J 200", None), ("T", "S len=4 total=1 top=0/3 redraw=0 data=new"),
    ("D @/log", None), ("T", "aux4+ S len=4 total=1 top=0/3 redraw=1 data=new"),
    ("G", "G warn 69,1=[:1 70,1=WAITING:7 77,1=]:1 "),
    ("A @/tmp moved", None), ("J 200", None), ("T", "aux4+ S len=4 total=1 top=0/3 redraw=1 data=new"),
    ("M @/tmp @/log", None), ("J 200", None), ("T", "aux4+ end S len=6 total=1 top=0/5 redraw=1 data=moved"),
    ("G", "G accent 70,1=[:1 71,1=FOLLOW:6 77,1=]:1 "),
    ("K", "aux4- S len=6 total=1 top=0/5 redraw=1 data=moved"), ("C", "C -9"), ("G", "G "),
    ("T", "S len=6 total=1 top=0/5 redraw=0 data=moved"),
    # a symlink into another folder: rotation there
    ("N @/link", "S len=2 total=-1 top=0/0 redraw=0 data=x"),
    ("K", "end aux4+ S len=2 total=1 top=0/1 redraw=1 data=x"), ("J 200", None), ("T", "aux4+ end S len=2 total=1 top=0/1 redraw=1 data=x"),
    ("J 200", None), ("M @/far/real @/far/real.1", None), ("T", "aux4+ S len=2 total=1 top=0/1 redraw=1 data=x"),
    ("J 200", None), ("A @/far/real y", None), ("T", "aux4+ end S len=2 total=1 top=0/1 redraw=1 data=y"),
    ("J 200", None), ("T", None), ("J 200", None), ("M @/link2 @/link", None), ("T", "aux4+ end S len=2 total=1 top=0/1 redraw=1 data=z"),   # another link
    ("X", "aux4- S len=2 total=1 top=0/1 redraw=0 data=z"), ("C", "C -9"),
    # VF3
    ("R @/log", "S len=5 total=-1 top=0/0 redraw=0 data=text"), ("K", "S len=5 total=-1 top=0/0 redraw=1 data=text"),
    ("G", "G warn 41,1=[:1 42,1=Only a regular file can be followed:35 77,1=]:1 "), ("W -1", "W -1"),
    ("X", "S len=5 total=-1 top=0/0 redraw=0 data=text"), ("G", "G "),
    ("N @/none/x", "S len=0 total=-1 top=0/0 redraw=0 data="), ("K", "aux4- S len=0 total=-1 top=0/0 redraw=1 data="), ("C", "C -9"),
    ("G", "G warn 74,1=[:1 75,1=E2:2 77,1=]:1 "),
    ("N @/far", None), ("K", None), ("C", "C -9"), ("G", "G warn 41,1=[:1 42,1=Only a regular file can be followed:35 77,1=]:1 "),
    ("X", None), ("A @/empty _", None), ("N @/empty", "S len=0 total=-1 top=0/0 redraw=0 data="),
    ("K", "end aux4+ S len=0 total=0 top=0/0 redraw=1 data="), ("A @/empty first", None), ("J 200", None),
    ("T", "aux4+ end S len=6 total=1 top=0/5 redraw=1 data=first"),
]


def build(arch: str, t: Path, src: Path | None = None) -> Path:
    t.mkdir(parents=True, exist_ok=True)
    return H.build(arch, t, ["tests/harness/viewer_follow_cli.c", *CORE],
                   cflags=["-I", str(ROOT / "tests/harness"), "-I", str(ROOT / "build"), f'-DVF_SRC="{src or ROOT / SRC}"'])


def run(exe: Path, t: Path, arch: str = "x86_64") -> str:
    d = t / "run"
    shutil.rmtree(d, ignore_errors=True)
    (d / "far").mkdir(parents=True)
    (d / "log").write_text("one\ntwo\n")
    (d / "far/real").write_text("x\n")
    (d / "far/other").write_text("z\n")
    os.symlink("far/real", d / "link")
    os.symlink("far/other", d / "link2")
    res = H.run(arch, exe, [], ("\n".join(s for s, _ in STEPS) + "\n").replace("@", str(d)).encode(), timeout=30)
    assert res.returncode == 0, (res.returncode, res.stderr[-300:])
    return res.stdout.decode()


def check(out: str) -> None:
    lines = iter(out.splitlines())
    for step, want in STEPS:
        if step[0] in "JOAUMD":
            continue
        got = next(lines)
        assert want is None or got == want, (step, got, want)


MUTANTS = [
    ("no gap", ">= FOLLOW_GAP_MS;", ">= 0;"),
    ("fd stays in the wait", "due ? g.fd : -1", "g.fd"),
    ("timeout kept", "if (!g.on || !g.dirty) return timeout_ms;", "return timeout_ms;"),
    ("timeout negative", "if (left < 0) left = 0;", ""),
    ("longer timeout", "timeout_ms >= 0 && timeout_ms < left", "timeout_ms < left"),
    ("tail not compared", "!= g.tail[i]) return false;", "!= g.tail[i] && 0) return false;"),
    ("cut is growth", "if (len < old || g.tail_len > old) return false;", "if ((len & 0) || g.tail_len > old) return false;"),
    ("lines counted twice", "uint64_t from = more ? v->data_len : 0;", "uint64_t from = 0;"),
    ("unfinished line", "g.lines + (len && p[len - 1] != '\\n')", "g.lines"),
    ("top kept", "if (!more) v->top_off = v->top_line = 0;", ""),
    ("paused takes the new file", "if (g.paused && !same) return 0;", ""),
    ("paused goes to the end", "if (!g.paused) viewer_end(v);", "viewer_end(v);"),
    ("resume does not look", "    g.dirty = true;                                                    /* another", "    /* another"),
    ("no second look", "        g.dirty = true;                                                /* written", "        /* written"),
    ("old file watched", "if (g.wd >= 0) (void)os_watch_rm(g.fd, g.wd);", ""),
    ("no folder watch", "int r = os_watch_add(g.fd, b, DIR_MASK);", "int r = 0;"),
    ("no folder of the target", "(void)os_watch_add(g.fd, b, DIR_MASK); ", ""),
    ("gone unnoticed", "g.gone = r != 0;", "g.gone = false;"),
    ("unlink unnoticed", "PAL_IN_MODIFY | PAL_IN_ATTRIB", "PAL_IN_MODIFY"),
    ("read text followed", "if (v->data_len && !v->map_len) return NOT_A_FILE;", ""),
    ("fd leaks", "        (void)os_close(g.fd);\n", ""),
    ("no redraw", "->need_redraw = 1;\n    intptr_t fd", "->need_redraw |= 0;\n    intptr_t fd"),
]


def test_mutants(t: Path) -> None:
    src, survivors = (ROOT / SRC).read_text(), []

    def job(i: int, name: str, old: str, new: str):
        def go() -> None:
            assert src.count(old) == 1, f"mutation anchor: {name}"
            p = t / f"m{i}.c"
            p.write_text(src.replace(old, new))
            try:
                exe = build("x86_64", t / f"b{i}", p)
            except subprocess.CalledProcessError as e:
                raise AssertionError(f"mutant does not build: {name}: {(e.stderr or b'').decode()[-300:]}") from e
            try:
                check(run(exe, t / f"b{i}"))
            except (AssertionError, StopIteration, subprocess.TimeoutExpired):
                return
            survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {survivors}"
    print(f"[PASS] VF5. {len(MUTANTS)}/{len(MUTANTS)} mutants are noticed")


def main() -> int:
    with H.workdir() as d:
        t = Path(d).resolve()
        out = run(build("x86_64", t / "x86"), t / "x86")
        check(out)
        print("[PASS] VF1. appended text is counted once, refreshed at most every 100 ms, with the timeout to match")
        print("[PASS] VF2. cut, rewritten, renamed, removed and replaced files; a paused view keeps its place and file; a symlink")
        print("[PASS] VF3. refusals and stop leave no descriptor; the badges")
        if H.available("aarch64"):
            assert run(build("aarch64", t / "a64"), t / "a64", "aarch64") == out, "qemu-aarch64 differs"
            print("[PASS] VF4. qemu-aarch64 gives the x86_64 output")
        else:
            print("[SKIP] VF4: aarch64 toolchain / qemu-user missing")
        test_mutants(t)
    print("ALL C VIEWER FOLLOW TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
