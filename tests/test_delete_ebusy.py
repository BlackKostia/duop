#!/usr/bin/env python3
"""Regression: a delete that hits EBUSY on unlinkat fails honestly, never silently.

DE1 inject EBUSY (errno 16) on each unlinkat occurrence of the delete scenario; the run must
    never be scored SILENT_FAILURE (an item left behind with neither success nor error shown).
    Was reproducible before the SEU/errno hardening; this pins it so it cannot regress.
"""

import os
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools" / "faultlab"))
import campaign  # noqa: E402
import flab  # noqa: E402

UNLINKAT = 263
EBUSY = 16
OCCURRENCES = range(1, 9)   # the delete scenario removes a small tree: several unlinkat calls


def main() -> int:
    flab.ensure_faultlab()
    tpl = campaign.template()
    bad = []
    checked = 0
    for n in OCCURRENCES:
        rule = f"e:c:{UNLINKAT}:{n}:1:{EBUSY}:any"
        res = campaign.run_one({"scen": "delete", "template": str(tpl), "tag": f"ebusy{n}", "rules": [rule]})
        verdicts = [v for v in res.get("verdicts", []) if v[0] in ("SILENT_FAILURE", "SILENT_CORRUPTION")]
        if verdicts:
            bad.append(f"unlinkat#{n}: {verdicts}")
        checked += 1
        print(f"[occ {n}] cls={res.get('cls')} seen={res.get('seen')}", flush=True)

    if bad:
        print("FAIL DE1. delete under unlinkat:EBUSY was scored silent:\n  " + "\n  ".join(bad))
        return 1
    print(f"[PASS] DE1. delete under unlinkat:EBUSY stays honest across {checked} occurrences (no silent failure)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
