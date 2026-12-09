#!/usr/bin/env python3
"""CRC-32 through the PAL (src/os/linux/<arch>/pal_crc.s: PCLMULQDQ folding on x86_64, the CRC32 instructions on aarch64) under crc32_update
(src/core/hash.c), which keeps the table for short inputs, the tail and CPUs without the instructions.

CR1 crc32_update equals zlib for lengths 0 .. 300, the 16 / 64-byte edges up to 1 MiB + 7, every alignment 0 .. 63, any seed; chained calls
    equal one call; the same with the SIMD path switched off (g_os_crc_feat = 1)
CR2 os_crc32_simd alone: nothing below 64 bytes; on x86_64 with PCLMULQDQ it takes len & ~15, on aarch64 with CRC32 all of it, and the
    running value over what it took equals zlib's
CR3 qemu-aarch64 gives the x86_64 values
CR4 speed: with the instructions crc32_update is at least 3x faster than the table on 32 MiB
CR5 mutation check: each mutant of pal_crc.s / the dispatch in hash.c is noticed
"""

import random
import struct
import subprocess
import zlib
from pathlib import Path

import c_harness as H

ROOT = H.ROOT
SRCS = ["tests/harness/crc_cli.c", "src/core/hash.c", "src/core/string.c", "src/core/utf8.c", "src/core/memory.c", "src/core/syscall.c",
        "src/core/try_rt.c", "src/core/mem_prims.c"]
LENS = list(range(301)) + [k + d for k in (511, 1024, 4096, 65536, 1 << 20) for d in (-17, -16, -15, -1, 0, 1, 15, 16, 63, 64, 65) if k + d > 300] + [(1 << 20) + 7]


def build(work: Path, arch: str = "x86_64", srcs: list[str] | None = None, pal: dict[str, Path] | None = None) -> Path:
    work.mkdir(parents=True, exist_ok=True)
    return H.build(arch, work, srcs or SRCS, cflags=["-I", str(ROOT / "tests/harness")], pal_override=pal)


def rec(data: bytes, seed: int = 0xFFFFFFFF, align: int = 0, mode: int = 0, rounds: int = 1) -> bytes:
    return struct.pack("<5I", seed, align, len(data), mode, rounds) + data


def run(exe: Path, recs: list[bytes], arch: str = "x86_64", timeout: float = 120) -> list[tuple[int, int, int]]:
    res = H.run(arch, exe, [], b"".join(recs), timeout=timeout)
    assert res.returncode == 0, (res.returncode, res.stderr[-300:])
    out = [tuple(int(kv.split("=")[1]) for kv in ln.split()) for ln in res.stdout.decode().splitlines()]
    assert len(out) == len(recs), (len(out), len(recs))
    return out                                                          # type: ignore[return-value]


def raw(data: bytes, seed: int = 0xFFFFFFFF) -> int:
    """The running value crc32_update keeps (seed ~0, not inverted at the end)."""
    return zlib.crc32(data, seed ^ 0xFFFFFFFF) ^ 0xFFFFFFFF


def cases(rnd: random.Random) -> list[tuple[bytes, int, int]]:
    out = [(rnd.randbytes(n), rnd.choice((0xFFFFFFFF, 0, rnd.getrandbits(32))), rnd.randrange(64)) for n in LENS]
    out += [(rnd.randbytes(rnd.randrange(64, 5000)), rnd.getrandbits(32), a) for a in range(64)]
    out += [(bytes(4096), 0xFFFFFFFF, 0), (b"\xff" * 4097, 0xFFFFFFFF, 3), (b"123456789", 0xFFFFFFFF, 0)]
    return out


