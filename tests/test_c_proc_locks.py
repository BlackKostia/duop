#!/usr/bin/env python3
"""src/fs/proc_locks.c and proc_locks_job.c: which processes hold a file, seen on real processes.

PL1 every kind of use: read, write, both, a file lock, a private and a shared mapping (the descriptor closed), another name of the file, the current
    folder, a running program; a deleted file under the same name and a process with an odd name do not confuse it
PL2 a folder: files below it count, a neighbour with the same beginning of the name does not;  PL3 processes that cannot be looked into are counted
PL4 the scan in a process of its own finds the same and leaves no zombie; it can be stopped; a missing file is an error
PL5 SIGTERM reaches exactly the process of the scan: not one with another start time, not one that has ended;  PL6 qemu-aarch64;  PL7 mutants
"""

import os
import signal
import subprocess
import sys
import tempfile
from pathlib import Path

import c_harness as H

ROOT = H.ROOT
SRCS = {"PL": "src/fs/proc_locks.c", "PJ": "src/fs/proc_locks_job.c"}
CORE = ["src/core/memory.c", "src/core/mem_prims.c", "src/core/string.c"]
READ, WRITE, LOCK, MAP, EXE, CWD, ROOTDIR = (1 << i for i in range(7))
ESRCH, ENOENT = -3, -2

HOLDER = r"""
import ctypes, fcntl, mmap, os, signal, sys
how, path = sys.argv[1:3]
keep = []
if how == "read": keep = os.open(path, os.O_RDONLY)
if how == "write": keep = os.open(path, os.O_WRONLY)
if how == "both": keep = os.open(path, os.O_RDWR | os.O_APPEND)
if how == "lock": keep = os.open(path, os.O_RDONLY); fcntl.flock(keep, fcntl.LOCK_SH)
if how in ("private", "shared"):
    fd = os.open(path, os.O_RDWR)
    keep = mmap.mmap(fd, 4096, mmap.MAP_SHARED if how == "shared" else mmap.MAP_PRIVATE, mmap.PROT_READ | (mmap.PROT_WRITE if how == "shared" else 0))
    os.close(fd)
    for f in os.listdir("/proc/self/fd"):                              # mmap keeps a copy of the descriptor
        try:
            if int(f) > 2 and os.path.samefile(f"/proc/self/fd/{f}", path): os.close(int(f))
        except OSError: pass
if how == "cwd": os.chdir(path)
if how == "name": keep = os.open(path, os.O_RDONLY); ctypes.CDLL(None).prctl(15, b") R 1 (x\n", 0, 0, 0)
print("ready", flush=True)
signal.pause()
"""


class Holders:
    def __init__(self) -> None:
        self.p: dict[str, subprocess.Popen] = {}

    def add(self, name: str, *argv: str) -> int:
        p = subprocess.Popen(argv, stdout=subprocess.PIPE, cwd="/")
        self.p[name] = p
        assert p.stdout.readline() == b"ready\n"
        return p.pid

    def hold(self, name: str, how: str, path: Path) -> int:
        return self.add(name, sys.executable, "-c", HOLDER, how, str(path))

    def __enter__(self) -> "Holders":
        return self

    def __exit__(self, *_) -> None:
        for p in self.p.values():
            p.kill()
            p.wait()


def build(arch: str, t: Path, ovr: dict[str, str] | None = None) -> Path:
    t.mkdir(parents=True, exist_ok=True)
    return H.build(arch, t, ["tests/harness/proc_locks_cli.c", *[(ovr or {}).get(k, v) for k, v in SRCS.items()], "src/fs/proc_stray.c", *CORE],
                   cflags=["-I", str(ROOT / "tests/harness")])


def run(exe: Path, script: list[str], arch: str = "x86_64") -> list[str]:
    res = H.run(arch, exe, [], ("\n".join(script) + "\n").encode(), timeout=40)
    assert res.returncode == 0, (res.returncode, res.stderr[-300:])
    return res.stdout.decode().splitlines()


def holders(lines: list[str]) -> dict[int, tuple[int, str]]:
    return {int(ln.split()[1]): (int(ln.split()[2]), ln.split(" ", 3)[3]) for ln in lines if ln.startswith("P ")}


def scan(exe: Path, path: Path, arch: str = "x86_64", cmd: str = "S") -> dict[int, int]:
    return {k: v[0] for k, v in holders(run(exe, [f"{cmd} {path}"], arch)).items()}


