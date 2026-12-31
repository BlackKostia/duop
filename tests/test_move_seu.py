#!/usr/bin/env python3
"""Regression: a single-bit upset during a move never silently loses data, and never reports a move that did not happen.

MS1 a stack bit-flip at the move's newfstatat sites used to flip a spilled copy of the
    destination-path pointer (&g_tw_dst) to another global (&g_task_pipe), so renameat moved
    the source to a garbage name -> DATA_LOSS reported as "Moved successfully"; or to &g_tw_src, so it
    renamed the source to itself; or the pointer to the job, so there was nothing left to do. Both paths
    are now digested before the first stat, the worker checks its job and counts the items it finished,
    and the new name is looked at after the rename. None of these rules may be silent again.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools" / "faultlab"))
import campaign  # noqa: E402
import flab  # noqa: E402

SILENT = ("SILENT_CORRUPTION", "SILENT_FAILURE", "DATA_LOSS", "WRONG_TARGET")
# the exact rules that reproduced DATA_LOSS / silent corruption before the fixes (occurrence numbering
# is unchanged by them, so these stay valid injection points)
RULES = [
    "f:c:262:3:1:105845530:stack",
    "f:c:262:2:1:4088605:stack",
    "f:c:262:2:1:350160712:stack",
    "f:c:262:1:1:105845530:stack",
    "f:c:264:1:1:4088605:stack",
    "f:c:262:1:1:4261:stack",
    "f:c:262:1:1:1408:stack",
    "f:c:262:2:1:4261:stack",
    "f:c:262:2:1:4798:stack",
    "f:c:262:2:1:4347:stack",
    "f:c:262:3:1:2372:stack",
    "f:c:262:3:1:6957:stack",
    "f:c:262:3:1:345:stack",
    "f:c:262:4:1:4347:stack",
]


def main() -> int:
    flab.ensure_faultlab()
    tpl = campaign.template()
    bad = []
    for rule in RULES:
        res = campaign.run_one({"scen": "move", "template": str(tpl), "tag": rule, "rules": [rule]})
        hits = [v for v in res.get("verdicts", []) if v[0] in SILENT]
        print(f"[{rule}] cls={res.get('cls')} seen={res.get('seen')}", flush=True)
        if hits:
            bad.append(f"{rule}: {hits}")
    # the pointer to the names of a move to another disk: to an empty one, so the whole folder went over
    res = campaign.run_one({"scen": "move_x", "template": str(tpl), "tag": "names", "rules": ["f:c:257:2:1:5796:stack"]})
    bad += [f"move_x: {v}" for v in res.get("verdicts", []) if v[0] in SILENT]
    if bad:
        print("FAIL MS1. a move was silent about a single-bit upset:\n  " + "\n  ".join(bad))
        return 1
    print(f"[PASS] MS1. no silent move across {len(RULES) + 1} upset points: done, or reported as an error")
    return 0


if __name__ == "__main__":
    sys.exit(main())
