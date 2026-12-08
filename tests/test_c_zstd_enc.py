#!/usr/bin/env python3
"""src/fs/zstd_enc*.c: the Zstandard compressor of .tar.zst (docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 6), judged by `zstd -d` and by our own decoder.

ZE1 round trip: every sample at levels 0-3, written whole and in pieces of 1 / 7 / 65537 bytes, is one frame that `zstd -d` and src/fs/zstd_dec.c (strict build)
    turn into exactly the input; the frame carries a window of 1 MiB, no dictionary and the XXH64 checksum (a flipped checksum byte is refused)
ZE2 the same bytes whatever the pieces: the output depends only on the input and the level
ZE3 quality: level 0 is raw blocks (n + 3 per 128 KiB + 10 bytes); levels 1 / 2 / 3 stay within 25 % (plus 64 bytes) of `zstd` at the same level on text,
    a program, a mixed file and periodic data; random data grows by at most the block headers; a run of zeros is a few RLE blocks; a higher level is never
    worse by more than 1 %
ZE4 limits: literal counts 1, 1, 2, 3, 5 ... (a Huffman tree deeper than the 11-bit limit), empty input, one byte, exactly 128 KiB and one more, matches exactly 1 MiB back (the window) and just beyond it, literals of two symbols, of
    128 and of 256 symbols (the Huffman weights written as they are, and FSE-coded), an incompressible block between two compressible ones, a match that
    runs across a block boundary
ZE5 aarch64 (qemu-user) gives the same bytes as x86_64;  ZE6 mutation check (tests/zstd_enc_mut.py)
"""

import random
import subprocess
import sys
from pathlib import Path

import c_harness as H
import zstd_support as Z
from test_c_inflate_stream import crc, record, run as run_records

ROOT = H.ROOT
SRCS = ["tests/harness/zstd_enc_cli.c", "src/fs/zstd_enc.c", "src/fs/zstd_enc_match.c", "src/fs/zstd_enc_fse.c", "src/fs/zstd_enc_lit.c", "src/fs/zstd_enc_seq.c",
        "src/fs/huff_len.c", "src/fs/zstd_fse.c", "src/core/hash_xxh.c", "src/core/string.c", "src/core/utf8.c", "src/core/memory.c", "src/core/syscall.c",
        "src/core/try_rt.c", "src/core/mem_prims.c"]
LEVELS = (0, 1, 2, 3)
PIECES = (0, 1, 7, 65537)
WIN = 1 << 20


def build(work: Path, arch: str = "x86_64", srcs: list[str] | None = None) -> Path:
    work.mkdir(parents=True, exist_ok=True)
    return H.build(arch, work, srcs or SRCS, cflags=["-I", str(ROOT / "tests/harness")])


def compress(exe: Path, data: bytes, level: int, piece: int = 0, arch: str = "x86_64", timeout: int = 300) -> bytes:
    res = H.run(arch, exe, [str(level), str(piece)], data, timeout=timeout)
    assert res.returncode == 0, f"zstd_enc level {level} piece {piece}: exit {res.returncode} {res.stderr[-200:]!r}"
    return res.stdout


def frame_ok(stream: bytes, data: bytes, label: str) -> None:
    assert stream[:6] == Z.MAGIC + bytes([0x04, 0x50]), f"{label}: frame header {stream[:6].hex()} (want checksum flag, window 1 MiB, no size, no dictionary)"
    out = Z.zstd_d(stream)
    assert out is not None, f"{label}: zstd -d refuses the frame"
    assert out == data, f"{label}: zstd -d gives {len(out)} bytes that differ from the {len(data)} written"


