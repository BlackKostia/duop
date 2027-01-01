"""Mutation check of the archive index cache (AC6 of tests/test_c_arc_cache.py): each mutant changes one line of src/fs/arc_cache.c or of the lazy
extraction in src/fs/arc_extract.c, and one of the checks of the test - run again on the mutant's build with a fresh cache folder - must fail."""

import shutil
import subprocess
from pathlib import Path

import c_harness as H
import test_c_arc_cache as T
from arccache_support import SRCS, build

ROOT = H.ROOT
CACHE, EXTRACT, POINTS, INDEX = "src/fs/arc_cache.c", "src/fs/arc_extract.c", "src/fs/arc_points.c", "src/fs/arc_open_index.c"
JOB, TABLE = "src/fs/arc_job.c", "src/fs/arc_index.c"
MUTANTS = [
    (CACHE, "zstd budget", "ARC_TZST || type == ARC_ZST ? 512ull << 20", "ARC_TZST || type == ARC_ZST ? 256ull << 20"),
    (CACHE, "cap ignored", "return g_arc_lazy_cap && g_arc_lazy_cap < b ? g_arc_lazy_cap : b;", "return b;"),
    (CACHE, "small archives stored", "s->len < ARC_CACHE_MIN ||", "s->len < 1 ||"),
    (CACHE, "head not compared", "if (h->head != k->head || h->tail", "if (h->tail"),
    (CACHE, "tail not compared", "h->tail != k->tail || h->count", "h->count"),
    (CACHE, "mtime not compared", "h->size != k->size || h->mtime != k->mtime ||", "h->size != k->size ||"),
    (CACHE, "nsec not compared", " || h->nsec != k->nsec) return false;", ") return false;"),
    (CACHE, "payload crc", "return h->payload_crc == crc_of(buf + sizeof *h, (size_t)(n - sizeof *h));", "return true;"),
    (CACHE, "header crc", "h->version != CACHE_VERSION || h->header_crc != crc_of(h, offsetof(CacheHdr, header_crc))) return false;",
     "h->version != CACHE_VERSION) return false;"),
    (TABLE, "empty name", "ok = nl > 0 && ll >= 0", "ok = nl >= 0 && ll >= 0"),
    (TABLE, "skipped member", "             && x->count == i + 1;", "             ;"),
    (TABLE, "arena end", "    if (off >= len) return -1;\n", ""),
    (CACHE, "no rename", "    if (r >= 0) r = os_renameat2(AT_FDCWD, tmp, AT_FDCWD, slot, 0);", "    r = r;"),
    (CACHE, "info lost", "    info->damaged = h.damaged;\n", ""),
    (CACHE, "ulen lost", "    s->len = h.ulen;\n", "    s->len = h.ulen / 2;\n"),
    (EXTRACT, "lazy skip", "uint64_t from = a < c->lo ? c->lo - a : 0,", "uint64_t from = 0,"),
    (EXTRACT, "lazy budget", "    if (off + size - from > s->lazy_max) return -EFBIG;", ""),
    (EXTRACT, "short stream", "    return r < 0 && r != -EALREADY_ ? r : -EINVAL;", "    return 0;"),
    (EXTRACT, "points ignored", "    const ArcPoint *p = point_before(s, off);", "    const ArcPoint *p = nullptr;"),
    (EXTRACT, "history unchecked", "== p->aux ? 0 : -EBADMSG;", "== p->aux ? 0 : 0;"),
    (POINTS, "history misread", "h[i] = cp->ring[(cp->end - valid + i) & 0xFFFFu];", "h[i] = cp->ring[(cp->end + i) & 0xFFFFu];"),
    (POINTS, "point position", "    p->in_bit = cp->in_bit;\n", "    p->in_bit = cp->in_bit + 8;\n"),
    (POINTS, "thinning keeps the old", "        c->pt[k] = c->pt[i];\n", "        c->pt[k] = c->pt[k];\n"),
    (POINTS, "points not renamed", "        if (r >= 0) r = os_renameat2(AT_FDCWD, tmp, AT_FDCWD, path, 0);", "        r = r;"),
    (POINTS, "xz by its magic", "if (len >= 6 && !os_mem_cmp_fast(p, xz, 6)) return ARC_PTS_XZ;", "if (len >= 6 && !os_mem_cmp_fast(p, xz, 6)) return 0;"),
    (EXTRACT, "xz resume as bzip2", "xz ? xz_resume", "false ? xz_resume"),
    (EXTRACT, "zstd resume as bzip2", "zst ? zstd_resume", "false ? zstd_resume"),
    (POINTS, "zstd by its magic", "load_le32(p) == ZSTD_MAGIC ||", "false ||"),
    (CACHE, "zstd points not loaded", "type == ARC_TZST || type == ARC_ZST ? ARC_PTS_ZSTD : 0;", "0;"),
    (CACHE, "points of another codec", "    ok = ok && h.codec == (uint32_t)codec;\n", ""),
    (JOB, "tar not fed", "e = arc_tar_stream_feed(r->ts, buf, len);", "e = 0;"),
    (JOB, "single length", "    one.len = r->n;\n", "    one.len = r->n / 2;\n"),
    (INDEX, "index not handed over", "        int st = arc_cache_put(path, type, s.produced, &x, &info);", "        int st = 1;"),
    (JOB, "cancel ignored", "        if (fs_progress_cancelled()) return -ECANCELED;", "        (void)0;"),
    (CACHE, "points table unchecked", "    if (h->table_crc != crc_of(pt, (size_t)h->count * sizeof(ArcPoint))) return false;\n", ""),
]
# Not listed: the size and count bounds of header_ok (the payload CRC and the size sum refuse the same files), the -EALREADY_ stop of lazy_write (without it
# the decoder runs to the cap at the member's end and the result is the same), the lazy flag test of the store (the harness stores full opens only).
CHECKS = ["roundtrip", "key", "damage", "crafted", "budget", "points", "points_xz_bz2", "streaming"]


