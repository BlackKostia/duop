#!/usr/bin/env python3
"""The tar parser fed in pieces (src/fs/arc_tar.c arc_tar_stream_new / _feed / _end) against arc_tar_parse on the whole data: the background open
indexes a compressed tar while decoding it (docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 9), so both must give the same index and report.

TS1 the fixture tars (ustar, GNU, PAX, base-256, links, devices, many members, an empty one, garbage behind the end): identical, whole or in pieces of
    1 byte, of random sizes up to 70000
TS2 damage: every cut at and around each 512-byte boundary, flipped header bytes, oversized sizes, a cut or bad PAX payload - identical index, report
    and result (-EINVAL for a first header that is no tar)
TS3 qemu-aarch64 gives the same;  TS4 mutation check
"""

import io
import random
import struct
import subprocess
import sys
import tarfile
from pathlib import Path

import c_harness as H
from archive_fixtures import Expect, build_corpus, payload, tar_base256, tar_bytes

ROOT = H.ROOT
SRCS = ["tests/harness/tarstream_cli.c", "src/fs/arc_tar.c", "src/fs/arc_index.c", "src/core/string.c", "src/core/utf8.c", "src/core/memory.c",
        "src/core/syscall.c", "src/core/try_rt.c", "src/core/mem_prims.c"]


def build(work: Path, arch: str = "x86_64", srcs: list[str] | None = None) -> Path:
    work.mkdir(parents=True, exist_ok=True)
    return H.build(arch, work, srcs or SRCS, cflags=["-I", str(ROOT / "tests/harness")])


def rec(data: bytes, seed: int) -> bytes:
    return struct.pack("<II", seed, len(data)) + data


def run(exe: Path, recs: list[bytes], arch: str = "x86_64", timeout: float = 300) -> list[tuple[list[str], list[str]]]:
    res = H.run(arch, exe, [], b"".join(recs), timeout=timeout)
    assert res.returncode == 0, (res.returncode, res.stderr[-300:])
    out, cur = [], None
    for ln in res.stdout.decode(errors="backslashreplace").splitlines():
        if ln.startswith("A "):
            cur = ([ln], [])
            out.append(cur)
            side = 0
        elif ln.startswith("S "):
            side = 1
            cur[1].append(ln)
        else:
            cur[side].append(ln)
    assert len(out) == len(recs), (len(out), len(recs))
    return out


def same(exe: Path, recs: list[bytes], what: str) -> int:
    for k, (a, s) in enumerate(run(exe, recs)):
        a0, s0 = a[0][2:], s[0][2:]
        assert a0 == s0 and a[1:] == s[1:], (what, k, a[:3], s[:3])
    return len(recs)


def tars(work: Path) -> dict[str, bytes]:
    fx = build_corpus(work / "corpus", many=300)
    out = {n: f.path.read_bytes() for n, f in fx.items() if f.fmt == "tar"}
    long = "d/" + "n" * 180 + "/f.txt"
    ents = [Expect("a/", "dir"), Expect(long, data=b"long\n"), Expect("ln", "symlink", link="l" * 150), Expect("big.bin", data=payload(3, 70000))]
    out["pax"] = tar_bytes(ents, tarfile.PAX_FORMAT)
    out["gnu"] = tar_bytes(ents, tarfile.GNU_FORMAT)
    out["ustar"] = tar_bytes([Expect("x.txt", data=b"x"), Expect("dir/", "dir")], tarfile.USTAR_FORMAT)
    out["b256"] = tar_base256([Expect("b.bin", data=payload(4, 3000))])
    bio = io.BytesIO()
    with tarfile.open(fileobj=bio, mode="w", format=tarfile.GNU_FORMAT) as t:
        for kind, name in ((tarfile.CHRTYPE, "chr"), (tarfile.FIFOTYPE, "fifo"), (tarfile.LNKTYPE, "hard")):
            ti = tarfile.TarInfo(name)
            ti.type = kind
            ti.linkname = "x" if kind == tarfile.LNKTYPE else ""
            t.addfile(ti)
        ti = tarfile.TarInfo("pax-mtime")
        ti.pax_headers = {"mtime": "1700000000.5", "path": "renamed-by-pax"}
        t.addfile(ti)
    out["special"] = bio.getvalue()
    ti = tarfile.TarInfo("pax-size.bin")                                   # the ustar size says 0, the PAX record says 100: the record wins
    ti.size = 0
    ti.pax_headers = {"size": "100"}
    out["pax-size"] = ti.tobuf(tarfile.PAX_FORMAT) + payload(6, 100) + bytes(412) + bytes(1024)
    out["empty"] = b""
    out["endonly"] = bytes(1024)
    out["garbage-behind"] = tar_bytes([Expect("g.txt", data=b"g")]) + b"not a tar at all" * 40
    return out