def check_kinds(exe: Path, d: Path, arch: str = "x86_64") -> None:
    f, other = d / "file.dat", d / "other name"
    f.write_bytes(b"x" * 8192)
    os.link(f, other)
    prog = d / "prog"
    csrc = d / "prog.c"                                     # a standalone ELF that blocks on stdin (not /bin/cat:
    csrc.write_text("#include <unistd.h>\n"                 # a multi-call coreutils binary errors when run as 'prog')
                    "int main(void){char b[64];while(read(0,b,sizeof b)>0){}return 0;}\n")
    subprocess.run(["cc", "-O0", "-o", str(prog), str(csrc)], check=True)
    with Holders() as h:
        want = {h.hold("r", "read", f): READ, h.hold("w", "write", f): WRITE, h.hold("b", "both", other): READ | WRITE, h.hold("l", "lock", f): READ | LOCK,
                h.hold("p", "private", f): MAP, h.hold("s", "shared", other): MAP | WRITE, h.hold("n", "name", f): READ}
        got = holders(run(exe, [f"S {f}"], arch))
        assert {k: v[0] for k, v in got.items()} == want, (got, want)
        assert got[h.p["n"].pid][1] == ") R 1 (x\\x0a" and got[h.p["r"].pid][1].startswith("python"), got
        assert scan(exe, f, arch, "J") == want, "the job differs from the scan"
        os.unlink(f)
        f.write_bytes(b"new")
        assert scan(exe, f, arch) == {}, "a deleted file is taken for the new one of its name"
        run_ = subprocess.Popen([str(prog)], stdin=subprocess.PIPE, cwd="/")
        h.p["prog"] = run_
        cw = h.hold("c", "cwd", d)
        assert scan(exe, prog, arch) == {run_.pid: EXE}, scan(exe, prog, arch)
        assert scan(exe, d, arch) == {cw: CWD, run_.pid: EXE} | {k: v for k, v in want.items()}, scan(exe, d, arch)


def check_folder(exe: Path, d: Path, arch: str = "x86_64") -> None:
    for name in ("dir", "dir2"):
        (d / name / "sub").mkdir(parents=True)
        (d / name / "sub" / "f").write_bytes(b"x" * 4096)
    with Holders() as h:
        a, b, c = h.hold("a", "read", d / "dir/sub/f"), h.hold("b", "shared", d / "dir/sub/f"), h.hold("c", "cwd", d / "dir/sub")
        h.hold("x", "read", d / "dir2/sub/f")
        h.hold("y", "shared", d / "dir2/sub/f")
        h.hold("z", "cwd", d)
        assert scan(exe, d / "dir", arch) == {a: READ, b: MAP | WRITE, c: CWD}, scan(exe, d / "dir", arch)
        os.symlink("dir", d / "link")
        assert scan(exe, d / "link", arch) == scan(exe, d / "dir", arch), "a link to the folder"


def unseen() -> int:
    n = 0
    for p in filter(str.isdigit, os.listdir("/proc")):
        try:
            with open(f"/proc/{p}/stat") as f:
                rest = f.read().rsplit(")", 1)[1].split()
            if rest[0] != "Z" and not int(rest[6]) & 0x200000:
                os.listdir(f"/proc/{p}/fd")
        except PermissionError:
            n += 1
        except OSError:
            pass
    return n


def check_job(exe: Path, d: Path, arch: str = "x86_64") -> None:
    f = d / "job"
    f.write_bytes(b"x")
    before = unseen()
    out = run(exe, [f"S {f}", f"J {f}", f"X {f}", f"J {d}/none", f"S {d}/none", "W 100", f"J {f}", f"D {f}"], arch)
    seen = int(next(ln for ln in out if ln.startswith("E "))[2:])
    assert min(before, unseen()) - 3 <= seen <= max(before, unseen()) + 3, (before, seen)
    jobs = [ln for ln in out if ln.startswith("J ")]
    assert jobs[0].startswith("J state=2 n=0 hidden=") and jobs[1] == "J state=3 n=0 hidden=0" and jobs[2] == f"J state=3 n=0 hidden={ENOENT}", jobs
    assert jobs[4] == "J state=3 n=0 hidden=0", "a scan that does not answer"
    assert jobs[3].startswith("J state=2") and f"T r={ENOENT} dir=0" in out, out