def test_values(exe: Path, rnd: random.Random) -> list[bytes]:
    cs = cases(rnd)
    recs = [rec(d, s, a, m) for d, s, a in cs for m in (0, 2)]
    got = run(exe, recs)
    for (d, s, a), (on, off) in zip(cs, zip(got[::2], got[1::2])):
        assert on[0] == off[0] == raw(d, s), (len(d), a, hex(s), on, off)
    assert raw(b"123456789") ^ 0xFFFFFFFF == 0xCBF43926
    big = rnd.randbytes(300000)                                         # chained calls over uneven pieces equal one call
    cuts = sorted(rnd.sample(range(1, len(big)), 40))
    c = 0xFFFFFFFF
    for lo, hi in zip([0, *cuts], [*cuts, len(big)]):
        c = run(exe, [rec(big[lo:hi], c, lo % 64)])[0][0]
    assert c == raw(big)
    print(f"[PASS] CR1. crc32_update equals zlib on {len(cs)} inputs (0 B .. 1 MiB + 7, alignments 0 .. 63, any seed), with and without "
          "the SIMD path; 41 chained pieces equal one call")
    return recs


def test_pal(exe: Path, rnd: random.Random, arch: str = "x86_64") -> int:
    lens = [0, 1, 15, 16, 63, 64, 65, 79, 80, 127, 128, 1000, 4096, 65537]
    datas = [(rnd.randbytes(n), rnd.randrange(64), rnd.getrandbits(32)) for n in lens]
    got = run(exe, [rec(d, s, a, 1) for d, a, s in datas], arch)
    simd = any(n for _, n, _ in got)
    for (d, a, s), (c, n, _) in zip(datas, got):
        assert c == raw(d[:n], s), (arch, len(d), n)
        want = 0 if len(d) < 64 or not simd else (len(d) & ~15 if arch == "x86_64" else len(d))
        assert n == want, (arch, len(d), n, want)
    return int(simd)


def test_aarch64(x86: Path, work: Path, recs: list[bytes], rnd: random.Random) -> None:
    a64 = build(work / "a64", "aarch64")
    simd = test_pal(a64, rnd, "aarch64")
    pick = recs[::7]
    assert [g[0] for g in run(a64, pick, "aarch64", 600)] == [g[0] for g in run(x86, pick)], "aarch64 and x86_64 disagree"
    print(f"[PASS] CR3. qemu-aarch64 gives the x86_64 values on {len(pick)} records (CRC32 instructions {'used' if simd else 'absent: table'})")


def test_speed(exe: Path, rnd: random.Random) -> None:
    data = rnd.randbytes(32 << 20)
    best = [10**9, 10**9]
    for _ in range(3):
        got = run(exe, [rec(data, mode=0, rounds=4), rec(data, mode=2, rounds=4)])
        assert got[0][0] == got[1][0]
        best = [min(best[0], got[0][2]), min(best[1], got[1][2])]
    assert best[0] * 3 <= best[1] + 3, f"the SIMD path is not 3x faster than the table: {best[0]} ms vs {best[1]} ms for 128 MiB"
    print(f"[PASS] CR4. 128 MiB: {best[0]} ms with the instructions, {best[1]} ms with the table")


def main() -> None:
    rnd = random.Random(0xC3C)
    with H.workdir() as d:
        w = Path(d).resolve()
        exe = build(w / "x86")
        recs = test_values(exe, rnd)
        simd = test_pal(exe, rnd)
        print(f"[PASS] CR2. os_crc32_simd takes nothing below 64 bytes and {'len & ~15 (PCLMULQDQ)' if simd else 'nothing (no PCLMULQDQ)'}; its value is zlib's")
        if H.available("aarch64"):
            test_aarch64(exe, w, recs, rnd)
        else:
            print("[SKIP] CR3: aarch64 toolchain/qemu not installed")
        if simd:
            test_speed(exe, rnd)
        else:
            print("[SKIP] CR4: this CPU has no PCLMULQDQ")
        from crc_mut import test_mutants
        test_mutants(w, recs, bool(simd))
    print("ALL C CRC SIMD TESTS PASSED.")


if __name__ == "__main__":
    main()
