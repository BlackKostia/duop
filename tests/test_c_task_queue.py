#!/usr/bin/env python3
"""src/fs/task_queue.c: the jobs that wait while the background worker runs (docs: ROADMAP stage 1, TaskQueue instead of -EBUSY).

TQ1 first in, first out; every field and every name of a job comes back; a queued job is a copy (the caller reuses its buffer at once)
TQ2 at most TASK_QUEUE_MAX (64) jobs wait (-EBUSY beyond); an allocation failure is -ENOMEM and leaves the queue as it was;
    clear frees every copy; a job with a 4000-byte name survives intact; nothing leaks
    one from the middle can be taken too (it may run beside what runs), the others keep their order
TQ3 qemu-aarch64 gives the x86_64 output;  TQ4 mutation check
"""

import subprocess
import sys
from pathlib import Path

import c_harness as H

ROOT = H.ROOT
SRC = "src/fs/task_queue.c"
CORE = ["src/core/string.c", "src/core/utf8.c", "src/core/memory.c", "src/core/mem_prims.c"]
EBUSY, ENOMEM = -16, -12

SCRIPT = "\n".join([
    "N", "O",
    "P 1 1 /src/a /dst/a one two", "P 3 0 /src/b - gone", "P 6 2 /base /out/x.zip f1 f2 f3",
    "N", "O", "P 2 1 /src/c /dst/c moved", "O", "O", "O", "O", "N", "L",
    *[f"P 1 1 /s{i} /d{i} n{i}" for i in range(64)], "P 1 1 /s64 /d64 over", "N", "O", "P 1 1 /again /d again", "N",
    "C", "N", "L", "O",
    "F 1", "P 1 1 /oom /d x", "N", "L", "P 1 1 /after /d y", "N", "O", "L",
    "B 4000", "B 0", "L",
    *[f"P 1 1 /t{i} /d n" for i in range(5)], "T 2", "A", "T 3", "T 0", "A", "T 9", "P 1 1 /t5 /d n", "A", "C", "L",
]) + "\n"

WANT_HEAD = ["N 0", "O none", "P r=1", "P r=2", "P r=3", "N 3",
             "O op=1 count=2 join=1 src=/src/a dst=/dst/a names=one;two;", "P r=3",
             "O op=3 count=1 join=0 src=/src/b dst=- names=gone;",
             "O op=6 count=3 join=2 src=/base dst=/out/x.zip names=f1;f2;f3;",
             "O op=2 count=1 join=1 src=/src/c dst=/dst/c names=moved;", "O none", "N 0", "L live=0"]


def build(arch: str, t: Path, src: str = SRC) -> Path:
    t.mkdir(parents=True, exist_ok=True)
    path = src if Path(src).is_absolute() else str(ROOT / src)
    return H.build(arch, t, ["tests/harness/task_queue_cli.c", *CORE], cflags=["-I", str(ROOT / "tests/harness"), f'-DTQ_SRC="{path}"'])


def run(exe: Path, arch: str = "x86_64") -> list[str]:
    res = H.run(arch, exe, [], SCRIPT.encode(), timeout=60)
    assert res.returncode == 0, res.stderr[-300:]
    return res.stdout.decode().splitlines()


def check(out: list[str]) -> None:
    assert out[:len(WANT_HEAD)] == WANT_HEAD, [(a, b) for a, b in zip(out, WANT_HEAD) if a != b][:3]
    rest = out[len(WANT_HEAD):]
    assert rest[:64] == [f"P r={i + 1}" for i in range(64)], rest[:3]
    assert rest[64:69] == [f"P r={EBUSY}", "N 64", "O op=1 count=1 join=1 src=/s0 dst=/d0 names=n0;", "P r=64", "N 64"], rest[64:69]
    assert rest[69:73] == ["N 0", "L live=0", "O none", f"P r={ENOMEM}"], rest[69:73]
    assert rest[73:-14] == ["N 0", "L live=0", "P r=1", "N 1", "O op=1 count=1 join=1 src=/after dst=/d names=y;", "L live=0",
                         "B ok", "B ok", "L live=0"], rest[73:-14]
    took = [ln.split("src=")[1].split()[0] if ln.startswith("O op") else ln for ln in rest[-14:]]
    assert took == ["P r=1", "P r=2", "P r=3", "P r=4", "P r=5", "/t2", "A /t0 /t1 /t3 /t4", "/t4", "/t0", "A /t1 /t3", "O none", "P r=3",
                    "A /t1 /t3 /t5", "L live=0"], took


MUTANTS = [
    ("lifo", "uint32_t at = (g_head + g_count) % TASK_QUEUE_MAX;", "uint32_t at = g_head;"),
    ("no copy", "mem_copy(copy, job, size);", "mem_copy(copy, job, sizeof *job);"),
    ("no limit", "if (g_count >= TASK_QUEUE_MAX) return -EBUSY;", "if (g_count > TASK_QUEUE_MAX) return -EBUSY;"),
    ("oom counted", "if (!copy) return -ENOMEM;", "if (!copy) return (intptr_t)++g_count;"),
    ("pop keeps head", "g_head = (g_head + 1) % TASK_QUEUE_MAX;", ""),
    ("pop keeps count", "    g_count--;\n", "\n"),
    ("take keeps the order", "    for (; i; i--) *slot(i) = *slot(i - 1); ", "    *slot(i) = *slot(0); "),
    ("clear leaks", "        mem_free(j);\n", "        (void)j;\n"),
    ("clear keeps count", "    g_head = g_count = 0;", "    g_head = 0;"),
]


def test_mutants(t: Path, want: list[str]) -> None:
    src = (ROOT / SRC).read_text()
    survivors: list[str] = []

    def job(i: int, name: str, old: str, new: str):
        def go() -> None:
            assert old in src, f"mutation anchor vanished: {name}"
            p = t / f"m{i}" / "task_queue.c"
            p.parent.mkdir(parents=True)
            p.write_text(src.replace(old, new, 1))
            try:
                same = run(build("x86_64", t / f"mb{i}", str(p))) == want
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError):
                same = False
            if same:
                survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {survivors}"
    print(f"[PASS] TQ4. {len(MUTANTS)}/{len(MUTANTS)} mutants of task_queue.c are noticed")


def main() -> int:
    with H.workdir() as d:
        t = Path(d)
        out = run(build("x86_64", t / "x86"))
        check(out)
        print("[PASS] TQ1. first in, first out; every field and name comes back; a queued job is a copy of the caller's buffer")
        print("[PASS] TQ2. 64 jobs at most (-EBUSY beyond), -ENOMEM leaves the queue unchanged, clear frees every copy, a 4000-byte name intact, no leak")
        if H.available("aarch64"):
            assert run(build("aarch64", t / "a64"), "aarch64") == out, "qemu-aarch64 differs"
            print("[PASS] TQ3. qemu-aarch64 gives the x86_64 output")
        else:
            print("[SKIP] TQ3: aarch64 toolchain / qemu-user missing")
        test_mutants(t, out)
    print("ALL C TASK QUEUE TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
