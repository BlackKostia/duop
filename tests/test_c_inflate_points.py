#!/usr/bin/env python3
"""Access points of a gzip stream (src/fs/inflate_stream.c inflate_stream_points / inflate_resume, src/fs/gzip_dec.c gzip_decode_points /
gzip_resume): the random access of the archive index cache (docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 9).

IP1 every block boundary after the first output is a point (bit position, output position, the last 32 KiB): levels 0 / 1 / 6 / 9, gzip(1),
    sizes up to 5 MiB, several members; resuming at any point gives exactly the rest of the data
IP2 the hook changes nothing: rc, consumed, produced and the CRC equal plain gzip_decode, also for damaged streams
IP3 a resume honours max_out exactly (-EFBIG after max_out bytes) and a stream cut behind a point is -EINVAL
IP4 qemu-aarch64 gives the same points and resumes
IP5 mutation check of the new code
"""

import gzip
import random
import shutil
import subprocess
import sys
import zlib
from pathlib import Path

import c_harness as H
from archive_fixtures import payload

ROOT = H.ROOT
SRCS = ["tests/harness/inflate_points_cli.c", "src/fs/gzip_dec.c", "src/fs/inflate_stream.c", "src/core/hash.c", "src/core/string.c", "src/core/utf8.c",
        "src/core/memory.c", "src/core/syscall.c", "src/core/try_rt.c", "src/core/mem_prims.c"]


def build(work: Path, arch: str = "x86_64", srcs: list[str] | None = None) -> Path:
    work.mkdir(parents=True, exist_ok=True)
    return H.build(arch, work, srcs or SRCS, cflags=["-I", str(ROOT / "tests/harness")])


def run(exe: Path, stream: bytes, *args: str, arch: str = "x86_64", timeout: float = 120) -> list[str]:
    res = H.run(arch, exe, list(args), stream, timeout=timeout)
    assert res.returncode == 0, (res.returncode, res.stderr[-300:])
    return res.stdout.decode().splitlines()


def fields(line: str) -> dict[str, int]:
    return {k: int(v) for k, v in (kv.split("=") for kv in line.split()[1:] if "=" in kv)}


def streams() -> dict[str, tuple[bytes, bytes]]:
    rnd = random.Random(0x1A)
    text = b"".join(b"line %d of some text with words %d\n" % (i, rnd.randrange(10**6)) for i in range(60000))
    data = {"text": text, "payload": payload(5, 3 << 20), "random": rnd.randbytes(400000), "zeros": bytes(5 << 20), "tiny": b"hello\n"}
    out = {}
    for name, d in data.items():
        for lv in (0, 1, 6, 9):
            out[f"{name}-{lv}"] = (d, gzip.compress(d, lv, mtime=0))
    two = data["text"][:200000], data["payload"][:300000]
    out["members"] = (two[0] + two[1], gzip.compress(two[0], 6, mtime=0) + gzip.compress(two[1], 1, mtime=0))
    if shutil.which("gzip"):
        d = data["payload"][:2 << 20]
        out["gzip-cli"] = (d, subprocess.run(["gzip", "-c", "-6"], input=d, capture_output=True, check=True).stdout)
    return out


def check_points(name: str, plain: bytes, out: list[str]) -> int:
    pts = [fields(ln) for ln in out if ln.startswith("P ")]
    done = fields(next(ln for ln in out if ln.startswith("D ")))
    res = [fields(ln) for ln in out if ln.startswith("R ")]
    assert done["rc"] == 0 and done["out"] == len(plain) and done["h"] == zlib.crc32(plain), (name, done)
    assert len(res) == len(pts), (name, len(res), len(pts))
    last = 0
    for p, r in zip(pts, res):
        assert last < p["out"] <= len(plain), (name, p)
        last = p["out"]
        assert 0 < p["n"] <= min(32768, p["out"]) and p["w"] == zlib.crc32(plain[p["out"] - p["n"]:p["out"]]), (name, p)
        assert p["n"] == min(32768, p["out"]) or name == "members", (name, p)                     # less only near the start of a later member
        assert r["rc"] == 0 and r["out"] == len(plain) - p["out"] and r["h"] == zlib.crc32(plain[p["out"]:]), (name, p, r)
    return len(pts)


def test_points(exe: Path, cases: dict[str, tuple[bytes, bytes]]) -> None:
    total = 0
    for name, (plain, gz) in cases.items():
        total += check_points(name, plain, run(exe, gz, "all"))
    assert total > 300, total
    print(f"[PASS] IP1. {len(cases)} gzip streams (levels 0 / 1 / 6 / 9, gzip(1), two members): {total} points, each resumes to exactly the rest")


def test_same(exe: Path, cases: dict[str, tuple[bytes, bytes]]) -> None:
    rnd = random.Random(7)
    pick = [gz for _, gz in list(cases.values())[::3]]
    damaged = []
    for gz in pick:
        b = bytearray(gz)
        for _ in range(3):
            b[rnd.randrange(10, len(b))] ^= 1 << rnd.randrange(8)
        damaged += [bytes(b), gz[: len(gz) // 2], gz + b"\x1f\x8b"]
    for gz in pick + damaged:
        a = next(ln for ln in run(exe, gz, "all") if ln.startswith("D "))
        b = next(ln for ln in run(exe, gz, "plain") if ln.startswith("D "))
        assert a == b, (a, b)
    print(f"[PASS] IP2. the point hook changes nothing: {len(pick) + len(damaged)} streams (a third damaged) decode as gzip_decode does")


def test_limits(exe: Path, cases: dict[str, tuple[bytes, bytes]]) -> None:
    plain, gz = cases["text-6"]
    out = run(exe, gz, "max", "1000")
    pts = [fields(ln) for ln in out if ln.startswith("P ")]
    for p, r in zip(pts, [fields(ln) for ln in out if ln.startswith("R ")]):
        rest = len(plain) - p["out"]
        if rest > 1000:
            assert r["rc"] == -27 and r["out"] == 1000 and r["h"] == zlib.crc32(plain[p["out"]:p["out"] + 1000]), (p, r)
        else:
            assert r["rc"] == 0 and r["out"] == rest, (p, r)
    cut = len(gz) // 2
    out = run(exe, gz, "cut", str(cut))
    pts = [fields(ln) for ln in out if ln.startswith("P ")]
    for p, r in zip(pts, [fields(ln) for ln in out if ln.startswith("R ")]):
        if p["in"] // 8 < cut - 16:
            assert r["rc"] == -22, (p, r)
    print("[PASS] IP3. a resume stops at max_out exactly (-EFBIG), a stream cut behind the point is -EINVAL")


def main() -> None:
    with H.workdir() as d:
        w = Path(d).resolve()
        exe = build(w / "x86")
        cases = streams()
        test_points(exe, cases)
        test_same(exe, cases)
        test_limits(exe, cases)
        if H.available("aarch64"):
            a64 = build(w / "a64", "aarch64")
            for name in ("text-6", "members", "payload-1"):
                assert run(a64, cases[name][1], "all", arch="aarch64", timeout=600) == run(exe, cases[name][1], "all"), name
            print("[PASS] IP4. qemu-aarch64 gives the same points and resumes")
        else:
            print("[SKIP] IP4: aarch64 toolchain/qemu not installed")
        from inflate_points_mut import test_mutants
        test_mutants(w, cases)
    print("ALL C INFLATE POINTS TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
