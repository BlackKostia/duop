#!/usr/bin/env python3
"""Regression: a single-bit upset during a move never silently loses data.

MS1 a stack bit-flip at the move's newfstatat sites used to flip a spilled copy of the
    destination-path pointer (&g_tw_dst) to another global (&g_task_pipe), so renameat moved
    the source to a garbage name -> DATA_LOSS reported as "Moved successfully". The target is now
    pinned into the operation's own frame, so such a flip can only produce junk the fingerprint
    recheck or the kernel rejects. These rules must never score DATA_LOSS or WRONG_TARGET again.
    (A non-destructive SILENT_CORRUPTION from an unrelated pointer vector may still occur and is
    allowed here; this test guards data loss specifically.)
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools" / "faultlab"))
import campaign  # noqa: E402
import flab  # noqa: E402

DESTRUCTIVE = ("DATA_LOSS", "WRONG_TARGET")
# the exact rules that reproduced DATA_LOSS / silent corruption before the fix (occurrence numbering
# is unchanged by the fix, so these stay valid injection points)
RULES = [
    "f:c:262:3:1:105845530:stack",
    "f:c:262:2:1:4088605:stack",
    "f:c:262:2:1:350160712:stack",
    "f:c:262:1:1:105845530:stack",
    "f:c:264:1:1:4088605:stack",
]


def main() -> int:
    flab.ensure_faultlab()
    tpl = campaign.template()
    bad = []
    for rule in RULES:
        res = campaign.run_one({"scen": "move", "template": str(tpl), "tag": rule, "rules": [rule]})
        hits = [v for v in res.get("verdicts", []) if v[0] in DESTRUCTIVE]
        print(f"[{rule}] cls={res.get('cls')} seen={res.get('seen')}", flush=True)
        if hits:
            bad.append(f"{rule}: {hits}")
    if bad:
        print("FAIL MS1. move lost data under a single-bit upset:\n  " + "\n  ".join(bad))
        return 1
    print(f"[PASS] MS1. move never loses data across {len(RULES)} upset points (no DATA_LOSS / WRONG_TARGET)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
