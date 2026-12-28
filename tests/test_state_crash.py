#!/usr/bin/env python3
"""A SIGKILL (power loss) while Duop rewrites its persistent state -- the bookmark list -- must never corrupt it.
The list is written to a temp file, fsync'd, closed and renamed over the real file, with the parent directory
fsync'd last, so the real `bookmarks` is replaced atomically: at every syscall boundary of the save it holds
either the complete old content or the complete new content, never a truncated or empty file, and it is never
removed. This is Rule 1 of duop-crash-consistency for config/bookmark/history state.

This drives the faultlab injector's crash kind (k:u:SYS:k:...): it SIGKILLs the UI at the entry of the k-th
occurrence of each save-path syscall (openat, write, close, fsync, renameat2, unlinkat) while a bookmark is
being added, and asserts the on-disk bookmark file is byte-exact old-or-new at every one. It also proves the
sweep actually spans the atomic rename -- both outcomes (old before it, new after the parent-dir fsync) occur.
"""

from __future__ import annotations

import os
import shutil
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools/faultlab"))
import campaign  # noqa: E402  (sample_k)
import flab  # noqa: E402

CTRL_D = b"\x04"
SEEDED = "/etc\n/usr/local\n/var/tmp\n"
SAVE_PATH = (257, 1, 3, 74, 316, 263)   # openat write close fsync renameat2 unlinkat
MAXK = 14


def _fixture() -> tuple:
    base = Path(tempfile.mkdtemp(prefix="stcrash.", dir="/dev/shm"))
    left, right, home = base / "L", base / "R", base / "home"
    for d in (left, right, home):
        d.mkdir()
    (left / "a_note.txt").write_text("hi\n")
    (left / "keep.txt").write_text("x\n")
    (right / "keep.txt").write_text("y\n")
    dd = home / ".local/share/duop"
    dd.mkdir(parents=True)
    (dd / "bookmarks").write_text(SEEDED)
    return base, left, right, home, dd


def run(rule: str) -> dict:
    """One session: seed the bookmark file, add the current dir, optionally crash, classify the file."""
    base, left, right, home, dd = _fixture()
    rep = base / "report.txt"
    argv = [flab.FAULTLAB, "-o", str(rep)] + (["-r", rule] if rule else [])
    argv += ["--", flab.DUOP, str(left), str(right)]
    s = flab.Session(argv, str(left), {"HOME": str(home)})
    new = SEEDED + str(left) + "\n"
    try:
        s.wait_for(lambda: s.on_screen("a_note.txt"), 3.0)
        s.send(CTRL_D, 0.25)            # open the bookmark dialog
        s.send(b"a", 0.25)              # add the active pane's directory -> atomic save
        s.send(flab.K_ESC, 0.1)
        s.send(flab.K_F10, 0.15)
        s.wait_exit(2.0)
        s.drain(0.1)
        bm = dd / "bookmarks"
        content = bm.read_text() if bm.exists() else "<MISSING>"
        state = "old" if content == SEEDED else "new" if content == new else "BAD"
        counts = flab.parse_report(rep)["counts"]["ui"] if rule == "" else {}
        return {"rule": rule, "state": state, "content": content[:200], "counts": counts}
    finally:
        s.close()
        shutil.rmtree(base, ignore_errors=True)


def plan(counts: dict) -> list[str]:
    jobs = []
    for nr in SAVE_PATH:
        cnt = counts.get(nr, 0)
        for k in campaign.sample_k(cnt, MAXK) if cnt else []:
            jobs.append(f"k:u:{nr}:{k}:1:0:any")
    return jobs


def main() -> int:
    if not shutil.which("gcc"):
        print("[SKIP] no gcc for the injector")
        return 0
    flab.ensure_faultlab()
    base = run("")
    assert base["state"] == "new", ("the clean add must produce the new file", base)
    rules = plan(base["counts"])
    assert rules, "no save-path syscalls counted"
    with campaign.ProcessPoolExecutor(min(6, os.cpu_count() or 2)) as pool:
        res = list(pool.map(run, rules))
    bad = [(r["rule"], r["content"]) for r in res if r["state"] == "BAD"]
    assert not bad, bad
    seen = {r["state"] for r in res}
    assert {"old", "new"} <= seen, ("the sweep must span the atomic rename (saw only %s)" % seen, len(res))
    print(f"[PASS] {len(res)} crash points across the bookmark save: the file is byte-exact old-or-new at every one")
    print("ALL STATE CRASH-CONSISTENCY TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
