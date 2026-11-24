#!/usr/bin/env python3
"""src/fs/xz_filter.c (+ xz_dec.c): the BCJ filters (x86, PowerPC, IA-64, ARM, ARM-Thumb, SPARC, ARM64) and Delta of the .xz block header, against
liblzma (Python's lzma, the `xz` command for ARM64) (docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 4). RISC-V (xz 5.6) is -EOPNOTSUPP: no liblzma here can prove it.

XF1 every filter alone over branch-heavy data of its architecture (sizes around the 64 KiB working buffer and the instruction widths): exact bytes
XF2 start offsets (the 4-byte props of a BCJ filter), Delta distances 1..256, every check type
XF3 chains of two and three filters, several blocks (the filter state starts again in each block), data that is not code
XF4 every proper prefix of small filtered streams is refused;  XF5 differential fuzz: damaged streams are accepted exactly when liblzma accepts them
XF6 refused: RISC-V and unknown filter ids, a BCJ / Delta filter as the last one, bad props, four filters before LZMA2
XF7 aarch64 (qemu-user) gives the x86_64 results;  XF8 mutation check (tests/xzf_mut.py)
"""

import random
import sys
from pathlib import Path

import c_harness as H
from test_c_inflate_stream import EINVAL, crc, record, run as run_records
from xz_filter_support import ALIGN, ARCHS, CLI, code, delta_data, encode, has_xz, liblzma, refused_streams
from xz_support import build, mutations

EOPNOTSUPP = -95
KINDS = list(ARCHS) + list(CLI)
SIZES = (0, 1, 4, 5, 15, 16, 17, 200, 4093, 65535, 65536, 65537, 140001)


def ok(r: dict, plain: bytes, s: bytes, what) -> None:
    assert r["rc"] == 0 and r["out"] == len(plain) and r["h"] == crc(plain) and r["in"] == len(s), (what, len(plain), len(s), r)


def cases_single() -> list[tuple[str, bytes, bytes]]:
    out = []
    for kind in KINDS:
        for size in SIZES:
            plain = code(kind, size)
            out.append((f"{kind} {size}", plain, encode(plain, [(kind, {})])))
        plain = code(kind, 90000, 9)
        for check in ("none", "crc64", "sha256"):
            out.append((f"{kind} {check}", plain, encode(plain, [(kind, {})], check=check)))
    for dist in (1, 2, 3, 4, 7, 16, 100, 255, 256):
        for size in (0, 1, 255, 256, 257, 70000):
            plain = delta_data(size)
            out.append((f"delta {dist} {size}", plain, encode(plain, [("delta", {"dist": dist})])))
    return out


def test_single(exe: Path, cs: list[tuple[str, bytes, bytes]]) -> None:
    got = run_records(exe, [record(s) for _, _, s in cs])
    for (label, plain, s), r in zip(cs, got):
        ok(r, plain, s, label)
    print(f"[PASS] XF1. {len(cs)} streams with one filter (7 BCJ architectures, Delta): exact bytes, CRC and length")


def cases_options() -> list[tuple[str, bytes, bytes]]:
    out = []
    for kind in KINDS:
        plain = code(kind, 70000, 3)
        for k in (1, 2, 5, 4096, 1000003):
            off = k * ALIGN[kind]
            out.append((f"{kind} start {off}", plain, encode(plain, [(kind, {"start_offset": off})])))
    return out


def cases_chains() -> list[tuple[str, bytes, bytes]]:
    out = []
    plain = code("x86", 80000, 4)
    out.append(("delta+x86", plain, encode(plain, [("delta", {"dist": 4}), ("x86", {})])))
    out.append(("x86+delta", plain, encode(plain, [("x86", {}), ("delta", {"dist": 2})])))
    out.append(("delta+delta+x86", plain, encode(plain, [("delta", {"dist": 1}), ("delta", {"dist": 3}), ("x86", {})])))
    plain = code("arm", 80000, 5)
    out.append(("arm+delta+x86", plain, encode(plain, [("arm", {}), ("delta", {"dist": 8}), ("x86", {})])))
    if has_xz():
        for kind in ("x86", "arm64", "powerpc", "ia64"):
            plain = code(kind, 400000, 6)
            out.append((f"{kind} blocks", plain, encode(plain, [(kind, {})], block="64KiB")))
            out.append((f"{kind} delta blocks", plain, encode(plain, [("delta", {"dist": 4}), (kind, {})], block="100KiB")))
        plain = code("arm64", 70000, 8)
        out.append(("arm64 start", plain, encode(plain, [("arm64", {"start_offset": 4096})])))
    rnd = random.Random(6)
    noise = rnd.randbytes(120000)
    out += [(f"{k} noise", noise, encode(noise, [(k, {})])) for k in ARCHS]
    return out


