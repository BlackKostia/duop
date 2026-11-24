#!/usr/bin/env python3
"""src/fs/lzma_alone.c (+ lzma_dec.c): LZMA1 - the .lzma file and zip method 14 - against liblzma (Python's lzma) and 7-Zip
(docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 4).

LA1 liblzma .lzma files (unknown size + end marker): presets, dictionaries from 4 KiB, every lc / lp / pb corner with lc + lp <= 4, empty / raw / zero /
    repeating data: exact bytes, CRC and length
LA2 a known size: with the end marker (liblzma) and without it (a literal-only encoder, as 7-Zip and lzma-utils write them), empty included
LA3 zip method 14: the data Python writes (end marker) and the data 7-Zip writes (none): exact bytes against the size the entry states
LA4 every proper prefix of small files is -EINVAL, never success;  LA5 differential fuzz: flipped / rewritten / cut files are accepted exactly when
    liblzma accepts them, with the same bytes
LA6 limits and errors: max_out exact (-EFBIG), a sink error passes, a bad props byte -EINVAL, lc + lp > 4 and a dictionary beyond the limit -EOPNOTSUPP,
    a wrong size, trailing bytes, a missing end marker -EINVAL
LA7 aarch64 (qemu-user) gives the x86_64 results;  LA8 mutation check (tests/lzma_mut.py)
"""

import io
import lzma
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

import c_harness as H
from lzma_support import UNKNOWN, alone, build, header, lit_file, literals, plains, with_size, zip_lzma_members
from test_c_inflate_stream import ECANCELED, EFBIG, EINVAL, crc, record, run as run_records
from xz_support import mutations

EOPNOTSUPP = -95


def ok(r: dict, plain: bytes, stream: bytes, what: str) -> None:
    assert r["rc"] == 0 and r["out"] == len(plain) and r["h"] == crc(plain) and r["in"] == len(stream), (what, len(plain), len(stream), r)


def samples() -> list[tuple[str, bytes, bytes]]:
    out = []
    opts = [{}, dict(preset=0), dict(preset=9), dict(dict_size=4096), dict(lc=0, lp=4, pb=0), dict(lc=4, lp=0, pb=4), dict(lc=1, lp=2, pb=1, mode=lzma.MODE_FAST),
            dict(lc=2, lp=1, pb=2, nice_len=273, depth=1000), dict(dict_size=1 << 24, lc=3, lp=0, pb=0)]
    for name, plain in plains().items():
        for o in opts if len(plain) <= 300000 else opts[:2]:
            out.append((f"{name} {sorted(o.items())}", plain, alone(plain, **o)))
    return out


def test_valid(exe: Path, smp: list[tuple[str, bytes, bytes]]) -> None:
    got = run_records(exe, [record(s) for _, _, s in smp])
    for (label, plain, s), r in zip(smp, got):
        ok(r, plain, s, label)
    print(f"[PASS] LA1. {len(smp)} .lzma files from liblzma (presets, dictionaries, lc / lp / pb): exact bytes, CRC and length")


def test_known_size(exe: Path, smp: list[tuple[str, bytes, bytes]]) -> None:
    rnd = random.Random(5)
    recs, want = [], []
    for label, plain, s in smp[::7]:
        recs.append(record(with_size(s, len(plain))))                                     # known size, end marker kept
        want.append((plain, with_size(s, len(plain))))
    for lc, lp, pb in ((3, 0, 2), (0, 0, 0), (4, 0, 4), (0, 4, 0), (1, 3, 1), (2, 2, 3), (3, 1, 0)):
        for plain in (b"", b"a", bytes(rnd.randrange(256) for _ in range(5000)), b"abcabcabc" * 500, bytes(70000)):
            f = lit_file(plain, lc, lp, pb)                                              # known size, no end marker
            recs.append(record(f))
            want.append((plain, f))
    got = run_records(exe, recs)
    for (plain, f), r in zip(want, got):
        ok(r, plain, f, "known size")
    got = run_records(exe, [record(lit_file(b"abc" * 99, known=False)), record(with_size(alone(b"abc" * 99), 5 * 99 + 7)), record(with_size(alone(b"abc" * 99), 3 * 99 - 2))])
    assert [r["rc"] for r in got] == [EINVAL] * 3, got                                    # unknown size without a marker; a size too large; a size too small
    print(f"[PASS] LA2. {len(recs)} files of a known size (with and without the end marker) decode exactly; an unknown size without a marker and a wrong size are -EINVAL")