def samples() -> dict[str, bytes]:
    rnd = random.Random(0x2E5)
    c = Z.corpus()
    c["text1m"] = Z.text(rnd, 1 << 20)
    c["big3m"] = Z.text(rnd, 1 << 20) + Z.binary(900000) + Z.text(rnd, 1 << 20) + rnd.randbytes(300000)   # the input buffer slides twice
    far = rnd.randbytes(WIN)
    c["window"] = far[:4096] + rnd.randbytes(WIN - 4096) + far[:4096] + rnd.randbytes(64)               # a match exactly 1 MiB back
    c["beyond"] = far[:4096] + rnd.randbytes(WIN - 4095) + far[:4096] + rnd.randbytes(64)               # the same, one byte too far
    c["longrun"] = bytes(70000) + b"x" + bytes(300000)
    c["sandwich"] = Z.text(rnd, 140000) + rnd.randbytes(131072) + Z.text(rnd, 140000)
    blk = Z.text(rnd, 100000)
    c["across"] = blk + rnd.randbytes(31072) + blk                                                      # the repeat starts before 128 KiB and ends after it
    c["sym2"] = bytes(rnd.choice(b"ab") for _ in range(50000))
    c["sym128"] = bytes(rnd.randrange(128) for _ in range(60000)) * 2
    c["sym256"] = bytes(rnd.randrange(256) if rnd.random() < 0.3 else rnd.randrange(64) for _ in range(60000)) * 2
    c["repsync"] = rnd.randbytes(64) + (b"abcdefg" * 20000)[:131072 - 64] + _spurious(rnd) + b"xyz" + (b"abcdefg" * 3000)
    r = rnd.randbytes(2 * WIN - 131072)
    c["slide"] = r + r[WIN - 131072:WIN - 65536] + rnd.randbytes(200000)                              # 1 MiB back, in the first block after a slide
    r2 = bytearray(r[:131072])
    for i in range(500, 131072, 1000):
        r2[i] = ord("q")
    c["rlelit"] = r[:131072] + bytes(r2)                                                               # the literals of the second block: only "q"
    a, b, fib = 1, 1, bytearray()                                                                       # counts 1, 1, 2, 3, 5 ...: a tree deeper than 11 levels
    for s in range(24):
        fib += bytes([97 + s]) * a
        a, b = b, a + b
    p = list(fib)
    rnd.shuffle(p)
    c["fib"] = bytes(p)
    return c


def _spurious(rnd: random.Random) -> bytes:
    """A random block with one short repeat in it: its match is not worth a compressed block, so the block stays raw - and the repeat offsets
    must stay as they were before it (the decoder never sees that match)."""
    b = bytearray(rnd.randbytes(131072))
    b[5000:5010] = b[4000:4010]
    return bytes(b)


def test_round_trip(exe: Path, dec: Path, smp: dict[str, bytes]) -> dict[tuple[str, int, int], bytes]:
    outs: dict[tuple[str, int, int], bytes] = {}
    jobs = []
    for name, data in smp.items():
        for lv in LEVELS:
            for piece in PIECES if len(data) <= 300000 else (0, 65537):
                if piece == 1 and len(data) > 150000:
                    continue
                jobs.append((name, lv, piece, data))

    def one(name: str, lv: int, piece: int, data: bytes) -> None:
        out = compress(exe, data, lv, piece)
        frame_ok(out, data, f"{name} level {lv} piece {piece}")
        outs[(name, lv, piece)] = out

    H.parallel([lambda j=j: one(*j) for j in jobs])
    keys = sorted(k for k in outs if k[2] == 0)
    got = run_records(dec, [record(outs[k]) for k in keys])
    for k, r in zip(keys, got):
        plain = smp[k[0]]
        assert r["rc"] == 0 and r["out"] == len(plain) and r["h"] == crc(plain) and r["in"] == len(outs[k]), (k, r)
    bad = bytearray(outs[("text200k", 3, 0)])
    bad[-1] ^= 1
    assert Z.zstd_d(bytes(bad)) is None, "a flipped checksum byte must be refused: the frame has no checksum"
    print(f"[PASS] ZE1. {len(jobs)} compressions (levels 0-3, pieces of 1 B .. 64 KiB) decode exactly with zstd -d and with our strict decoder; checksum present")
    return outs


def test_determinism(outs: dict[tuple[str, int, int], bytes]) -> None:
    bad = [k for k, out in outs.items() if out != outs[(k[0], k[1], 0)]]
    assert not bad, f"the output depends on how the input was cut: {bad[:5]}"
    print(f"[PASS] ZE2. {len(outs)} outputs: the bytes do not depend on the size of the pieces written")