def check_term(exe: Path, d: Path, arch: str = "x86_64") -> None:
    f = d / "term"
    f.write_bytes(b"x")
    with Holders() as h:
        a, b = h.hold("a", "read", f), h.hold("b", "read", f)
        assert run(exe, [f"k {a} {f}"], arch) == [f"K {ESRCH}"], "another process with the same PID"
        assert h.p["a"].poll() is None
        assert run(exe, [f"K {a} {f}"], arch) == ["K 0"]
        assert h.p["a"].wait(5) == -signal.SIGTERM and h.p["b"].poll() is None and scan(exe, f, arch) == {b: READ}


def everything(exe: Path, t: Path, arch: str = "x86_64") -> None:
    for i, check in enumerate((check_kinds, check_folder, check_job, check_term)):
        d = t / f"d{i}"
        d.mkdir()
        check(exe, d, arch)


MUTANTS = [
    ("PL", "inode only", " && st.dev == c->t->dev", " && st.dev != c->t->dev"),
    ("PL", "name decides", "return os_statat(dir, name, &st, 1) >= 0 && st.ino == c->t->ino", "return os_statat(dir, name, &st, 1) >= 0 && !str_cmp(c->link, c->t->path)"),
    ("PL", "neighbour folder", " && (path[c->plen] == '/' || c->plen == 1)", ""),
    ("PL", "first bracket", "*b = str_rchr(buf, ')')", "*b = str_chr(buf, ')')"),
    ("PL", "mode", "mode == 1 ? HOLD_WRITE", "mode == 9 ? HOLD_WRITE"),
    ("PL", "no lock", 'if (str_starts_with(s, "lock:"))', 'if (str_starts_with(s, "lack:"))'),
    ("PL", "shared mapping", "perm[4] == 's'", "perm[4] == 'x'"),
    ("PL", "device of a mapping", "bool hit = ino == c->t->ino && (same || ", "bool hit = ino == c->t->ino && ((same && 0) || "),
    ("PL", "kernel threads", " || (flags & PF_KTHREAD)", ""),
    ("PL", "start time", " && now.start == p->start", ""),
    ("PL", "hidden", "if (r < 0) hidden++;", "if (r < -99) hidden++;"),
    ("PJ", "stop does nothing", "if (j->state == HOLD_RUNNING) finish(j, HOLD_CUT);", "if (j->state == HOLD_DONE) finish(j, HOLD_CUT);"),
    ("PJ", "end is a result", "if (!p->pid) {", "if (p->pid < 0) {"),
    ("PJ", "no deadline", "if (os_clock_ms() < j->deadline) return news;", "if (os_clock_ms() < j->deadline + 99999) return news;"),
    ("PJ", "error lost", "j->hidden < 0 ? HOLD_CUT : HOLD_DONE", "HOLD_DONE"),
]


def test_mutants(t: Path) -> None:
    survivors: list[str] = []

    def job(i: int, key: str, name: str, old: str, new: str):
        def go() -> None:
            src = (ROOT / SRCS[key]).read_text()
            assert src.count(old) == 1, f"mutation anchor: {name}"
            d = t / f"m{i}"
            d.mkdir()
            (d / Path(SRCS[key]).name).write_text(src.replace(old, new))
            exe = build("x86_64", d, {key: str(d / Path(SRCS[key]).name)})
            try:
                everything(exe, d)
            except (AssertionError, ValueError, IndexError, KeyError, StopIteration, subprocess.TimeoutExpired):
                return
            survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {survivors}"
    print(f"[PASS] PL7. {len(MUTANTS)}/{len(MUTANTS)} mutants are noticed")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="duop_pl_") as w:
        t = Path(w).resolve()
        exe = build("x86_64", t / "x86")
        everything(exe, t)
        print("[PASS] PL1-PL5. every kind of use, folders, hidden processes, the background scan and SIGTERM")
        if H.available("aarch64"):
            (t / "arm").mkdir()
            everything(build("aarch64", t / "arm"), t / "arm", "aarch64")
            print("[PASS] PL6. the same under qemu-aarch64")
        else:
            print("[SKIP] PL6: aarch64 toolchain / qemu-user missing")
        test_mutants(t)
    print("ALL C PROC LOCKS TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
