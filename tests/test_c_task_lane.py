#!/usr/bin/env python3
"""src/fs/task_claim.c and task_lane.c: which jobs of the background worker may run at the same time, and the state of each.

TL1 jobs on this computer: one disk, two disks; a job that reads what another one takes away or writes; symbolic links on the way; targets not there yet
TL2 the disks: partitions of one disk are one, against a second reading of /sys, for every filesystem that is mounted here
TL3 jobs with a server: the host decides, whoever logs in and by which port; two servers into one folder only with other names
TL4 what never runs beside anything; one archive at a time
TL5 lanes: every value goes with its lane, and how many are active
TL6 qemu-aarch64 says the same;  TL7 mutants are noticed
"""

import os
import subprocess
import tempfile
from pathlib import Path

import c_harness as H

ROOT = H.ROOT
CORE = ["src/core/string_path.c", "src/core/string.c", "src/core/utf8.c", "src/core/memory.c", "src/core/syscall.c", "src/core/try_rt.c", "src/core/mem_prims.c"]
COPY, MOVE, DELETE, UNPACK, ARCTEST, PACK, ARCOPEN, TRASH, ARCEDIT, UNDO = range(1, 11)
AWAY = 16                                                             # TASK_OP_SFTP: the same with a server


def build(arch: str, t: Path, claim: Path | None = None, lane: Path | None = None) -> Path:
    t.mkdir(parents=True, exist_ok=True)
    return H.build(arch, t, ["tests/harness/task_lane_cli.c", *CORE], cflags=[
        "-I", str(ROOT / "tests/harness"), f'-DTL_CLAIM="{claim or ROOT / "src/fs/task_claim.c"}"', f'-DTL_LANE="{lane or ROOT / "src/fs/task_lane.c"}"'])


def run(exe: Path, lines: list[str], arch: str = "x86_64") -> list[str]:
    r = H.run(arch, exe, [], ("\n".join(lines) + "\n").encode(), timeout=60)
    assert r.returncode == 0, r.stderr[-300:]
    return r.stdout.decode().splitlines()


def local_pairs(a: str, b: str) -> list[tuple[str, str, int]]:
    """two jobs, and whether they clash; a and b lie on two disks"""
    return [
        (f"{COPY} 1 {a}/x {a}/y f", f"{COPY} 1 {b}/x {b}/y f", 0),
        (f"{COPY} 1 {a}/x {a}/y f", f"{COPY} 1 {a}/z {a}/w g", 1),
        (f"{COPY} 1 {a}/x {b}/y f", f"{COPY} 1 {b}/x {b}/w g", 1),
        (f"{DELETE} 0 {a}/x - f", f"{DELETE} 0 {b}/x - f", 0),
        (f"{COPY} 0 {a}/x {a}/not/there/yet f", f"{MOVE} 0 {b}/x {b}/not/there/yet f", 0),
        (f"{UNPACK} 1 {a}/x {a}/y m", f"{COPY} 1 {b}/x {b}/y f", 0),
        (f"{UNPACK} 1 {a}/x {a}/y m", f"{ARCTEST} 0 {b}/x - m", 1),
        (f"{ARCTEST} 0 {a}/x - m", f"{PACK} 0 {b}/x {b}/y m", 1),
    ]


def server_pairs(a: str) -> list[tuple[str, str, int]]:
    get, put, take, drop = AWAY + COPY, AWAY + COPY, AWAY + MOVE, AWAY + DELETE
    return [
        (f"{get} 1 sftp://one/d {a}/x f", f"{get} 1 sftp://two/d {a}/y f", 0),
        (f"{get} 1 sftp://one/d {a}/x f", f"{get} 1 sftp://two/d {a}/x f", 1),
        (f"{get} 1 sftp://one/d {a}/x f", f"{get} 1 sftp://two/d {a}/x F", 1),
        (f"{get} 1 sftp://one/d {a}/x f", f"{get} 1 sftp://two/d {a}/x g", 0),
        (f"{get} 1 sftp://one/d {a}/x %66", f"{get} 1 sftp://two/d {a}/x g", 1),
        (f"{get} 0 sftp://one/d {a}/x f", f"{get} 1 sftp://two/d {a}/x g", 1),
        (f"{get} 1 sftp://one/d {a}/x f", f"{get} 1 sftp://two/d {a}/x/y g", 1),
        (f"{get} 1 sftp://me@one:2200/d {a}/x f", f"{get} 1 sftp://you@ONE/e {a}/y g", 1),
        (f"{get} 1 sftp://one/d {a}/x f", f"{get} 1 smb://one/d {a}/y g", 0),
        (f"{put} 1 {a}/x sftp://one/d f", f"{put} 1 {a}/x sftp://two/d f", 0),
        (f"{put} 1 {a}/x sftp://one/d f", f"{take} 1 {a}/x sftp://two/d f", 1),
        (f"{put} 1 {a}/x sftp://one/d f", f"{DELETE} 0 {a}/x - f", 1),
        (f"{put} 1 {a}/x sftp://one/d f", f"{DELETE} 0 {a}/x - g", 0),
        (f"{put} 1 {a}/x sftp://one/d f g", f"{DELETE} 0 {a} - x", 1),
        (f"{put} 1 {a}/x sftp://one/d f", f"{COPY} 1 {a}/y {a}/z f", 0),
        (f"{put} 1 {a}/x sftp://one/d f g", f"{COPY} 1 {a}/y {a}/x h", 1),
        (f"{put} 1 {a}/link sftp://one/d f g", f"{DELETE} 0 {a} - x", 1),
        (f"{put} 1 {a}/xy sftp://one/d f g", f"{DELETE} 0 {a} - x", 0),
        (f"{drop} 0 sftp://one/d - f", f"{COPY} 1 {a}/y {a}/z f", 0),
        (f"{drop} 0 sftp://one/d - f", f"{AWAY + 4} 0 sftp://two/new - f", 0),
        (f"{drop} 0 sftp://one/d - f", f"{AWAY + 4} 0 sftp://one/new - f", 1),
        (f"{AWAY + COPY} 1 sftp://one/d sftp://two/d f", f"{drop} 0 sftp://two/d - f", 1),
        (f"{get} 1 docker://box/d {a}/x f", f"{get} 1 docker://cat/d {a}/y f", 0),
    ]