def seven_zip_members() -> list[tuple[str, bytes, bytes]]:
    if not shutil.which("7z"):
        return []
    rnd = random.Random(8)
    files = {"a.txt": b"seven zip lzma " * 300, "b.bin": rnd.randbytes(4000), "c.txt": b"", "d.txt": b"x"}
    with tempfile.TemporaryDirectory() as t:
        for n, d in files.items():
            Path(t, n).write_bytes(d)
        z = Path(t, "z.zip")
        subprocess.run(["7z", "a", "-tzip", "-mm=LZMA", "-bso0", "-bsp0", str(z), *[str(Path(t, n)) for n in files]], check=True, capture_output=True, cwd=t)
        data = z.read_bytes()
        out = []
        with zipfile.ZipFile(z) as zf:
            for zi in zf.infolist():
                if zi.compress_type != zipfile.ZIP_LZMA:
                    continue                                                              # 7-Zip stores what does not shrink
                nlen, elen = struct.unpack_from("<HH", data, zi.header_offset + 26)
                start = zi.header_offset + 30 + nlen + elen
                out.append((zi.filename, files[zi.filename], data[start:start + zi.compress_size]))
        return out


def test_zip(exe: Path) -> None:
    rnd = random.Random(9)
    members = zip_lzma_members({"t.txt": b"zip lzma text " * 200, "r.bin": rnd.randbytes(3000), "z.bin": bytes(100000), "one": b"x"}) + seven_zip_members()
    got = run_records(exe, [record(raw, flags=1, max_out=len(plain)) for _, plain, raw in members])
    for (n, plain, raw), r in zip(members, got):
        ok(r, plain, raw, n)
    print(f"[PASS] LA3. zip method 14: {len(members)} members ({'Python and 7-Zip' if shutil.which('7z') else 'Python'}) decode against the size the entry states")


