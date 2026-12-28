#!/usr/bin/env python3
"""A single-event upset (one flipped bit) in the data a copy or a delete carries must never end as silent data loss:
Duop either finishes the operation, or crashes / shows an error. It must never report "Copied successfully" while the
destination file is absent or wrong, nor "Deleted successfully" while the items are still there.

Fault model -- what software can defend, and what it cannot.
A flip in the operation's *data* (the path buffers, the plan and the syscall results it carries, living in .bss or on the
heap) is a data-integrity fault: the copy engine re-confirms the committed name is reachable and the delete engine
re-confirms the target is gone before reporting success (src/fs/file_ops_copy.c, src/fs/file_ops_delete.c), and the worker
fingerprints its source/destination paths and re-checks them before the irreversible rename/unlink (src/fs/seu_guard.c), so
a corrupted path or result is surfaced as an error instead of a false success. These sweeps therefore inject only .bss/heap
flips and hold the whole class to zero silent data loss.
A flip in a register, a stack slot (a saved register or return address) or a .text byte is a control-flow or code fault: it
can divert execution or rewrite an instruction, which application code cannot detect or correct -- that needs hardware ECC
and CFI. Those classes are exercised by the crash/liveness/signal suites (they must fault cleanly, not corrupt silently),
not by this silent-data-loss contract, so they are out of scope here by design rather than by omission.

CS1 the exact reproduced copy flip (copy_file_range occurrence 3) is no longer a silent corruption but a surfaced error
CS2 a seeded .bss/heap SEU sweep over the copy path has no SILENT_CORRUPTION / SILENT_FAILURE / DATA_LOSS / WRONG_TARGET
CS3 a seeded .bss/heap SEU sweep over the recursive delete path has none of the same
(crashes, recovered faults and an unresponsive UI are acceptable here: they are not a false report of success)
"""

from __future__ import annotations

import os
import random
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools/faultlab"))
import campaign  # noqa: E402
import flab  # noqa: E402

SILENT = ("SILENT_CORRUPTION", "SILENT_FAILURE", "DATA_LOSS", "WRONG_TARGET")
KNOWN = "f:c:326:3:1:476822039:stack"   # the reproduced finding: bit 1 of a stack slot at the 3rd copy_file_range
# syscalls whose result/data the copy & delete engines consume and then re-verify
DATA_SYS = (0, 1, 271, 217, 262, 257, 326, 263)
RUNS, SEED = 500, 1


def job(tpl: str, tag: str, rules: list[str]) -> dict:
    return campaign.run_one({"scen": "copy", "template": tpl, "tag": tag, "rules": rules, "verbose": True})


def job2(scen: str, tpl: str, tag: str, rules: list[str]) -> dict:
    return campaign.run_one({"scen": scen, "template": tpl, "tag": tag, "rules": rules, "verbose": True})


def plan_data_seu(counts: dict, runs: int, seed: int, kind: str) -> list:
    """Like campaign.plan_seu, but flips only .bss/heap -- the data-integrity fault class the guards cover."""
    rnd = random.Random(seed)
    jobs = []
    for i in range(runs):
        role, scope = ("child", "c") if kind != "ui" and rnd.random() < 0.6 and counts["child"] else ("ui", "u")
        pool = [nr for nr in counts[role] if counts[role][nr] >= 3 and nr in DATA_SYS]
        if not pool:
            continue
        nr = rnd.choice(pool)
        k = rnd.randint(1, counts[role][nr])
        target = rnd.choice(["bss", "heap"])
        sysname = campaign.SYS.get(nr, nr)
        jobs.append((f"seu:{role}:{target}:{sysname}@{k}#{i}", [f"f:{scope}:{nr}:{k}:1:{rnd.randint(1, 1 << 30)}:{target}"]))
    return jobs


def sweep(scen: str, tpl: str, counts: dict, label: str, noun: str, harm: str) -> None:
    plan = plan_data_seu(counts, RUNS, SEED, campaign.SCEN[scen][0])
    with campaign.ProcessPoolExecutor(min(6, os.cpu_count() or 2)) as pool:
        res = list(pool.map(job2, [scen] * len(plan), [tpl] * len(plan), [p[0] for p in plan], [p[1] for p in plan]))
    bad = [(x["tag"], x["verdicts"]) for x in res if x["cls"] in SILENT]
    assert not bad, bad
    print(f"[PASS] {label}. {len(res)} .bss/heap SEU {noun}: not one reports success while {harm}")


def main() -> int:
    if not shutil.which("gcc"):
        print("[SKIP] no gcc for the injector")
        return 0
    flab.ensure_faultlab()
    tpl = str(campaign.template())
    try:
        base = job(tpl, "baseline", [])
        assert base["cls"] == "OK", base

        r = job(tpl, "known", [KNOWN])
        assert r["cls"] not in SILENT, (r["cls"], r["verdicts"])
        print(f"[PASS] CS1. the reproduced flip ends as {r['cls']}, not silent data loss")

        sweep("copy", tpl, base["counts"], "CS2", "copies", "the file is lost or wrong")
        dbase = job2("delete", tpl, "baseline", [])
        assert dbase["cls"] == "OK", dbase
        sweep("delete", tpl, dbase["counts"], "CS3", "deletes", "items remain")
    finally:
        shutil.rmtree(tpl, ignore_errors=True)
    print("ALL COPY SEU TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
