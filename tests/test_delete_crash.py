#!/usr/bin/env python3
"""A SIGKILL (power loss) during a delete or a move to the trash must never cost the user data.

Trash is a move, so it carries the move's space-grade rule -- never lose the item. On the same filesystem the
item is renamed into Trash/files atomically (its .trashinfo is written first, a stray one is harmless), so a
crash leaves it either at its source or in the trash, never gone. Across filesystems the worker copies the item
into the trash and fsyncs it before removing the source, so a crash leaves the source, or a complete trash copy,
or both -- never neither. A permanent delete only removes; a crash may leave some entries, but must never touch
anything outside the selection or report success over a half-done job.

This drives the faultlab crash kind (k): it SIGKILLs the process at the entry of every write-path syscall of the
operation and checks the on-disk result at each boundary.

TR1 same-fs trash: the file is byte-exact at its source or in Trash/files at every boundary, never lost
TR2 cross-fs trash: likewise, with the copy made durable before the source is removed
DEL permanent delete under crash: nothing outside the target changes, no silent success over a partial delete
"""

from __future__ import annotations

import os
import shutil
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools/faultlab"))
import campaign  # noqa: E402
import flab  # noqa: E402

K_DEL = b"\x1b[3~"
BYTES = b"doomed-contents-" * 400
UI_PATH = (257, 1, 3, 74, 264, 316, 263)          # same-fs trash: info write + atomic rename, in the UI
CHILD_PATH = (257, 1, 326, 74, 263)               # cross-fs trash: copy_file_range + fsync, then unlink source, in the worker
INCONSISTENT = ("DATA_LOSS", "SILENT_CORRUPTION", "WRONG_TARGET", "PARTIAL_LEFT")
MAXK = 12


def _trash_fixture(xfs: bool) -> tuple:
    base = Path(tempfile.mkdtemp(prefix="trcrash.", dir="/dev/shm"))
    left, right = base / "L", base / "R"
    left.mkdir()
    right.mkdir()
    home = Path(tempfile.mkdtemp(prefix="trcrash.home.", dir="/tmp")) if xfs else base / "home"
    if not xfs:
        home.mkdir()
    (left / "aaa.bin").write_bytes(BYTES)         # first entry after ".."
    (left / "keep.txt").write_text("k\n")
    (right / "keep.txt").write_text("r\n")
    return base, left, right, home


def trash_run(xfs: bool, rule: str) -> dict:
    """Trash aaa.bin, optionally crashing, then classify where the file's bytes survived."""
    base, left, right, home = _trash_fixture(xfs)
    rep = base / "rep.txt"
    argv = [flab.FAULTLAB, "-o", str(rep)] + (["-r", rule] if rule else [])
    argv += ["--", flab.DUOP, str(left), str(right)]
    s = flab.Session(argv, str(left), {"HOME": str(home)})
    try:
        s.wait_for(lambda: s.on_screen("aaa.bin"), 3.0)
        s.send(flab.K_DOWN, 0.1)                  # cursor onto aaa.bin
        s.send(K_DEL, 0.4)                        # move it to the trash
        s.drain(0.4)
        s.send(flab.K_F10, 0.15)
        s.wait_exit(2.0)
        s.drain(0.1)
        src, tf = left / "aaa.bin", home / ".local/share/Trash/files/aaa.bin"
        ok_src = src.exists() and src.read_bytes() == BYTES
        ok_trash = tf.exists() and tf.read_bytes() == BYTES
        state = "lost" if not (ok_src or ok_trash) else "trash" if ok_trash else "src"
        counts = flab.parse_report(rep)["counts"] if rule == "" else {}
        return {"xfs": xfs, "rule": rule, "state": state, "counts": counts}
    finally:
        s.close()
        shutil.rmtree(base, ignore_errors=True)
        shutil.rmtree(home, ignore_errors=True)


def _trash_plan(counts: dict, xfs: bool) -> list[tuple]:
    jobs = []
    for role, scope, path in (("ui", "u", UI_PATH), ("child", "c", CHILD_PATH)):
        if role == "child" and not xfs:
            continue
        for nr in path:
            cnt = counts[role].get(nr, 0)
            for k in campaign.sample_k(cnt, MAXK) if cnt else []:
                jobs.append((xfs, f"k:{scope}:{nr}:{k}:1:0:any"))
    return jobs


def check_trash() -> None:
    seen = set()
    total = 0
    for xfs, label in ((False, "TR1 same-fs"), (True, "TR2 cross-fs")):
        base = trash_run(xfs, "")
        assert base["state"] == "trash", ("clean trash must land in the trash", label, base["state"])
        plan = _trash_plan(base["counts"], xfs)
        with campaign.ProcessPoolExecutor(min(6, os.cpu_count() or 2)) as pool:
            res = list(pool.map(trash_run, [xfs] * len(plan), [r for _, r in plan]))
        lost = [r["rule"] for r in res if r["state"] == "lost"]
        assert not lost, (label, "the file was lost from both source and trash", lost)
        seen.update(r["state"] for r in res)
        total += len(res)
        print(f"[PASS] {label}. {len(res)} crash points: the file is never lost")
    assert {"src", "trash"} <= seen, ("the sweep must span the move into the trash (saw %s)" % seen)
    print(f"[PASS] {total} trash crash points span the move (both source and trash outcomes seen)")


def check_delete() -> None:
    tpl = str(campaign.template())
    try:
        base = campaign.run_one({"scen": "delete", "template": tpl, "tag": "baseline", "verbose": True})
        assert base["cls"] == "OK", (base["cls"], base["verdicts"])
        ch = base["counts"]["child"]
        plan = [[f"k:c:263:{k}:1:0:any"] for k in range(1, ch.get(263, 0) + 1)]   # every unlink of the recursive delete
        assert plan, "the delete worker made no unlinkat calls"
        rules = [p[0] for p in plan]
        with campaign.ProcessPoolExecutor(min(6, os.cpu_count() or 2)) as pool:
            res = list(pool.map(_del_one, ["delete"] * len(rules), [tpl] * len(rules), rules))
        bad = [(x["rules"], x["cls"], x["verdicts"]) for x in res if x["cls"] in INCONSISTENT]
        assert not bad, bad
        print(f"[PASS] DEL. {len(res)} crash points in a recursive delete: nothing outside the target, no false success")
    finally:
        shutil.rmtree(tpl, ignore_errors=True)


def _del_one(scen: str, tpl: str, rule: str) -> dict:
    return campaign.run_one({"scen": scen, "template": tpl, "tag": rule, "rules": [rule], "verbose": True})


def main() -> int:
    if not shutil.which("gcc"):
        print("[SKIP] no gcc for the injector")
        return 0
    flab.ensure_faultlab()
    check_trash()
    check_delete()
    print("ALL DELETE/TRASH CRASH-CONSISTENCY TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
