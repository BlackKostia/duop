"""Mutation check of the streaming tar parse (TS4 of tests/test_c_arc_tar_stream.py): each mutant changes one line of the arc_tar_stream_* code in
src/fs/arc_tar.c, and some record (fixtures in pieces, damaged tars) must give the stream another index or report than arc_tar_parse."""

import random
import subprocess
from pathlib import Path

import c_harness as H
from test_c_arc_tar_stream import SRCS, build, damaged, rec, run

ROOT = H.ROOT
TAR = "src/fs/arc_tar.c"
MUTANTS = [
    ("end block offset", "    if (bytes_zero(h, 512)) return ts_stop(t, t->hoff, false);", "    if (bytes_zero(h, 512)) return ts_stop(t, t->pos, false);"),
    ("first header no tar", "        if (none) t->err = -EINVAL;", "        if (false) t->err = -EINVAL;"),
    ("ext size ignored", "    if (t->ext.has_size) size = t->ext.size;\n    if (type >= '1' && type <= '6') size = 0;\n    uint64_t data_off = t->hoff + 512;",
     "    if (type >= '1' && type <= '6') size = 0;\n    uint64_t data_off = t->hoff + 512;"),
    ("links carry data", "    if (type >= '1' && type <= '6') size = 0;\n    uint64_t data_off = t->hoff + 512;", "    uint64_t data_off = t->hoff + 512;"),
    ("ext kept", "    ts_release(t);\n    t->ext = (Ext){0};", "    ts_release(t);"),
    ("padding ignored", "    t->want = data_off + ((size + 511) & ~(uint64_t)511);", "    t->want = data_off + size;"),
    ("meta padding ignored", "    t->want = t->hoff + 512 + ((t->meta_size + 511) & ~(uint64_t)511);", "    t->want = t->hoff + 512 + t->meta_size;"),
    ("meta not applied", "    if (tar_meta(&t->ext, t->meta_type, t->held[t->nheld - 1], t->meta_size) < 0) return ts_stop(t, t->hoff, true);", "    (void)0;"),
    ("cut header ignored", "        if (t->fill && !zero && t->first) r = -EINVAL;", "        if (false) r = -EINVAL;"),
    ("cut header not damage", "        else ts_stop(t, t->fill ? t->hoff : t->pos, t->fill && !zero);", "        else ts_stop(t, t->fill ? t->hoff : t->pos, false);"),
    ("cut payload not damage", "        if (t->fill < t->meta_size) ts_stop(t, t->hoff, true);", "        if (t->fill < t->meta_size) ts_stop(t, t->hoff, false);"),
    ("torn member kept whole", "                it->size = it->comp_size = t->pos - t->last_off;\n", ""),
    ("torn flag", "                it->flags = (uint16_t)(it->flags | ARC_F_TRUNCATED);\n", ""),
    ("torn not damage", "            t->info->damaged = 1;\n            if (t->last_item >= 0) {", "            if (t->last_item >= 0) {"),
    ("skip across header", "            k = gap < n ? (size_t)gap : n;", "            k = n;"),
]
# Not listed: the TS_META_MAX / TS_META_HELD limits (the test tars have small payloads: they decide only for payloads arc_tar_parse would read in place)
# and the -ENOMEM paths.


def test_mutants(work: Path, corpus: dict[str, bytes]) -> None:
    text = (ROOT / TAR).read_text()
    for name, old, _ in MUTANTS:
        assert text.count(old) == 1, f"mutation anchor vanished or not unique: {name}"
    rnd = random.Random(9)
    recs = [rec(d, s) for d in corpus.values() for s in (0, 3)]
    for name in ("pax", "gnu", "special", "garbage-behind"):
        recs += [rec(d, 2) for d in damaged(rnd, name, corpus[name])]
    pieces = [recs[i:i + 40] for i in range(0, len(recs), 40)]
    memo, survivors = H.KillMemo(__file__), []

    def differs(exe: Path, k: int) -> bool:
        return any(a[0][2:] != s[0][2:] or a[1:] != s[1:] for a, s in run(exe, pieces[k], timeout=60))

    def job(i: int, name: str, old: str, new: str):
        def go() -> None:
            md = work / f"m{i}"
            md.mkdir()
            p = md / "arc_tar.c"
            p.write_text(text.replace(old, new, 1))
            try:
                exe = build(md / "b", srcs=[str(p) if s == TAR else s for s in SRCS])
                if memo.noticed(name, range(len(pieces)), lambda k: differs(exe, k)):
                    return
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError):
                return
            survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {sorted(survivors)}"
    print(f"[PASS] TS4. {len(MUTANTS)}/{len(MUTANTS)} mutants of the streaming parse are noticed")