def ask(exe: Path, pairs: list[tuple[str, str, int]], arch: str = "x86_64") -> None:
    out = run(exe, [ln for x, y, _ in pairs for ln in (f"J 0 {x}", f"J 1 {y}", "X 0 1")], arch)
    for i, (x, y, want) in enumerate(pairs):
        assert out[3 * i + 2] == f"X {want}", (x, y, want, out[3 * i:3 * i + 3])


def make(top: str) -> None:
    for d in ("x", "y", "z", "w", "xy"):
        os.makedirs(f"{top}/{d}")
    os.symlink("x", f"{top}/link")


def exclusive_pairs(a: str, b: str) -> list[tuple[str, str, int]]:
    return [(f"{op} 0 {a}/x {a}/y f", f"{COPY} 1 {b}/x {b}/y f", 1) for op in (ARCOPEN, TRASH, ARCEDIT, UNDO, *range(AWAY + 8, AWAY + 12))]


def disk_of(dev: int) -> str:
    """a second reading of /sys: the name of the disk that a device number lies on, through volumes"""
    at = f"/sys/dev/block/{os.major(dev)}:{os.minor(dev)}"
    if not os.path.exists(at):
        return f"none {dev}"
    here = os.path.realpath(at)
    while True:
        if os.path.exists(f"{here}/partition"):
            here = os.path.dirname(here)
        below = [n for n in os.listdir(f"{here}/slaves") if n[0] != "."] if os.path.isdir(f"{here}/slaves") else []
        if len(below) > 1:
            return ""                                                 # the first of several: no order to compare with
        if not below:
            return os.path.basename(here)
        here = os.path.realpath(f"/sys/class/block/{below[0]}")


def test_disks(exe: Path) -> None:
    seen = {}
    for line in Path("/proc/self/mounts").read_text().splitlines():
        _, where, kind = line.split()[:3]
        if "\\" in where or kind in ("btrfs", "overlay", "autofs") or kind.startswith("fuse.") or not os.path.isdir(where) or not os.access(where, os.X_OK):
            continue
        disk = disk_of(os.stat(where).st_dev)
        if disk:
            seen[where] = disk
    spots = sorted(seen)[:40]
    pairs = [(p, q) for i, p in enumerate(spots) for q in spots[i:]]
    out = run(exe, [ln for p, q in pairs for ln in (f"J 0 {DELETE} 0 {p} - no such", f"J 1 {DELETE} 0 {q} - no such", "K 0 1")])
    for i, (p, q) in enumerate(pairs):
        assert out[3 * i + 2] == f"K {int(seen[p] == seen[q])}", (p, q, seen[p], seen[q], out[3 * i:3 * i + 3])
    print(f"[PASS] TL2. the disks of {len(spots)} mounted filesystems, as /sys has them")


LANES = ["D", "V 1", "D", "G 2", "D", "V 3", "D", "G 1", "G 0", "D", "V 0", "D", "G 2", "D", "G 2", "D"]


def lanes(exe: Path, arch: str = "x86_64") -> None:
    def state(n: int) -> str:
        return " ".join(map(str, [n, *(n * 10 + k if n or k != 5 else 0 for k in range(1, 9))]))
    want = [f"D 0 1/0: {' '.join('0' * 9)}", f"D 0 1/1: {state(1)}", f"D 2 2/1: {' '.join('0' * 9)}", f"D 2 2/2: {state(3)}",
            f"D 0 1/2: {state(1)}", f"D 0 1/1: {state(0)}", f"D 2 1/1: {state(3)}", f"D 2 1/1: {state(3)}"]
    out = run(exe, LANES, arch)
    assert out == want, [(x, y) for x, y in zip(out, want) if x != y]


