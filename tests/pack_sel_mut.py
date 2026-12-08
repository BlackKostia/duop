"""Mutation check of exclude patterns and hard links (PS5 of tests/test_c_arc_pack_sel.py): each mutant changes one line, and the reports and archives of
a fixed scenario (hard-linked trees, every exclude case of PS3) must differ from the unmutated build's, or the build / run must fail."""

import subprocess
from pathlib import Path

import arcpack_support as S
import c_harness as H

FILES = ["src/fs/arc_pack_sel.c", "src/fs/arc_pack.c"]
# Not listed: `if (!slash) return false;` (a pattern without '/' can never match a suffix that holds one: only a shortcut), the hard-link record of the
# dry pass (it only keeps the progress totals right, which no report shows) and the device in the link key (one file system cannot make two files with the
# same inode for a test).
MUTANTS: list[tuple[str, str, str]] = [
    ("star stays in a part", "} else if (star != SIZE_MAX && s[mark] != '/') {", "} else if (star != SIZE_MAX) {"),
    ("question stays in a part", "(p[pi] == '?' ? s[si] != '/' : p[pi] == s[si])", "(p[pi] == '?' ? true : p[pi] == s[si])"),
    ("trailing stars", "while (pi < pn && p[pi] == '*') pi++;\n    return pi == pn;", "return pi == pn;"),
    ("folders only", "        if (!dir) return false;\n        pn--;", "        pn--;"),
    ("anchored", "if (pn && p[0] == '/') return glob(path, n, p + 1, pn - 1);", ""),
    ("part boundary", "if (i && path[i - 1] != '/') continue;", ""),
    ("every pattern", "for (const char *p = list; p && *p; p += str_len(p) + 1)", "for (const char *p = list; p && *p; p = \"\")"),
    ("rehash", "while (s[i].used) i = (i + 1) & (cap - 1);\n        s[i] = t->slot[k];", "s[i] = t->slot[k];"),
    ("name offset", "t->slot[i] = (PackLink){dev, ino, (uint32_t)t->alen, 1};", "t->slot[i] = (PackLink){dev, ino, (uint32_t)t->alen + 1, 1};"),
    ("excluded once", "p->r->excluded += !p->dry;", "p->r->excluded += 1;"),
    ("exclude", "if (p->o->exclude && pack_excluded(p->o->exclude, p->ent, base + nl, type == S_IFDIR)) {", "if (false) {"),
    ("links reset", "    pack_links_free(&p->links);                                      /* the dry pass filled it: the writing pass starts over */\n", ""),
    ("zip copies", "bool linked = st->nlink > 1 && p->o->format != ARC_PACK_ZIP;", "bool linked = st->nlink > 1;"),
    ("record after store", "if (!r && linked) pack_link_add(&p->links, now.dev, now.ino, p->ent);", ""),
    ("link entry type", "meta(p, st, &e, '1');", "meta(p, st, &e, '2');"),
]

PATTERNS = ["*.bin", ".git", "deep/a", "a", "emptydir/", "*.txt", "q?.log", "p/*", "p", "deep/a?x.txt", "/p/deep", "/deep", "deep/*.txt", "q1.log*", "*.bin\t.git"]


def scenario(exe: Path, tmp: Path, link_tree, ex_tree) -> list:
    link_tree(tmp)
    ex_tree(tmp)
    lines, outs = [], []
    for fmt, ext in ((S.TAR, "tar"), (S.ZIP, "zip"), (S.TZST, "tar.zst")):
        lines.append(S.P(tmp / f"h.{ext}", fmt, 6, tmp, ["h"], S.FIXED))
        outs.append(tmp / f"h.{ext}")
    for i, pat in enumerate(PATTERNS):
        lines += ["X\t" + pat, S.P(tmp / f"e{i}.tar", S.TAR, 0, tmp, ["p"], S.FIXED), "X"]
        outs.append(tmp / f"e{i}.tar")
    lines.append("K\t20000")                                          # the table with colliding keys: inodes of one tree rarely collide
    res = S.run(exe, lines)
    return [res, [p.read_bytes() if p.exists() else None for p in outs]]


def test_mutants(work: Path, link_tree, ex_tree) -> None:
    texts = {f: (S.ROOT / f).read_text() for f in FILES}
    for name, old, _ in MUTANTS:
        assert sum(t.count(old) for t in texts.values()) == 1, f"mutation anchor vanished or not unique: {name}"
    base_dir = work / "sbase"
    base_dir.mkdir()
    base = scenario(S.build(base_dir / "b"), base_dir, link_tree, ex_tree)
    survivors: list[str] = []

    def job(i: int, name: str, old: str, new: str):
        def go() -> None:
            md = work / f"sm{i}"
            md.mkdir()
            for f, t in texts.items():
                (md / Path(f).name).write_text(t.replace(old, new, 1) if old in t else t)
            srcs = [str(md / Path(s).name) if s in FILES else s for s in S.SRCS]
            try:
                (md / "w").mkdir()
                same = scenario(S.build(md / "b", srcs=srcs), md / "w", link_tree, ex_tree) == base
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError):
                same = False
            if same:
                survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {sorted(survivors)}"
    print(f"[PASS] PS5. {len(MUTANTS)}/{len(MUTANTS)} mutants of exclude patterns and hard links change what is written")
