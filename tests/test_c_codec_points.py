#!/usr/bin/env python3
"""Access points of xz, bzip2 and zstd (src/fs/xz_dec.c xz_decode_points / xz_resume, src/fs/bzip2_dec.c bzip2_decode_points / bzip2_resume,
src/fs/zstd_dec.c zstd_decode_points / zstd_resume): the random access of the archive index cache for .tar.xz, .tar.bz2 and .tar.zst (docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 9). Blocks of both formats start afresh
(an xz block resets the LZMA2 dictionary and the filters, a bzip2 block is its own Burrows-Wheeler block), so a point is a position, no history.

CP1 xz: every block after the first output byte is a point (aux = the check id): xz(1) with 64 KiB blocks, every check type, a BCJ filter, two streams
    with padding; resuming at any point gives exactly the rest; a single-block file has no point
CP2 bzip2: every block is a point (aux = the level): levels 1 / 9, two streams; resuming gives exactly the rest
CP6 zstd: every frame is a point: joined frames, empty and skippable ones between them, pzstd; resuming gives exactly the rest; one frame has none
CP3 the hook changes nothing (also for damaged streams); a resume honours max_out exactly; a stream cut behind the point is -EINVAL
CP4 qemu-aarch64 gives the same;  CP5 mutation check
"""

import bz2
import lzma
import random
import shutil
import subprocess
import sys
import zlib
from pathlib import Path

import c_harness as H
from archive_fixtures import payload

ROOT = H.ROOT
SRCS = ["tests/harness/codec_points_cli.c", "src/fs/xz_dec.c", "src/fs/xz_filter.c", "src/fs/lzma2_dec.c", "src/fs/lzma_dec.c", "src/fs/bzip2_dec.c",
        "src/fs/zstd_dec.c", "src/fs/zstd_fse.c", "src/fs/zstd_huf.c", "src/fs/zstd_seq.c", "src/core/hash_xxh.c",
        "src/core/hash.c", "src/core/hash_crc64.c", "src/core/string.c", "src/core/utf8.c", "src/core/memory.c", "src/core/syscall.c", "src/core/try_rt.c",
        "src/core/mem_prims.c"]


def build(work: Path, arch: str = "x86_64", srcs: list[str] | None = None) -> Path:
    work.mkdir(parents=True, exist_ok=True)
    return H.build(arch, work, srcs or SRCS, cflags=["-I", str(ROOT / "tests/harness")])


def run(exe: Path, codec: str, stream: bytes, *args: str, arch: str = "x86_64", timeout: float = 300) -> list[str]:
    res = H.run(arch, exe, [codec, *args], stream, timeout=timeout)
    assert res.returncode == 0, (res.returncode, res.stderr[-300:])
    return res.stdout.decode().splitlines()


def fields(line: str) -> dict[str, int]:
    return {k: int(v) for k, v in (kv.split("=") for kv in line.split()[1:] if "=" in kv)}


def xz_cli(data: bytes, *args: str) -> bytes:
    return subprocess.run(["xz", "-q", "-c", *args], input=data, capture_output=True, check=True).stdout


def zst(data: bytes, *args: str) -> bytes:
    return subprocess.run(["zstd", "-q", "-c", *args], input=data, capture_output=True, check=True).stdout


def zstd_cases(data: bytes) -> dict[str, tuple[str, bytes, bytes]]:
    if not shutil.which("zstd"):
        return {}
    cuts = [0, 70000, 70001, 200000, 330000, 400000, len(data)]
    parts = [data[a:b] for a, b in zip(cuts, cuts[1:])]
    skip = (0x184D2A53).to_bytes(4, "little") + (9).to_bytes(4, "little") + b"skip this"
    mixed = [zst(p, f"-{1 + 3 * i}", "--check" if i % 2 else "--no-check") for i, p in enumerate(parts)]
    out = {"zst-frames": ("zst", data, b"".join(mixed)), "zst-single": ("zst", data, zst(data, "-3")),
           "zst-skip": ("zst", data, skip + mixed[0] + zst(b"") + skip + skip + b"".join(mixed[1:]) + skip)}
    if shutil.which("pzstd"):
        big = data * 12                                               # pzstd cuts the input into frames of a few MiB
        out["zst-pzstd"] = ("zst", big, subprocess.run(["pzstd", "-q", "-c", "-1", "-p", "4"], input=big, capture_output=True, check=True).stdout)
    return out


def corpus() -> dict[str, tuple[str, bytes, bytes]]:
    """name -> (codec, plain, stream)"""
    rnd = random.Random(0xC0DE)
    text = b"".join(b"%d words of text %d\n" % (i, rnd.randrange(10**6)) for i in range(16000))   # ~300 KB: every point is resumed to the end
    data = payload(11, 300000) + text
    out = {}
    if shutil.which("xz"):
        for chk in ("crc32", "crc64", "sha256", "none"):
            out[f"xz-{chk}"] = ("xz", data, xz_cli(data, "-6", "-T1", "--block-size=65536", f"--check={chk}"))
        out["xz-bcj"] = ("xz", data, xz_cli(data, "--x86", "--lzma2=preset=1", "--block-size=100000"))
        a, b = data[:300000], data[300000:]
        out["xz-streams"] = ("xz", data, xz_cli(a, "-1", "--block-size=50000") + bytes(4) + xz_cli(b, "-1", "--block-size=70000"))
    out["xz-single"] = ("xz", data, lzma.compress(data, preset=1))
    out["bz2-1"] = ("bz2", data, bz2.compress(data, 1))
    out["bz2-9"] = ("bz2", data + data, bz2.compress(data + data, 9))
    out["bz2-streams"] = ("bz2", data, bz2.compress(data[:250000], 1) + bz2.compress(data[250000:], 2))
    return out | zstd_cases(data)