def test_truncation(exe: Path, smp: list[tuple[str, bytes, bytes]]) -> None:
    small = [s for _, p, s in smp if len(s) < 400][:12] + [lit_file(b"hello literal world " * 3), lit_file(b"")]
    recs = [record(s[:k]) for s in small for k in range(len(s))]
    got = run_records(exe, recs)
    bad = [r for r in got if r["rc"] != EINVAL]
    assert not bad, bad[:3]
    big = alone(random.Random(3).randbytes(60000) + bytes(60000))
    cuts = list(range(0, len(big), max(1, len(big) // 700)))
    got = run_records(exe, [record(big[:k]) for k in cuts])
    assert all(r["rc"] == EINVAL for r in got), [(k, r) for k, r in zip(cuts, got) if r["rc"] != EINVAL][:3]
    print(f"[PASS] LA4. every proper prefix ({len(recs)} + {len(cuts)}) is -EINVAL, never success")


def liblzma(stream: bytes) -> bytes | None:
    d = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE)
    try:
        out = d.decompress(stream)
    except lzma.LZMAError:
        return None
    return out if d.eof and not d.unused_data else None


def test_fuzz(exe: Path, smp: list[tuple[str, bytes, bytes]]) -> None:
    rnd = random.Random(0xA11)
    pick = [s for _, p, s in smp if 60 < len(s) < 20000][::5][:40]
    pick += [lit_file(rnd.randbytes(n), 3, 0, 2) for n in (30, 300, 3000)]                # literals only: every byte is meaningful
    cases = [m for s in pick for m in mutations(rnd, s, 60)]
    got = run_records(exe, [record(m) for m in cases])
    same = diff_only = 0
    for m, r in zip(cases, got):
        ref = liblzma(m)
        if r["rc"] == 0:
            assert ref is not None and r["out"] == len(ref) and r["h"] == crc(ref), ("accepted what liblzma refuses or decodes differently", len(m), r)
            same += 1
        elif ref is not None:
            assert r["rc"] == EOPNOTSUPP, ("refused what liblzma decodes", len(m), r)       # only lc + lp > 4 or a huge dictionary may be ours
            diff_only += 1
    assert same >= 5, same
    print(f"[PASS] LA5. {len(cases)} damaged files: accepted exactly when liblzma accepts them ({same} accepted, {diff_only} limits of ours)")


def test_limits(exe: Path) -> None:
    plain = bytes(random.Random(2).randrange(256) for _ in range(40000))
    s = alone(plain)
    n = len(plain)
    got = run_records(exe, [record(s, max_out=n - 1), record(s, max_out=n), record(alone(b""), max_out=0), record(s, fail_after=20000), record(lit_file(plain), max_out=n - 1)])
    assert got[0]["rc"] == EFBIG and got[0]["out"] == n - 1, got[0]
    assert got[1]["rc"] == 0 and got[2]["rc"] == 0 and got[2]["out"] == 0, got[1:3]
    assert got[3]["rc"] == ECANCELED and got[3]["out"] <= 20000, got[3]
    assert got[4]["rc"] == EFBIG and got[4]["out"] == n - 1, got[4]
    lit = literals(b"abc")
    bad = [header(225, 1 << 16, 3) + lit, header(8, 1 << 16, 3) + lit, header(13, 1 << 16, 3) + lit, header(0x5D, 1 << 30, 3) + lit,
           s + b"x", s[:12], b"", s + s]                                                  # props > 224; lc 8; lc 4 + lp 1; a 1 GiB dictionary; trailing byte; cut header; nothing; two files
    got = run_records(exe, [record(b) for b in bad])
    assert [r["rc"] for r in got] == [EINVAL, EOPNOTSUPP, EOPNOTSUPP, EOPNOTSUPP, EINVAL, EINVAL, EINVAL, EINVAL], [r["rc"] for r in got]
    zip_bad = [bytes([9, 20, 5, 0]) + header(0x5D, 1 << 16, 0)[:5] + literals(b"abc"), bytes([9, 20, 4, 0]) + header(0x5D, 1 << 16, 0)[:5] + literals(b"abc"), bytes([9, 20, 5]), b""]
    got = run_records(exe, [record(zip_bad[0], flags=1, max_out=3), record(zip_bad[0], flags=1, max_out=4), record(zip_bad[0], flags=1, max_out=2)]
                      + [record(b, flags=1, max_out=3) for b in zip_bad[1:]])
    assert [r["rc"] for r in got] == [0, EINVAL, EINVAL, EINVAL, EINVAL, EINVAL], got
    print("[PASS] LA6. max_out exact (-EFBIG), sink errors pass; bad props, lc + lp > 4, a huge dictionary, wrong sizes, trailing bytes, a missing marker are refused")


def test_scale(exe: Path) -> None:
    rnd = random.Random(1)
    data = (rnd.randbytes(3 << 20) + bytes(1 << 20)) * 2 + rnd.randbytes(1 << 20)
    s = alone(data, dict_size=1 << 20, preset=1)
    f = with_size(alone(data, dict_size=4096, preset=1), len(data))
    got = run_records(exe, [record(s), record(f)])
    ok(got[0], data, s, "1 MiB ring")
    ok(got[1], data, f, "4 KiB ring")
    print("[PASS] LA6b. 9 MiB through a 1 MiB and a 4 KiB dictionary (the ring wraps thousands of times)")


def test_aarch64(x86: Path, work: Path, smp: list[tuple[str, bytes, bytes]]) -> None:
    if not H.available("aarch64"):
        print("[SKIP] LA7. no aarch64 toolchain / qemu")
        return
    arm = build(work / "arm", "aarch64")
    recs = [record(s) for _, _, s in smp[::9]] + [record(lit_file(b"abc" * 1000))] + [record(m) for m in mutations(random.Random(4), smp[3][2], 40)]
    assert run_records(arm, recs, "aarch64") == run_records(x86, recs), "aarch64 differs"
    print(f"[PASS] LA7. aarch64 (qemu-user) gives the x86_64 results on {len(recs)} records")


def main() -> None:
    from lzma_mut import test_mutants
    smp = samples()
    with H.workdir() as t:
        w = Path(t).resolve()
        exe = build(w / "x86")
        test_valid(exe, smp)
        test_known_size(exe, smp)
        test_zip(exe)
        test_truncation(exe, smp)
        test_fuzz(exe, smp)
        test_limits(exe)
        test_scale(exe)
        test_aarch64(exe, w, smp)
        test_mutants(w, smp)
    print("ALL C LZMA1 TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
