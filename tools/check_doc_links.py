#!/usr/bin/env python3
"""Dead relative links in the tracked Markdown files: every [text](path) that is not a URL or an in-page anchor must name a file or folder that exists (relative to the
Markdown file; a "#L12" / "#section" suffix is ignored). Fenced code blocks and inline code are skipped. Exit 1 with "<file>:<line>: <target>" per dead link.

    python3 tools/check_doc_links.py [file.md ...]     (default: git ls-files '*.md')
"""

import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LINK = re.compile(r"\]\(([^)\s]+)(?:\s+\"[^\"]*\")?\)")
SKIP = ("http://", "https://", "mailto:", "#", "data:")


def links(text: str):
    fence = False
    for no, line in enumerate(text.splitlines(), 1):
        if line.lstrip().startswith(("```", "~~~")):
            fence = not fence
            continue
        if fence:
            continue
        for m in LINK.finditer(re.sub(r"`[^`]*`", "", line)):
            yield no, m.group(1)


def dead(md: Path) -> list[str]:
    out = []
    for no, target in links(md.read_text(encoding="utf-8", errors="replace")):
        if target.startswith(SKIP):
            continue
        path = target.split("#", 1)[0].split("?", 1)[0]
        if path and not (md.parent / path).exists():
            out.append(f"{os.path.relpath(md, ROOT)}:{no}: {target}")
    return out


def main(argv: list[str]) -> int:
    files = [Path(a).resolve() for a in argv] or [ROOT / f for f in subprocess.run(["git", "ls-files", "*.md"], cwd=ROOT, capture_output=True, text=True, check=True).stdout.split()]
    bad = [d for f in files if f.exists() for d in dead(f)]
    for b in bad:
        print(b)
    if bad:
        print(f"DOC LINKS: {len(bad)} dead link(s)", file=sys.stderr)
        return 1
    print(f"DOC LINKS: {len(files)} Markdown files, no dead links")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
