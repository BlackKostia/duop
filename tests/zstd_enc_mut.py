"""Mutation check of the Zstandard compressor (ZE6 of tests/test_c_zstd_enc.py): each mutant changes one line of the sources and must change the bytes
produced for some input of the corpus at some level, or break the frame (which `zstd -d` then refuses), or crash / hang."""

import subprocess
from pathlib import Path

import c_harness as H
import zstd_support as Z
from test_c_zstd_enc import ROOT, SRCS, build, compress

MUT_FILES = ["src/fs/zstd_enc.c", "src/fs/zstd_enc_match.c", "src/fs/zstd_enc_fse.c", "src/fs/zstd_enc_lit.c", "src/fs/zstd_enc_seq.c"]
# Not listed: the "nice" length (a longer search finds a match of the same length), the stale-chain guard (`next >= cand` ends the same chains first).
MUTANTS: list[tuple[str, str, str]] = [
    ("window byte", "(uint8_t)((ZE_WLOG - 10) << 3)", "(uint8_t)((ZE_WLOG - 11) << 3)"),
    ("checksum flag", "0xFD, 0x04,", "0xFD, 0x00,"),
    ("raw keeps reps", "    z->rep[0] = rep[0];\n", ""),
    ("rle block", "if (i == n) return emit(z, 1, b, 1, n, last);", ""),
    ("block boundary", "while (z->end - z->cur > ZE_BLOCK)", "while (z->end - z->cur >= ZE_BLOCK)"),
    ("slide keeps window", "size_t shift = z->cur - ZE_WIN;", "size_t shift = z->cur - ZE_WIN + ZE_BLOCK;"),
    ("rebase", "z->hash[i] > shift ? z->hash[i] - (uint32_t)shift : 0", "z->hash[i] > shift ? z->hash[i] - (uint32_t)shift + 1 : 0"),
    ("hash", "2654435761u", "2654435769u"),
    ("window limit", "if (c >= p || p - c > ZE_WIN) break;", "if (c >= p || p - c > ZE_WIN + 1) break;"),
    ("depth", "depth = z->lv.depth", "depth = z->lv.depth + 1"),
    ("rep first", "if (len2 > len + 1) {", "if (len2 > len) {"),
    ("lazy", "if (len3 > len + 1) {", "if (len3 > len) {"),
    ("backward", "while (p > anchor && p > dist && b[p - 1] == b[p - 1 - dist]) {", "while (0) {"),
    ("insert in match", "for (size_t k = ins; k < stop && k + ZE_MINMATCH <= end; k++) insert(z, k);",
     "for (size_t k = ins; k < stop && k + ZE_MINMATCH <= end; k += 2) insert(z, k);"),
    ("accel", "1 + ((p - anchor) >> 8)", "1 + ((p - anchor) >> 6)"),
    ("common tail", "while (n < max && a[n] == b[n]) n++;", ""),
    ("low prob", "if (count[s] <= low) {", "if (count[s] < low) {"),
    ("remainders", "if (frac[s] > frac[best] ||", "if (frac[s] >= frac[best] ||"),
    ("pick log", "int32_t src = (int32_t)zstd_hbit(total - 1) - 2", "int32_t src = (int32_t)zstd_hbit(total - 1) - 1"),
    ("ncount zero runs", "for (; s >= start + 3; start += 3) zb_put(&b, 3, 2);", "for (; s >= start + 3; start += 3) zb_put(&b, 2, 2);"),
    ("cost", "c += count[s] * (lg - log2_16(f->cnt[s]));", "c += count[s] * (lg - log2_16(f->cnt[s] + 1));"),
    ("enc bits", "if ((x >> nb) < c) nb--;", ""),
    ("rle literals", "if (distinct == 1 && n > 2) {", "if (distinct == 1 && n > 2000000) {"),
    ("one stream", "ONE_STREAM = 256", "ONE_STREAM = 128"),
    ("huffman threshold", "if (n >= 64 && distinct > 1) {", "if (n >= 640 && distinct > 1) {"),
    ("max bits", "HUF_MAX = 11", "HUF_MAX = 10"),
    ("fse weights", "if (f && f <= 127 && f + 1 < direct) {", "if (0) {"),
    ("canonical order", "start[k] += 1u << (k - 1);", "start[k] += 2u << (k - 1);"),
    ("repeat code", "if (off == rep[0]) return 1;", ""),
    ("rep minus one", "off == rep[0] - 1 ? 3 : 4", "off == rep[0] + 1 ? 3 : 4"),
    ("rle table", "if (distinct == 1) {\n        if (*pos >= cap) return -1;", "if (distinct == 0) {\n        if (*pos >= cap) return -1;"),
    ("own table cost", "+ (uint64_t)hn * 128", "+ (uint64_t)hn * 16"),
    ("ll code", "if (ll >= 64) return zstd_hbit(ll) + 19;", "if (ll >= 64) return zstd_hbit(ll) + 18;"),
    ("seq count", "dst[0] = (uint8_t)((n >> 8) + 128);", "dst[0] = (uint8_t)((n >> 8) + 129);"),
]


def mutation_inputs(smp: dict[str, bytes]) -> list[tuple[str, bytes]]:
    return [(n, smp[n]) for n in ("tiny", "text200k", "mixed", "elf", "rep7", "sandwich", "window", "beyond", "fib", "zeros1m", "alpha16", "sym256", "b128k",
                                  "big3m", "random300k", "sym2", "repsync", "slide", "rlelit")]


def test_mutants(work: Path, smp: dict[str, bytes]) -> None:
    texts = {f: (ROOT / f).read_text() for f in MUT_FILES}
    for name, old, _ in MUTANTS:
        assert sum(t.count(old) for t in texts.values()) == 1, f"mutation anchor vanished or not unique: {name}"
    inputs = mutation_inputs(smp)
    cases = [(n, d, lv) for n, d in inputs for lv in (1, 2, 3)]
    base_exe = build(work / "mbase")

    def run_all(exe: Path) -> list[bytes]:
        return [compress(exe, d, lv, 0, timeout=60) for _, d, lv in cases]           # serial: the mutants themselves run in parallel; a hang is a kill too

    base = run_all(base_exe)
    survivors: list[str] = []
    memo = H.KillMemo(__file__)

    def job(i: int, name: str, old: str, new: str):
        def go() -> None:
            md = work / f"m{i}"
            md.mkdir(parents=True, exist_ok=True)
            srcs = []
            for s in SRCS:
                if s in MUT_FILES:
                    p = md / Path(s).name
                    t = texts[s]
                    p.write_text(t.replace(old, new, 1) if old in t else t)
                    srcs.append(str(p))
                else:
                    srcs.append(s)
            try:
                exe = build(md / "b", srcs=srcs)
                if memo.noticed(name, range(len(cases)), lambda k: compress(exe, cases[k][1], cases[k][2], 0, timeout=60) != base[k]):
                    return
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError):
                return                                                              # does not build, crashes or hangs: noticed
            for (_, d, _), o in zip(cases, base):
                if Z.zstd_d(o) != d:
                    return
            survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {survivors}"
    print(f"[PASS] ZE6. {len(MUTANTS)}/{len(MUTANTS)} mutants of the compressor are noticed")
