#!/usr/bin/env python3
"""A SIGKILL (power loss) at any syscall boundary of a copy or a move must never leave the user worse off than before:
never a file truncated or wrong under its final name, never an entry changed outside the operation, and -- the space-grade
rule -- never both the source and the destination of a move lost at once. The worker commits a copied file to its real name
only once the bytes are durable, and during a move the source is unlinked only after the destination is complete, so a crash
at any point leaves either the untouched source, the finished destination, or a harmless temp file to clean up.

This drives the faultlab injector's crash kind (k:c:SYS:k:...): it SIGKILLs the worker at the entry of the k-th occurrence of
a write-path syscall, before that syscall runs. For every scenario it kills at *every* occurrence of every commit-critical
syscall (create, write, copy_file_range, fsync, ftruncate, renameat2, unlinkat, linkat) and asserts the on-disk state is
always consistent -- no DATA_LOSS, SILENT_CORRUPTION, WRONG_TARGET or a truncated file kept under its final name.

CC1 killing the worker at any boundary of a same-fs copy leaves the destination absent or byte-complete, never partial
CC2 ... of a cross-device copy (read/write/copy_file_range path), likewise
CC3 ... of a same-fs move (rename path) never loses both source and destination
CC4 ... of a cross-device move (copy-then-unlink path) never loses both source and destination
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

INCONSISTENT = ("DATA_LOSS", "SILENT_CORRUPTION", "WRONG_TARGET", "PARTIAL_LEFT")
WRITE_PATH = (257, 1, 326, 74, 77, 316, 263, 265)   # openat write copy_file_range fsync ftruncate renameat2 unlinkat linkat


def one(scen: str, tpl: str, rules: list[str]) -> dict:
    return campaign.run_one({"scen": scen, "template": tpl, "tag": rules[0] if rules else "baseline",
                             "rules": rules, "verbose": True})


def plan_kills(counts: dict) -> list[list[str]]:
    """One kill rule per occurrence of every write-path syscall the worker made."""
    ch = counts["child"]
    return [[f"k:c:{nr}:{k}:1:0:any"] for nr in WRITE_PATH for k in range(1, ch.get(nr, 0) + 1)]


def check(scen: str, tpl: str, label: str) -> None:
    base = one(scen, tpl, [])
    assert base["cls"] == "OK", (scen, base["cls"], base["verdicts"])
    plan = plan_kills(base["counts"])
    with campaign.ProcessPoolExecutor(min(6, os.cpu_count() or 2)) as pool:
        res = list(pool.map(one, [scen] * len(plan), [tpl] * len(plan), plan))
    bad = [(x["rules"], x["cls"], x["verdicts"]) for x in res if x["cls"] in INCONSISTENT]
    assert not bad, bad
    print(f"[PASS] {label}. {len(res)} crash points in {scen}: the disk is consistent at every one")


def main() -> int:
    if not shutil.which("gcc"):
        print("[SKIP] no gcc for the injector")
        return 0
    flab.ensure_faultlab()
    tpl = str(campaign.template())
    try:
        check("copy", tpl, "CC1")
        check("copy_x", tpl, "CC2")
        check("move", tpl, "CC3")
        check("move_x", tpl, "CC4")
    finally:
        shutil.rmtree(tpl, ignore_errors=True)
    print("ALL CRASH-CONSISTENCY TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
