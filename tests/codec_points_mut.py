"""Mutation check of the xz / bzip2 / zstd access points (CP5 of tests/test_c_codec_points.py): each mutant changes one line of src/fs/xz_dec.c,
src/fs/bzip2_dec.c or src/fs/zstd_dec.c, and some run of the harness (points resumed, resumes capped, resumes on a cut stream, damaged input) must print something else."""

import subprocess
from pathlib import Path

import c_harness as H
from test_c_codec_points import SRCS, build, run

ROOT = H.ROOT
XZ, BZ, ZS = "src/fs/xz_dec.c", "src/fs/bzip2_dec.c", "src/fs/zstd_dec.c"
MUTANTS = [
    (XZ, "point at the first block", "if (d->pts && d->out.produced) {", "if (d->pts) {"),
    (XZ, "point bit", "{(uint64_t)(p + pos - d->base) * 8, d->out.produced,", "{(uint64_t)(p + pos - d->base) * 8 + 8, d->out.produced,"),
    (XZ, "point check id", "d->out.produced, nullptr, 0, 0, check_id};", "d->out.produced, nullptr, 0, 0, 0};"),
    (XZ, "index tail offset", "for (uint64_t k = 0, skip = count - d->nrecs; k < count; k++) {", "for (uint64_t k = 0, skip = 0; k < count; k++) {"),
    (XZ, "resume index count", "(d->resumed ? count < d->nrecs : count != d->nrecs)", "(count != d->nrecs)"),
    (XZ, "resume footer flags", "f[8] || f[9] != check_id) return -EINVAL;", "f[8]) return -EINVAL;"),
    (XZ, "resume later streams", "        rc = run_streams(d, src, src_len, pos + (uint64_t)s, 1, res);", "        rc = 0;"),
    (XZ, "resume misaligned", "    if ((at->in_bit & 7) || pos >= src_len || at->aux > 15) return -EINVAL;", "    if (pos >= src_len || at->aux > 15) return -EINVAL;"),
    (BZ, "point at the first block", "if (z->pts && z->produced) {", "if (z->pts) {"),
    (BZ, "point bit", "uint64_t at = (uint64_t)(b->p - b->start) * 8 - b->n;", "uint64_t at = (uint64_t)(b->p - b->start) * 8 - b->n + 1;"),
    (BZ, "point level", "z->produced, nullptr, 0, 0, level};", "z->produced, nullptr, 0, 0, 9};"),
    (BZ, "resume odd bits", "    if (at->in_bit & 7) (void)get(&z->b, (uint32_t)(at->in_bit & 7));\n", ""),
    (BZ, "resume later streams", "        rc = streams(z, src_len, res);                                 /* the streams behind it in full */", "        rc = 0;"),
    (BZ, "stream crc unchecked", "stored_combined && stored != combined ? -EBADMSG : 0;", "0;"),
    (ZS, "point at the first frame", "if (d->pts && d->produced) {", "if (d->pts) {"),
    (ZS, "point behind the magic", "CodecPoint pt = {pos * 8, d->produced,", "CodecPoint pt = {pos * 8 + 32, d->produced,"),
    (ZS, "point output", "CodecPoint pt = {pos * 8, d->produced,", "CodecPoint pt = {pos * 8, d->produced - 1,"),
    (ZS, "resume misaligned", "    if (at->in_bit & 7) return -EINVAL;\n", ""),
    (ZS, "resume from the start", "run_from(src, src_len, at->in_bit / 8, &init, res);", "run_from(src, src_len, 0, &init, res);"),
    (ZS, "resume cap", "    Dec init = {.sink = sink, .max_out = max_out};", "    Dec init = {.sink = sink, .max_out = CODEC_UNLIMITED};"),
]
# Not listed: the level / check id bounds of the resumes (a point never carries others) - "resume misaligned" stays: a crafted point is the only way in,
# and the cut / damaged runs cover it through the same comparison of outputs.


def runs(cases: dict) -> list[tuple[str, bytes, tuple[str, ...]]]:
    out = []
    for name in ("xz-crc64", "xz-streams", "xz-none", "bz2-1", "bz2-streams", "bz2-9", "zst-frames", "zst-skip", "zst-single"):
        if name in cases:
            codec, plain, st = cases[name]
            out += [(codec, st, ("all",)), (codec, st, ("max", "5000")), (codec, st, ("cut", str(len(st) // 2)))]
            b = bytearray(st)
            b[len(b) // 3] ^= 0x10
            out.append((codec, bytes(b), ("plain",)))
            out.append((codec, bytes(b), ("all",)))
    out += [(cases[n][0], cases[n][2], d) for n, d in (("xz-crc32", ("aux", "1")), ("xz-crc64", ("bit", "4")), ("bz2-1", ("bit", "1")),
                                                              ("zst-frames", ("bit", "4"))) if n in cases]
    return out


def test_mutants(work: Path, cases: dict) -> None:
    texts = {f: (ROOT / f).read_text() for f in (XZ, BZ, ZS)}
    for f, name, old, _ in MUTANTS:
        assert texts[f].count(old) == 1, f"mutation anchor vanished or not unique: {name}"
    checks = runs(cases)
    exe = build(work / "mbase")
    base = [run(exe, c, st, *a) for c, st, a in checks]
    memo, survivors = H.KillMemo(__file__), []

    def job(i: int, f: str, name: str, old: str, new: str):
        def go() -> None:
            md = work / f"m{i}"
            md.mkdir()
            p = md / Path(f).name
            p.write_text(texts[f].replace(old, new, 1))
            try:
                mx = build(md / "b", srcs=[str(p) if s == f else s for s in SRCS])
                if memo.noticed(name, range(len(checks)), lambda k: run(mx, checks[k][0], checks[k][1], *checks[k][2], timeout=60) != base[k]):
                    return
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError):
                return
            survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {sorted(survivors)}"
    print(f"[PASS] CP5. {len(MUTANTS)}/{len(MUTANTS)} mutants of the xz / bzip2 / zstd access points are noticed")
