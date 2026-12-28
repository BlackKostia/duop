#!/usr/bin/env python3
"""Running out of memory must never cost the user their data. When the allocator's own syscalls fail -- mmap
for a fresh arena, mremap growing a large object -- every mem_alloc/mem_realloc result is checked before use,
container state is mutated only after the growth succeeds, and the operation either finishes or reports an
error in words. A copy, move, delete or tree walk under memory pressure therefore leaves the filesystem
consistent: never a file truncated or wrong under its final name, never both source and destination of a move
lost, never a silent "done" over a half-finished job, and never a NULL-dereference crash of the UI or a worker.

This drives the faultlab injector's errno kind on the allocator syscalls (mmap=9, mremap=25). For each it injects
both a single transient failure (n=1) at every sampled occurrence and a *persistent* exhaustion (n=0: every
allocation from occurrence k onward fails, the realistic OOM once memory is truly gone), in the UI and in the
worker, and asserts the on-disk state stays consistent and nothing crashes.

OOM1 a same-fs copy under allocation failure: destination absent or byte-complete, no crash
OOM2 a cross-device copy (read/write path, most allocation-heavy), likewise
OOM3 a cross-device move never loses both source and destination
OOM4 a tree copy, and OOM5 a recursive delete, stay consistent under exhaustion
"""

from __future__ import annotations

import os
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools/faultlab"))
import campaign  # noqa: E402
import flab  # noqa: E402

# Silent-data-loss and hard-crash classes: an OOM may surface an error, but never these.
BAD = ("DATA_LOSS", "SILENT_CORRUPTION", "WRONG_TARGET", "PARTIAL_LEFT", "CRASH_UI", "WORKER_CRASH")
ALLOC_SYS = (9, 25)   # mmap (new arena / ro file map), mremap (large-object grow) -- the allocator's kernel calls
MAXK = 14


def one(scen: str, tpl: str, rules: list[str]) -> dict:
    return campaign.run_one({"scen": scen, "template": tpl, "tag": rules[0] if rules else "baseline",
                             "rules": rules, "verbose": True})


def plan_oom(counts: dict) -> list[list[str]]:
    """Transient (n=1) and persistent (n=0) ENOMEM at sampled occurrences of each allocator syscall, UI + worker."""
    enomem, jobs = campaign.E["ENOMEM"], []
    for role, scope in (("ui", "u"), ("child", "c")):
        for nr in ALLOC_SYS:
            cnt = counts[role].get(nr, 0)
            for k in campaign.sample_k(cnt, MAXK) if cnt else []:
                jobs.append([f"e:{scope}:{nr}:{k}:1:{enomem}:any"])   # one failed allocation here
                jobs.append([f"e:{scope}:{nr}:{k}:0:{enomem}:any"])   # memory stays gone from here on
    return jobs


def check(scen: str, tpl: str, label: str) -> None:
    base = one(scen, tpl, [])
    assert base["cls"] == "OK", (scen, base["cls"], base["verdicts"])
    plan = plan_oom(base["counts"])
    with campaign.ProcessPoolExecutor(min(6, os.cpu_count() or 2)) as pool:
        res = list(pool.map(one, [scen] * len(plan), [tpl] * len(plan), plan))
    bad = [(x["rules"], x["cls"], x["verdicts"]) for x in res if x["cls"] in BAD]
    assert not bad, bad
    print(f"[PASS] {label}. {len(res)} allocation-failure points in {scen}: consistent, no crash")


def main() -> int:
    if not shutil.which("gcc"):
        print("[SKIP] no gcc for the injector")
        return 0
    flab.ensure_faultlab()
    tpl = str(campaign.template())
    try:
        check("copy", tpl, "OOM1")
        check("copy_x", tpl, "OOM2")
        check("move_x", tpl, "OOM3")
        check("tree_x", tpl, "OOM4")
        check("delete", tpl, "OOM5")
    finally:
        shutil.rmtree(tpl, ignore_errors=True)
    print("ALL OOM SAFETY TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