def damaged(rnd: random.Random, name: str, data: bytes) -> list[bytes]:
    out = []
    for b in range(0, min(len(data), 8192), 512):
        for d in (0, 1, 100, 511, 512 + 7):
            if b + d < len(data):
                out.append(data[: b + d])
    for _ in range(40):
        x = bytearray(data)
        pos = 512 * rnd.randrange(max(1, len(data) // 512)) + rnd.choice((0, 100, 124, 135, 148, 156, 157, 257, 345, rnd.randrange(512)))
        if pos < len(x):
            x[pos] ^= 1 << rnd.randrange(8)
            out.append(bytes(x))
    if len(data) >= 1024:                                                   # a size field claiming more than there is (checksum fixed up)
        x = bytearray(data)
        x[124:136] = b"77777777777\0"
        x[148:156] = b"        "
        x[148:156] = b"%06o\0 " % sum(x[:512])
        out.append(bytes(x))
    return out


def test_whole_and_pieces(exe: Path, corpus: dict[str, bytes]) -> None:
    recs = [rec(d, seed) for d in corpus.values() for seed in (0, 2, 3, 4)]
    recs += [rec(d, 1) for d in corpus.values() if len(d) < 200000]
    n = same(exe, recs, "TS1")
    print(f"[PASS] TS1. {len(corpus)} tars (ustar, GNU, PAX, base-256, specials, 300 members, empty, garbage behind): {n} runs, whole and in pieces "
          "of 1 byte or random sizes, give arc_tar_parse's index and report")


def test_damage(exe: Path, corpus: dict[str, bytes]) -> None:
    rnd = random.Random(0x7A5)
    recs = []
    for name in ("pax", "gnu", "ustar", "b256", "special", "pax-size", "garbage-behind", *[n for n in corpus if n.startswith("tree")][:3]):
        for k, d in enumerate(damaged(rnd, name, corpus[name])):
            recs.append(rec(d, 2 + k % 5))
    rs = run(exe, recs)
    bad = sum(1 for a, _ in rs if " r=-22 " in a[0] + " ")
    for k, (a, s) in enumerate(rs):
        assert a[0][2:] == s[0][2:] and a[1:] == s[1:], ("TS2", k, a[:3], s[:3])
    assert bad > 0 and any(" d=1 " in a[0] for a, _ in rs)
    print(f"[PASS] TS2. {len(recs)} damaged tars (cuts around every header, flipped header bytes, an oversized size): the same index, report and result "
          f"({bad} are no tar at all)")


def main() -> None:
    with H.workdir() as d:
        w = Path(d).resolve()
        exe = build(w / "x86")
        corpus = tars(w)
        test_whole_and_pieces(exe, corpus)
        test_damage(exe, corpus)
        if H.available("aarch64"):
            a64 = build(w / "a64", "aarch64")
            recs = [rec(d, 3) for d in list(corpus.values())[:12]]
            assert run(a64, recs, "aarch64", 600) == run(exe, recs), "aarch64 differs"
            print("[PASS] TS3. qemu-aarch64 gives the same")
        else:
            print("[SKIP] TS3: aarch64 toolchain/qemu not installed")
        from tarstream_mut import test_mutants
        test_mutants(w, corpus)
    print("ALL C TAR STREAM TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
