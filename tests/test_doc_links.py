#!/usr/bin/env python3
"""tools/check_doc_links.py: a dead relative link in a Markdown file fails the gate; URLs, anchors, line suffixes of live files, fenced and inline code do not."""

import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TOOL = ROOT / "tools/check_doc_links.py"


def run(*files: Path) -> subprocess.CompletedProcess:
    return subprocess.run([sys.executable, str(TOOL), *map(str, files)], capture_output=True, text=True, timeout=60)


def main() -> int:
    with tempfile.TemporaryDirectory(dir=ROOT / "build" if (ROOT / "build").is_dir() else None) as t:
        d = Path(t)
        (d / "sub").mkdir()
        (d / "sub/real.c").write_text("x\n")
        good = d / "good.md"
        good.write_text("[a](sub/real.c) [b](sub/real.c#L3) [c](sub/) [w](https://example.org/x) [h](#top) [m](mailto:a@b)\n"
                        "```\n[in fence](sub/gone.s)\n```\n`[inline](sub/gone.s)`\n")
        r = run(good)
        assert r.returncode == 0 and "no dead links" in r.stdout, (r.stdout, r.stderr)
        bad = d / "bad.md"
        bad.write_text("ok [a](sub/real.c)\n[gone](sub/real.s) and [far](file:///nowhere/x.c)\n")
        r = run(bad)
        assert r.returncode == 1, r.stdout
        out = r.stdout.splitlines()
        assert len(out) == 2 and out[0].endswith("bad.md:2: sub/real.s") and out[1].endswith("bad.md:2: file:///nowhere/x.c"), out
    r = run()
    assert r.returncode == 0, r.stdout[-2000:]
    print("[PASS] DL1. dead relative links fail, URLs / anchors / line suffixes / code are skipped; the tracked Markdown has none")
    print("ALL DOC LINK TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