def check(exe: Path, arcs: dict[str, Path], work: Path, name: str) -> bool:
    """True when check `name` of the test passes on exe (a fresh cache folder and fresh copies of the archives)"""
    cache = work / f"cache_{name}"
    shutil.rmtree(cache, ignore_errors=True)
    try:
        getattr(T, f"test_{name}")(exe, arcs, cache)
        return True
    except (AssertionError, subprocess.CalledProcessError, subprocess.TimeoutExpired, IndexError, ValueError, StopIteration, KeyError):
        return False


def test_mutants(work: Path, arcs: dict[str, Path]) -> None:
    texts = {f: (ROOT / f).read_text() for f in (CACHE, EXTRACT, POINTS, INDEX, JOB, TABLE)}
    for f, name, old, _ in MUTANTS:
        assert texts[f].count(old) == 1, f"mutation anchor vanished or not unique: {name}"
    memo, survivors = H.KillMemo(__file__), []

    def job(i: int, f: str, name: str, old: str, new: str):
        def go() -> None:
            md = work / f"m{i}"
            md.mkdir()
            p = md / Path(f).name
            p.write_text(texts[f].replace(old, new, 1))
            mine = {k: md / "arcs" / Path(v).name for k, v in arcs.items()}
            (md / "arcs").mkdir()
            for k, v in arcs.items():
                shutil.copy2(v, mine[k])
            try:
                exe = build(md / "b", srcs=[str(p) if s == f else s for s in SRCS])
            except subprocess.CalledProcessError:
                return
            if memo.noticed(name, CHECKS, lambda c: not check(exe, mine, md, c)):
                return
            survivors.append(name)
        return go

    T.print = lambda *_a, **_k: None                                    # the checks' [PASS] lines are the test's, not the mutants'
    try:
        H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    finally:
        del T.print
    assert not survivors, f"mutants not noticed: {sorted(survivors)}"
    print(f"[PASS] AC6. {len(MUTANTS)}/{len(MUTANTS)} mutants of arc_cache.c / the lazy extraction are noticed")
