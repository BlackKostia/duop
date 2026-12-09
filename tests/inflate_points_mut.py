"""Mutation check of the gzip access points (IP5 of tests/test_c_inflate_points.py): each mutant changes one line of src/fs/inflate_stream.c or
src/fs/gzip_dec.c, and some run of the harness (all points resumed, resumes capped, resumes on a cut stream) must print something else."""

import subprocess
from pathlib import Path

import c_harness as H
from test_c_inflate_points import SRCS, build, run

ROOT = H.ROOT
INF, GZ = "src/fs/inflate_stream.c", "src/fs/gzip_dec.c"
MUTANTS = [
    (INF, "lap start kept", "    st->wpos = st->wstart = 0;\n    return 0;", "    st->wpos = 0;\n    return 0;"),
    (INF, "flush from the ring start", "st->sink->write(st->sink->ctx, st->win + st->wstart, n)", "st->sink->write(st->sink->ctx, st->win, n)"),
    (INF, "point before any output", "if (st->pts && out && !st->virt) {", "if (st->pts && !st->virt) {"),
    (INF, "point bit position", "(uint64_t)(st->src - st->base) * 8 - st->bitcnt, out,", "(uint64_t)(st->src - st->base) * 8 - st->bitcnt + 1, out,"),
    (INF, "history not loaded", "    for (uint32_t i = 0; i < at->wlen; i++) st->win[(at->out - at->wlen + i) & WMASK] = at->win[i];\n", ""),
    (INF, "history misplaced", "st->win[(at->out - at->wlen + i) & WMASK] = at->win[i];", "st->win[i & WMASK] = at->win[i];"),
    (INF, "odd bits kept", "        (void)take(st, (uint32_t)(at->in_bit & 7));\n", ""),
    (INF, "resume cap", ": at->out + max_out, sink);", ": max_out, sink);"),
    (INF, "resume output position", "    st->flushed = at->out;\n", "    st->flushed = 0;\n"),
    (GZ, "point input offset", "    q.in_bit += m->in0 * 8;\n", ""),
    (GZ, "point output offset", "    q.out += m->out0;\n", ""),
    (GZ, "trailer not skipped", "    uint64_t pos = r.consumed + 8;", "    uint64_t pos = r.consumed;"),
    (GZ, "later members dropped", "    return gz_run(p, src_len, max_out, sink, res, nullptr);\n}", "    return 0;\n}"),
]
# Not listed: the distance check against the resumed output (it refuses only streams that reach before their start, which a point never
# describes) and the window length check of inflate_resume (a point never carries more history than output).


def runs(cases: dict[str, tuple[bytes, bytes]]) -> list[tuple[str, bytes, tuple[str, ...]]]:
    out = [(n, cases[n][1], ("all",)) for n in ("text-6", "members", "payload-1", "zeros-9", "random-0")]
    gz = cases["members"][1]
    return out + [("members", gz, ("max", "250000")), ("text-6", cases["text-6"][1], ("max", "1000")), ("text-6", cases["text-6"][1], ("cut", str(len(cases["text-6"][1]) // 2)))]


def test_mutants(work: Path, cases: dict[str, tuple[bytes, bytes]]) -> None:
    texts = {f: (ROOT / f).read_text() for f in (INF, GZ)}
    for f, name, old, _ in MUTANTS:
        assert texts[f].count(old) == 1, f"mutation anchor vanished or not unique: {name}"
    checks = runs(cases)
    exe = build(work / "mbase")
    base = [run(exe, gz, *args) for _, gz, args in checks]
    memo, survivors = H.KillMemo(__file__), []

    def job(i: int, f: str, name: str, old: str, new: str):
        def go() -> None:
            md = work / f"m{i}"
            md.mkdir()
            p = md / Path(f).name
            p.write_text(texts[f].replace(old, new, 1))
            try:
                mx = build(md / "b", srcs=[str(p) if s == f else s for s in SRCS])
                if memo.noticed(name, range(len(checks)), lambda k: run(mx, checks[k][1], *checks[k][2], timeout=30) != base[k]):
                    return
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError):
                return
            survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {sorted(survivors)}"
    print(f"[PASS] IP5. {len(MUTANTS)}/{len(MUTANTS)} mutants of the access points are noticed")