def test_options_chains(exe: Path) -> None:
    cs = cases_options() + cases_chains()
    got = run_records(exe, [record(s) for _, _, s in cs])
    for (label, plain, s), r in zip(cs, got):
        ok(r, plain, s, label)
    print(f"[PASS] XF2/3. {len(cs)} streams with start offsets, chains of two or three filters, several blocks and non-code data decode exactly")


def test_truncation(exe: Path) -> None:
    small = [encode(code(k, 90), [(k, {})]) for k in KINDS] + [encode(delta_data(70), [("delta", {"dist": 3})]), encode(code("x86", 120), [("delta", {"dist": 2}), ("x86", {})])]
    recs = [record(s[:k]) for s in small for k in range(len(s))]
    got = run_records(exe, recs)
    bad = [r for r in got if r["rc"] == 0]
    assert not bad, bad[:3]
    print(f"[PASS] XF4. every proper prefix ({len(recs)}) of filtered streams is refused")


def test_fuzz(exe: Path) -> None:
    rnd = random.Random(0xBC1)
    pick = [encode(code(k, 3000, 11), [(k, {})], check="none") for k in KINDS] + [encode(code(k, 3000, 12), [(k, {})]) for k in KINDS]
    pick += [encode(delta_data(3000), [("delta", {"dist": 3})], check="none"), encode(code("x86", 4000), [("delta", {"dist": 2}), ("x86", {})], check="none")]
    cases = [m for s in pick for m in mutations(rnd, s, 70)]
    got = run_records(exe, [record(m) for m in cases])
    accepted = 0
    for m, r in zip(cases, got):
        ref = liblzma(m)
        if r["rc"] == 0:
            assert ref is not None and r["out"] == len(ref) and r["h"] == crc(ref), ("accepted what liblzma refuses or decodes differently", len(m), r)
            accepted += 1
        elif ref is not None:
            assert r["rc"] == EOPNOTSUPP, ("refused what liblzma decodes", len(m), r)
    assert accepted > 100, accepted
    print(f"[PASS] XF5. {len(cases)} damaged filtered streams: accepted exactly when liblzma accepts them ({accepted} accepted)")


def test_refused(exe: Path) -> None:
    bad = refused_streams()
    want = {"riscv": EOPNOTSUPP, "good chain": 0}
    got = run_records(exe, [record(s) for s in bad.values()])
    for (name, _), r in zip(bad.items(), got):
        assert r["rc"] == want.get(name, EINVAL), (name, r)
    print(f"[PASS] XF6. {len(bad)} refused chains: RISC-V is -EOPNOTSUPP, unknown ids, a filter in the last place, bad props and too many filters are -EINVAL")


def test_aarch64(x86: Path, work: Path, cs: list[tuple[str, bytes, bytes]]) -> None:
    if not H.available("aarch64"):
        print("[SKIP] XF7. no aarch64 toolchain / qemu")
        return
    arm = build(work / "arm", "aarch64")
    recs = [record(s) for _, _, s in cs[::5]] + [record(m) for m in mutations(random.Random(2), cs[40][2], 40)]
    assert run_records(arm, recs, "aarch64") == run_records(x86, recs), "aarch64 differs"
    print(f"[PASS] XF7. aarch64 (qemu-user) gives the x86_64 results on {len(recs)} records")


def main() -> None:
    from xzf_mut import test_mutants
    cs = cases_single()
    with H.workdir() as t:
        w = Path(t).resolve()
        exe = build(w / "x86")
        test_single(exe, cs)
        test_options_chains(exe)
        test_truncation(exe)
        test_fuzz(exe)
        test_refused(exe)
        test_aarch64(exe, w, cs)
        test_mutants(w, cs)
    print("ALL C XZ FILTER TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
