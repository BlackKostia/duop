#!/usr/bin/env python3
"""A short read()/write() (1 byte, odd sizes) injected into a cross-device copy makes the copy legitimately crawl: the 6 MB
file is still being copied, byte by byte, when the harness asks to quit. Duop then does the correct, responsive thing -- it
raises its "An operation is still running. Cancel it and quit?" confirmation (src/..., covered by test_bg_tasks.py B11), and
Enter cancels the worker and exits 0. The real name was never committed, so nothing is falsely reported as copied.

The faultlab harness used to score that responsive cancel as UNRESPONSIVE ("F10 did not quit") plus SILENT_FAILURE
("incomplete result"). Both are false: the UI answered F10 at once with a proper dialog, and the operation was deliberately
cancelled mid-flight, not silently dropped. quit_app now recognises the quit-confirmation as a responsive reply, confirms it,
and run_one suppresses the "incomplete result" SILENT_FAILURE when the still-running op was cancelled this way -- while a real
hang (no dialog, never exits) and genuine data damage (SILENT_CORRUPTION / DATA_LOSS / WRONG_TARGET) are still reported.

SC1 a short read during a cross-device copy ends as a clean responsive cancel, not UNRESPONSIVE / SILENT_FAILURE
SC2 a short write during a cross-device copy ends the same way
"""

from __future__ import annotations

import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools/faultlab"))
import campaign  # noqa: E402
import flab  # noqa: E402

FALSE = ("UNRESPONSIVE", "SILENT_FAILURE")


def one(tpl: str, tag: str, rule: str) -> dict:
    return campaign.run_one({"scen": "copy_x", "template": tpl, "tag": tag, "rules": [rule], "verbose": True})


def main() -> int:
    if not shutil.which("gcc"):
        print("[SKIP] no gcc for the injector")
        return 0
    flab.ensure_faultlab()
    tpl = str(campaign.template())
    try:
        for label, rule, noun in (("SC1", "s:c:0:1:0:1:any", "read"), ("SC2", "s:c:1:1:0:1:any", "write")):
            r = one(tpl, label, rule)
            assert r["cls"] not in FALSE, (label, r["cls"], r["verdicts"])
            assert r.get("exit") == 0, (label, "clean exit", r.get("exit"), r["verdicts"])
            print(f"[PASS] {label}. a short {noun} mid cross-device copy ends as {r['cls']}, a responsive cancel")
    finally:
        shutil.rmtree(tpl, ignore_errors=True)
    print("ALL SHORT-CANCEL TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