CLAIM_MUTANTS = [
    ("host with its port", "    if (stop > host && text[stop - 1] == ':') end = stop - 1;\n", ""),
    ("host with the user", "        if (text[end] == '@') host = end + 1;", "        {}"),
    ("no scheme", "hash(text, scheme, 2)", "2"),
    ("case of names", "*s >= 'A' && *s <= 'Z' ? *s + 32 : *s", "*s"),
    ("encoded names", "if (s[k] == '%' ||", "if ("),
    ("names not looked at", "        if (a->name[i] & b->name[i]) return true;", "        {}"),
    ("one lies in the other", "    if (!*a) return !*b || *b == '/' || a[-1] == '/';", "    if (!*a) return !*b;"),
    ("a longer name", "    if (!*a) return !*b || *b == '/' || a[-1] == '/';", "    if (!*a) return true;"),
    ("who takes", "    if ((a->takes || b->takes) && overlap(a->src, b->src)) return true;\n", ""),
    ("read and written", "    if (overlap(a->dst, b->src) || overlap(a->src, b->dst)) return true;\n", ""),
    ("links", "intptr_t got = os_readlinkat(AT_FDCWD, link, out, PATH_MAX - 1);", "intptr_t got = (intptr_t)str_copy(out, part, PATH_MAX);"),
    ("the entry", "    if (job->count != 1 || c->all) return;", "    return;"),
    ("two archives", "(a->archive && b->archive)", "false"),
    ("no disk", "    else if (disk) add_disk(c, st.dev,", "    else if (disk && c->all) add_disk(c, st.dev,"),
]
LANE_MUTANTS = [
    ("not saved", "g_task_pause_at, g_task_cancel_at, g_task_pid, g_task_paused, g_task_wake_fd, g_task_op};", "g_task_pause_at, g_task_cancel_at, g_task_pid, g_task_paused, g_task_wake_fd, 0};"),
    ("place", "for (int i = 0; i < g_at; i++)", "for (int i = 0; i <= g_at; i++)"),
]


def test_mutants(t: Path, a: str, b: str) -> None:
    left: list[str] = []

    def job(i: int, which: str, name: str, old: str, new: str):
        def go() -> None:
            src = (ROOT / f"src/fs/{which}.c").read_text()
            assert old in src, f"mutation anchor vanished: {name}"
            p = t / f"m{i}" / f"{which}.c"
            p.parent.mkdir(parents=True)
            p.write_text(src.replace(old, new, 1))
            try:
                exe = build("x86_64", t / f"b{i}", **{which.removeprefix("task_"): p})
                ask(exe, local_pairs(a, b) + server_pairs(a) + exclusive_pairs(a, b))
                lanes(exe)
            except AssertionError:
                return
            left.append(name)
        return go

    todo = [("task_claim", *m) for m in CLAIM_MUTANTS] + [("task_lane", *m) for m in LANE_MUTANTS]
    H.parallel([job(i, *m) for i, m in enumerate(todo)])
    assert not left, f"mutants not noticed: {left}"
    print(f"[PASS] TL7. {len(todo)} mutants are noticed")


def main() -> None:
    with H.workdir() as d, tempfile.TemporaryDirectory(prefix="tl_", dir="/tmp") as a, tempfile.TemporaryDirectory(prefix="tl_", dir="/dev/shm") as b:
        make(a)
        make(b)
        exe = build("x86_64", Path(d) / "x86")
        two = os.stat(a).st_dev != os.stat(b).st_dev
        if two:
            ask(exe, local_pairs(a, b))
            print("[PASS] TL1. one disk, two disks, targets that are not there yet")
        else:
            print("[SKIP] TL1. /tmp and /dev/shm are one filesystem here")
        test_disks(exe)
        ask(exe, server_pairs(a))
        print("[PASS] TL3. hosts, and what two jobs would do to one folder of this computer")
        ask(exe, exclusive_pairs(a, b))
        print("[PASS] TL4. what runs alone")
        lanes(exe)
        print("[PASS] TL5. the state goes with its lane")
        arm = build("aarch64", Path(d) / "arm")
        ask(arm, server_pairs(a) + exclusive_pairs(a, b) + (local_pairs(a, b) if two else []), "aarch64")
        lanes(arm, "aarch64")
        print("[PASS] TL6. aarch64 says the same")
        if two:
            test_mutants(Path(d), a, b)
    print("ALL TASK LANE TESTS PASSED.")


if __name__ == "__main__":
    main()