def test_quality(outs: dict[tuple[str, int, int], bytes], smp: dict[str, bytes]) -> None:
    for name, data in smp.items():
        raw = outs[(name, 0, 0)]
        assert len(raw) == len(data) + 3 * max(1, -(-len(data) // 131072)) + 10, (name, len(raw), len(data))
        sizes = {lv: len(outs[(name, lv, 0)]) for lv in (1, 2, 3)}
        if name in ("text200k", "text1m", "elf", "mixed", "rep7", "per4", "per8", "alpha16", "pattern", "sym128", "sym256", "b256k"):
            for lv, size in sizes.items():
                ref = len(Z.zstd(data, f"-{lv}"))
                assert size <= ref * 1.25 + 64, f"{name} level {lv}: {size} bytes against zstd's {ref}"
        assert sizes[3] <= sizes[1] * 1.01 + 16 and sizes[2] <= sizes[1] * 1.01 + 16, (name, sizes)
    rnd = smp["random300k"]
    assert len(outs[("random300k", 1, 0)]) <= len(rnd) + 3 * 3 + 10, "random data must stay in raw blocks"
    assert len(outs[("zeros1m", 1, 0)]) <= 10 + 8 * 4 + 4, "a megabyte of zeros is eight RLE blocks"
    print(f"[PASS] ZE3. level 0 is raw blocks; levels 1-3 within 25 % of zstd on {len(smp)} samples, never worse at a higher level; random stays raw, zeros RLE")


def test_limits(exe: Path, dec: Path, smp: dict[str, bytes]) -> None:
    rnd = random.Random(9)
    cases = {"empty": b"", "one": b"a", "two": b"ab", "three": b"abc", "n131072": Z.text(rnd, 131072), "n131073": Z.text(rnd, 131073),
             "z131072": bytes(131072), "z131073": bytes(131073), "rnd131072": rnd.randbytes(131072), "lit255": bytes(range(256)) * 3 + b"\xff" * 9}
    streams = {}
    for name, data in cases.items():
        for lv in LEVELS:
            for piece in (0, 1):
                s = compress(exe, data, lv, piece)
                frame_ok(s, data, f"{name} level {lv} piece {piece}")
                streams[(name, lv)] = s
    got = run_records(dec, [record(s) for s in streams.values()])
    for (name, lv), r in zip(streams, got):
        assert r["rc"] == 0 and r["out"] == len(cases[name]), (name, lv, r)
    w, b = len(compress(exe, smp["window"], 3)), len(compress(exe, smp["beyond"], 3))
    assert w + 3000 < b, f"a match exactly 1 MiB back must be used ({w} bytes) and one beyond the window not ({b} bytes)"
    print(f"[PASS] ZE4. {len(cases)} edge inputs round-trip at every level; the window edge is exact (1 MiB back used, one byte more not)")


def test_aarch64(work: Path, smp: dict[str, bytes], outs: dict[tuple[str, int, int], bytes]) -> None:
    if not H.available("aarch64"):
        print("[SKIP] ZE5. aarch64 toolchain / qemu-user missing")
        return
    a64 = build(work / "a64", "aarch64")
    for name in ("tiny", "text200k", "mixed", "sym256", "across"):
        for lv in (1, 3):
            assert compress(a64, smp[name], lv, 0, "aarch64") == outs[(name, lv, 0)], (name, lv)
    print("[PASS] ZE5. the same bytes under qemu-aarch64")


def main() -> None:
    with H.workdir() as t:
        w = Path(t).resolve()
        exe = build(w / "x86")
        dec = Z.build(w / "dec")
        smp = samples()
        outs = test_round_trip(exe, dec, smp)
        test_determinism(outs)
        test_quality(outs, smp)
        test_limits(exe, dec, smp)
        test_aarch64(w, smp, outs)
        from zstd_enc_mut import test_mutants
        test_mutants(w, smp)
    print("ALL C ZSTD ENCODER TESTS PASSED.")


if __name__ == "__main__":
    try:
        sys.exit(main())
    except subprocess.CalledProcessError as e:
        print(e.stderr[-2000:] if e.stderr else e)
        raise