def check(name: str, plain: bytes, out: list[str], want_aux: int | None) -> int:
    pts = [fields(ln) for ln in out if ln.startswith("P ")]
    done = fields(next(ln for ln in out if ln.startswith("D ")))
    res = [fields(ln) for ln in out if ln.startswith("R ")]
    assert done["rc"] == 0 and done["out"] == len(plain) and done["h"] == zlib.crc32(plain), (name, done)
    assert len(res) == len(pts) and not any(" ring" in ln for ln in out), name
    last = 0
    for p, r in zip(pts, res):
        assert (last <= p["out"] if name == "zst-skip" else last < p["out"]) and p["out"] < len(plain), (name, p)   # an empty frame repeats a position
        last = p["out"]
        assert want_aux is None or p["aux"] == want_aux, (name, p)
        assert r["rc"] == 0 and r["out"] == len(plain) - p["out"] and r["h"] == zlib.crc32(plain[p["out"]:]), (name, p, r)
    return len(pts)


def test_points(exe: Path, cases: dict[str, tuple[str, bytes, bytes]]) -> None:
    aux = {"xz-crc32": 1, "xz-crc64": 4, "xz-sha256": 10, "xz-none": 0, "bz2-1": 1, "bz2-9": 9} | {k: 0 for k in cases if k.startswith("zst")}
    counts = {name: check(name, plain, run(exe, codec, st, "all"), aux.get(name)) for name, (codec, plain, st) in cases.items()}
    assert all((v == 0) == k.endswith("-single") for k, v in counts.items()), counts
    xz_n = sum(v for k, v in counts.items() if k.startswith("xz"))
    bz_n = sum(v for k, v in counts.items() if k.startswith("bz2"))
    print(f"[PASS] CP1. xz: {xz_n} block points (every check type, BCJ, two streams; aux = the check id), each resumes to exactly the rest; "
          "a single-block file has none")
    print(f"[PASS] CP2. bzip2: {bz_n} block points (levels 1 / 9, two streams; aux = the level), each resumes to exactly the rest")
    if "zst-frames" in cases:
        assert counts["zst-frames"] == 5 and counts["zst-skip"] == 6, counts
        print(f"[PASS] CP6. zstd: {sum(v for k, v in counts.items() if k.startswith('zst'))} frame points (joined, empty and skippable frames, pzstd), each "
              "resumes to exactly the rest; a single frame has none")


def test_same_and_limits(exe: Path, cases: dict[str, tuple[str, bytes, bytes]]) -> None:
    rnd = random.Random(3)
    n = 0
    for name, (codec, plain, st) in cases.items():
        variants = [st, st[: len(st) * 2 // 3]]
        b = bytearray(st)
        b[rnd.randrange(64, len(b))] ^= 0x10
        variants.append(bytes(b))
        for v in variants:
            a = next(ln for ln in run(exe, codec, v, "all") if ln.startswith("D "))
            assert a == next(ln for ln in run(exe, codec, v, "plain") if ln.startswith("D ")), (name, a)
            n += 1
        out = run(exe, codec, st, "max", "5000")
        for p, r in zip([fields(ln) for ln in out if ln.startswith("P ")], [fields(ln) for ln in out if ln.startswith("R ")]):
            rest = len(plain) - p["out"]
            assert (r["rc"], r["out"]) == ((-27, 5000) if rest > 5000 else (0, rest)), (name, p, r)
        cut = len(st) // 2
        out = run(exe, codec, st, "cut", str(cut))
        for p, r in zip([fields(ln) for ln in out if ln.startswith("P ")], [fields(ln) for ln in out if ln.startswith("R ")]):
            if p["in"] // 8 < cut - 64:
                assert r["rc"] == -22, (name, p, r)
    for name, delta, what in (("xz-crc32", ("aux", "1"), "another check id"), ("xz-crc64", ("bit", "4"), "half a byte"), ("bz2-1", ("bit", "1"), "a bit off"),
                              ("zst-frames", ("bit", "4"), "half a byte"), ("zst-skip", ("bit", "8"), "a byte off")):
        if name not in cases:
            continue
        codec, _, st = cases[name]
        rs = [fields(ln) for ln in run(exe, codec, st, *delta) if ln.startswith("R ")]
        assert rs and all(r["rc"] in (-22, -74) for r in rs), (name, what, rs[:3])
    print(f"[PASS] CP3. the hook changes nothing on {n} streams (a third damaged, a third cut); resumes stop at max_out exactly, are -EINVAL on a cut stream "
          "and refuse a point with another check id or a bit off")


def main() -> None:
    with H.workdir() as d:
        w = Path(d).resolve()
        exe = build(w / "x86")
        cases = corpus()
        test_points(exe, cases)
        test_same_and_limits(exe, cases)
        if H.available("aarch64"):
            a64 = build(w / "a64", "aarch64")
            for name in [k for k in ("xz-crc64", "xz-streams", "bz2-1", "zst-skip") if k in cases]:
                codec, _, st = cases[name]
                assert run(a64, codec, st, "all", arch="aarch64", timeout=900) == run(exe, codec, st, "all"), name
            print("[PASS] CP4. qemu-aarch64 gives the same points and resumes")
        else:
            print("[SKIP] CP4: aarch64 toolchain/qemu not installed")
        from codec_points_mut import test_mutants
        test_mutants(w, cases)
    print("ALL C CODEC POINTS TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
