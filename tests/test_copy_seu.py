#!/usr/bin/env python3
"""A single-event upset (one flipped bit of a register or stack slot) during a copy or a delete must never end as silent data
loss: Duop either finishes the operation, or crashes / shows an error. It must never report "Copied successfully" while the
destination file is absent or wrong, nor "Deleted successfully" while the items are still there.

Regression for two findings of the SEU campaign (tools/faultlab):
 - a bit flipped in `made` around the last copy_file_range of a large file left the data under its hidden temp name
   (.duop-ovw.*), skipped the rename to the real name, and still reported success -> SILENT_CORRUPTION, destination missing;
 - a bit flipped in a getdents64 result during a recursive delete made the engine believe the tree was empty and report
   success while the files were still present -> SILENT_CORRUPTION.
The copy engine now confirms the committed name is reachable, and the delete engine confirms the target is gone, before
reporting success (src/fs/file_ops_copy.c, src/fs/file_ops_delete.c), so the same flips are surfaced as errors instead.

CS1 the exact reproduced copy flip (copy_file_range occurrence 3, stack) is no longer a silent corruption
CS2 a seeded SEU sweep over the copy path has no SILENT_CORRUPTION and no SILENT_FAILURE (crashes and recovered faults are fine)
CS3 a seeded SEU sweep over the recursive delete path has no SILENT_CORRUPTION and no SILENT_FAILURE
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

SILENT = ("SILENT_CORRUPTION", "SILENT_FAILURE", "DATA_LOSS", "WRONG_TARGET")
KNOWN = "f:c:326:3:1:476822039:stack"   # the reproduced finding: bit 1 of a stack slot at the 3rd copy_file_range
RUNS, SEED = 500, 1


def job(tpl: str, tag: str, rules: list[str]) -> dict:
    return campaign.run_one({"scen": "copy", "template": tpl, "tag": tag, "rules": rules, "verbose": True})


def job2(scen: str, tpl: str, tag: str, rules: list[str]) -> dict:
    return campaign.run_one({"scen": scen, "template": tpl, "tag": tag, "rules": rules, "verbose": True})


def sweep(scen: str, tpl: str, counts: dict, label: str, noun: str, harm: str) -> None:
    plan = campaign.plan_seu(counts, RUNS, SEED, campaign.SCEN[scen][0])
    with campaign.ProcessPoolExecutor(min(6, os.cpu_count() or 2)) as pool:
        res = list(pool.map(job2, [scen] * len(plan), [tpl] * len(plan), [p[0] for p in plan], [p[1] for p in plan]))
    bad = [(x["tag"], x["verdicts"]) for x in res if x["cls"] in SILENT]
    assert not bad, bad
    print(f"[PASS] {label}. {len(res)} SEU {noun}: not one reports success while {harm}")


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
