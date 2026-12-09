"""Mutation check of the SIMD CRC-32 (CR5 of tests/test_c_crc_simd.py): each mutant changes one line of src/os/linux/x86_64/pal_crc.s or of
the dispatch in src/core/hash.c, and some record of CR1 must give another value (or the build / run must fail). On a CPU without
PCLMULQDQ the PAL mutants cannot be noticed by running, so only the dispatch mutants run there."""

import random
import subprocess
from pathlib import Path

import c_harness as H
from test_c_crc_simd import SRCS, build, rec, run

ROOT = H.ROOT
PAL = "src/os/linux/x86_64/pal_crc.s"
A64 = "src/os/linux/aarch64/pal_crc.s"                                  # run under qemu-aarch64 (its "max" CPU has the CRC32 instructions)
HASH = "src/core/hash.c"
MUTANTS = [
    (PAL, "r1 constant", ".Lk_r2r1: .quad 0x0000000154442bd4,", ".Lk_r2r1: .quad 0x0000000154442bd5,"),
    (PAL, "r2 constant", "0x00000001c6e41596      #", "0x00000001c6e41597      #"),
    (PAL, "r3 constant", ".Lk_r4r3: .quad 0x00000001751997d0,", ".Lk_r4r3: .quad 0x00000001751997d1,"),
    (PAL, "r4 constant", "0x00000000ccaa009e      #", "0x00000000ccaa009f      #"),
    (PAL, "r5 constant", ".Lk_r5:   .quad 0x0000000163cd6124,", ".Lk_r5:   .quad 0x0000000163cd6125,"),
    (PAL, "minimum length", "    cmp rdx, 64\n    jb .Lcs_ret", "    cmp rdx, 48\n    jb .Lcs_ret"),
    (PAL, "barrett poly", ".Lk_poly: .quad 0x00000001db710641,", ".Lk_poly: .quad 0x00000001db710643,"),
    (PAL, "barrett mu", "0x00000001f7011641      #", "0x00000001f7011643      #"),
    (PAL, "mask", ".Lk_mask: .quad 0x00000000ffffffff,", ".Lk_mask: .quad 0x00000000fffffffe,"),
    (PAL, "block rounding", "    and rdx, -16\n", "    and rdx, -8\n"),
    (PAL, "seed not mixed", "    pxor xmm1, xmm0                                         # the running value", "    nop"),
    (PAL, "lane order", "    FOLD16 xmm3\n    FOLD16 xmm4", "    FOLD16 xmm4\n    FOLD16 xmm3"),
    (PAL, "fold high half", "    pclmulqdq xmm5, xmm0, 0x11\n    pxor xmm1, xmm5\n    pxor xmm1, \\next",
     "    pclmulqdq xmm5, xmm0, 0x01\n    pxor xmm1, xmm5\n    pxor xmm1, \\next"),
    (PAL, "16-byte tail", "    cmp rdx, 16\n    jb .Lcf_reduce", "    cmp rdx, 32\n    jb .Lcf_reduce"),
    (PAL, "128 -> 64 shift", "    psrldq xmm1, 8\n", "    psrldq xmm1, 4\n"),
    (PAL, "64 -> 32 shift", "    psrldq xmm2, 4\n", "    psrldq xmm2, 8\n"),
    (PAL, "barrett selector", "    pclmulqdq xmm1, xmm0, 0x10\n", "    pclmulqdq xmm1, xmm0, 0x00\n"),
    (PAL, "result dword", "    pextrd r10d, xmm1, 1\n", "    pextrd r10d, xmm1, 0\n"),
    (PAL, "taken count", "    mov rax, r9\n", "    mov rax, rdx\n"),
    (A64, "a64 minimum length", "    cmp x2, #64\n    b.lo 9f", "    cmp x2, #32\n    b.lo 9f"),
    (A64, "a64 hwcap entry", "    cmp x7, #16\n", "    cmp x7, #17\n"),                  # AT_CLKTCK (100): bit 7 clear
    (A64, "a64 hwcap bit", "    tst x8, #(1 << 7)", "    tst x8, #(1 << 2)"),                 # HWCAP_EVTSTRM: qemu-user leaves it clear
    (A64, "a64 32-byte step", "    sub x2, x2, #32\n", "    sub x2, x2, #24\n"),
    (A64, "a64 byte tail", "    cbz x2, 6f\n", "    b 6f\n"),
    (A64, "a64 result kept", "6:\n    str w5, [x3]\n", "6:\n"),
    (HASH, "buffer not advanced", "    buf += done;\n", ""),
    (HASH, "tail skipped", "    len -= done;\n", "    len = 0;\n"),
]
# Not listed: the 64-byte threshold of the dispatch (the PAL refuses shorter inputs itself, so moving it changes no value); the SSE4.1 bit
# of the probe (every CPU with PCLMULQDQ here has it); 65 instead of 64 as the bound of the 4-lane loop (the 16-byte loop folds the last
# 64 bytes to the same value).


def test_mutants(work: Path, recs: list[bytes], simd: bool) -> None:
    texts = {f: (ROOT / f).read_text() for f in (PAL, A64, HASH)}
    for f, name, old, _ in MUTANTS:
        assert texts[f].count(old) == 1, f"mutation anchor vanished or not unique: {name}"
    a64 = H.available("aarch64")
    muts = [m for m in MUTANTS if (m[0] != PAL or simd) and (m[0] != A64 or a64)]
    rnd = random.Random(0xC5)
    recs = recs + [rec(rnd.randbytes(n), mode=1) for n in (0, 16, 48, 63, 64, 79, 80, 100, 1000)]      # the PAL alone: what it takes
    pieces = [recs[i:i + 64] for i in range(0, len(recs), 64)]
    bases: dict[str, list] = {}
    for arch in ("x86_64", "aarch64") if a64 else ("x86_64",):
        base = [g[:2] for g in run(build(work / f"mbase_{arch}", arch), recs, arch, 600)]
        bases[arch] = [base[i:i + 64] for i in range(0, len(base), 64)]
    memo, survivors = H.KillMemo(__file__), []

    def job(i: int, f: str, name: str, old: str, new: str):
        def go() -> None:
            md = work / f"m{i}"
            md.mkdir()
            p = md / Path(f).name
            p.write_text(texts[f].replace(old, new, 1))
            arch = "aarch64" if f == A64 else "x86_64"
            try:
                exe = build(md / "b", arch, [str(p) if s == f else s for s in SRCS], {"pal_crc": p} if f != HASH else None)
                if memo.noticed(name, range(len(pieces)), lambda k: [g[:2] for g in run(exe, pieces[k], arch, 60)] != bases[arch][k]):
                    return
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError):
                return
            survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(muts)])
    assert not survivors, f"mutants not noticed: {sorted(survivors)}"
    print(f"[PASS] CR5. {len(muts)}/{len(muts)} mutants of pal_crc.s (x86_64{' + aarch64' if a64 else ''}{'' if simd else ': none, no PCLMULQDQ'}) / the dispatch in hash.c are noticed")
