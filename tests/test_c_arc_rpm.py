#!/usr/bin/env python3
"""src/fs/arc_rpm.c + arc_unwrap.c: .rpm packages in the archive layer (docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 5) - lead, signature header (8-byte padded), header,
then a cpio payload that is gzip, bzip2, xz, lzma, zstd or not compressed at all; the cpio is listed and unpacked like any other.

RP1 the decoder (the record harness): every payload compression gives the exact cpio, the signature header at every padding, the headers' bounds (entries, data store,
    the end of the file), an unknown codec / no payload / a bad lead are refused with the right errors; the stream is cut at every length and mutated 1500 times: never a fault
RP2 the virtual folder: an rpm of each compression enters under any name, its members extract exactly, a damaged one is r=4;  RP3 unpack and test equal cpio -idm of the payload
RP4 aarch64 (qemu-user) equals x86_64;  RP5 mutation check of arc_rpm.c and arc_unwrap.c
"""

import bz2
import gzip
import lzma
import os
import random
import shutil
import subprocess
import sys
import zlib
from pathlib import Path

import arcunp_support as US
import c_harness as H
import test_c_arc_vfs as V
from cpio_support import disk_state, extract_of, packed
from rpm_support import header, lead, payload_cpio, rpm
from test_c_arc_detect import kids
from test_c_inflate_stream import EFBIG, EINVAL, base_records, crc, record, run as run_records, same_records

ROOT = H.ROOT
SRCS = ["tests/harness/rpm_cli.c", "src/fs/arc_rpm.c", "src/fs/arc_unwrap.c", "src/fs/arc_cpio_hdr.c", "src/fs/gzip_dec.c", "src/fs/inflate_stream.c", "src/fs/inflate.c", "src/fs/bzip2_dec.c",
        "src/fs/xz_dec.c", "src/fs/xz_filter.c", "src/fs/lzma_alone.c", "src/fs/lzma2_dec.c", "src/fs/lzma_dec.c", "src/fs/zstd_dec.c", "src/fs/zstd_fse.c", "src/fs/zstd_huf.c",
        "src/fs/zstd_seq.c", "src/core/hash.c", "src/core/hash_crc64.c", "src/core/hash_xxh.c", "src/core/string.c", "src/core/utf8.c", "src/core/memory.c", "src/core/syscall.c",
        "src/core/try_rt.c", "src/core/mem_prims.c"]
EOPNOTSUPP = -95
FILES = {"usr/bin/demo": random.Random(3).randbytes(9000), "usr/share/doc/demo/README": b"read me\n" * 200, "etc/demo.conf": b"key=value\n", "empty": b""}


def build(work: Path, arch: str = "x86_64", srcs: list[str] | None = None) -> Path:
    work.mkdir(parents=True, exist_ok=True)
    return H.build(arch, work, srcs or SRCS, cflags=["-I", str(ROOT / "tests/harness")])


def packages() -> dict[str, tuple[bytes, bytes]]:
    """{codec: (rpm, the cpio inside)} for every compression an rpm uses."""
    cpio = payload_cpio(FILES)
    out = {"none": (rpm(cpio), cpio)}
    for ext, blob in packed(cpio).items():
        out[ext] = (rpm(blob, hdr_tags={1000: b"demo", 1125: {"gz": b"gzip", "xz": b"xz", "zst": b"zstd", "bz2": b"bzip2", "lzma": b"lzma"}[ext]}), cpio)
    return out


def bad_packages(pk: dict[str, tuple[bytes, bytes]]) -> dict[str, bytes]:
    """Malformed packages; all but "lz4 payload" are -EINVAL."""
    cpio = pk["gz"][1]
    small = rpm(packed(cpio)["gz"])
    sig = header({62: b"x"})
    return {"lead magic": b"\xed\xab\xee\xdc" + small[4:], "lead major": small[:4] + b"\x09" + small[5:], "source package type": small[:7] + b"\x02" + small[8:],
            "no signature header": small[:79] + b"\x00" + small[80:], "short": small[:60], "empty": b"",
            "signature magic": small[:96] + b"\x8e\xad\xe8\x02" + small[100:], "huge entries": rpm(b"x" * 40, sig_tags={}, hdr_tags={}).replace(header({}), header({}, entries=0xFFFFFF)),
            "65536 entries": rpm(packed(cpio)["gz"], hdr_tags={t: b"" for t in range(65536)}),
            "huge data": small[:96] + header({62: b"x"}, data_size=0x7FFFFFFF) + small[96 + len(sig):],
            "header past the end": small[:96 + len(header({62: b"x" * 7})) + 20], "second header cut at 10": small[:96 + len(header({62: b"x" * 7})) + 1 + 10],
            "signature cut at 10": small[:96 + 10], "no payload": rpm(b""), "unknown codec": rpm(b"\x01\x02\x03\x04" * 40), "lz4 payload": rpm(bytes.fromhex("04224d18") + bytes(40))}


def test_decoder(exe: Path) -> dict[str, tuple[bytes, bytes]]:
    pk = packages()
    got = run_records(exe, [record(r) for r, _ in pk.values()])
    for (k, (r, cpio)), g in zip(pk.items(), got):
        assert g["rc"] == 0 and g["out"] == len(cpio) and g["h"] == crc(cpio) and g["in"] == len(r), (k, g)
    cpio = pk["gz"][1]
    small = rpm(packed(cpio)["gz"])
    for sig in ({}, {62: b"x"}, {62: b"x" * 7}, {62: b"x" * 8}, {62: b"abc", 1000: b"d" * 5, 1004: b"e" * 20}):         # the signature header at every padding
        r = rpm(packed(cpio)["gz"], sig_tags=sig)
        g = run_records(exe, [record(r)])[0]
        assert g["rc"] == 0 and g["h"] == crc(cpio), (sig, g)
    many = {t: b"v" for t in range(2000, 2300)}                                                                      # a header with many index entries
    assert run_records(exe, [record(rpm(packed(cpio)["gz"], hdr_tags=many))])[0]["h"] == crc(cpio)
    bad = bad_packages(pk)
    res = run_records(exe, [record(v) for v in bad.values()])
    for (k, v), g in zip(bad.items(), res):
        assert g["rc"] == (EOPNOTSUPP if k == "lz4 payload" else EINVAL) and g["out"] == 0, (k, g)
    assert run_records(exe, [record(small, max_out=100)])[0]["rc"] == EFBIG
    assert run_records(exe, [record(pk["none"][0], max_out=100)])[0]["rc"] == EFBIG                                   # a stored payload honours the limit too
    assert run_records(exe, [record(packed(cpio)["xz"], flags=1)])[0]["h"] == crc(cpio)                                # the unwrap codec on its own
    assert run_records(exe, [record(cpio, flags=1)])[0]["h"] == crc(cpio) and run_records(exe, [record(b"plain text, no cpio", flags=1)])[0]["rc"] == EINVAL
    print(f"[PASS] RP1a. {len(pk)} payload compressions give the exact cpio; signature padding, many index entries and {len(bad)} malformed packages behave")
    return pk


def test_cuts_and_fuzz(exe: Path, pk: dict[str, tuple[bytes, bytes]]) -> None:
    rnd = random.Random(0x4B9)
    recs, count = [], 0
    for k in ("gz", "xz", "zst", "none"):
        r = pk[k][0][:1200] if k == "none" else pk[k][0]
        for n in range(0, min(len(r), 700)):
            recs.append(record(r[:n]))
        for n in range(700, len(r), max(1, len(r) // 60)):
            recs.append(record(r[:n]))
    for _ in range(1500):
        b = bytearray(rnd.choice(list(pk.values()))[0])
        for _ in range(rnd.randrange(1, 8)):
            b[rnd.randrange(len(b))] = rnd.randrange(256)
        recs.append(record(bytes(b[:rnd.randrange(len(b) // 2, len(b) + 1)])))
    got = run_records(exe, recs)                                                                                   # the harness exits 0 only when nothing faulted
    for g in got:
        assert g["rc"] in (0, EINVAL, EFBIG, EOPNOTSUPP, -74, -12), g
        count += 1
    print(f"[PASS] RP1b. {count} cut / mutated packages: no fault, only the documented errors")


def make_folder(d: Path, pk: dict[str, tuple[bytes, bytes]]) -> None:
    d.mkdir()
    for k, (r, _) in pk.items():
        (d / f"demo_{k}.rpm").write_bytes(r)
    (d / "renamed.dat").write_bytes(pk["xz"][0])
    (d / "noext").write_bytes(pk["zst" if "zst" in pk else "gz"][0])
    (d / "fake.rpm").write_bytes(b"this is text, named like a package\n" * 20)
    (d / "cut.rpm").write_bytes(pk["gz"][0][:180])
    bad = bytearray(pk["gz"][0])
    bad[-30] ^= 0xFF
    (d / "badcrc.rpm").write_bytes(bytes(bad))


def test_vfs(exe: Path, work: Path, pk: dict[str, tuple[bytes, bytes]]) -> Path:
    d = work / "vfs"
    make_folder(d, pk)
    top = {n: b for n, b in FILES.items() if "/" not in n}
    names = sorted(os.listdir(d))
    script = f"N {d}\n" + "".join(f"E {n}\n" + "".join(f"X {m}\n" for m in top) + "U\n" for n in names)
    out = V.run(exe, script)[1:]
    i = 0
    for n in names:
        e = out[i]
        if n in ("fake.rpm", "cut.rpm", "badcrc.rpm"):
            assert e.startswith("E r=4 ") and " vm=0 " in e, (n, e[:120])
            i += 2 + len(top)
            continue
        assert e.startswith("E r=1 "), (n, e[:140])
        got = kids(e)
        assert got[b"usr"] == ("d", 0) and got[b"etc"] == ("d", 0), (n, sorted(got))
        for m, b in top.items():
            assert got[m.encode()] == ("f", len(b)), (n, m)
        for j, (m, b) in enumerate(top.items()):
            assert out[i + 1 + j] == f"X r=0 len={len(b)} crc={zlib.crc32(b)}", (n, m, out[i + 1 + j])
        i += 2 + len(top)
    print(f"[PASS] RP2. {len(pk)} packages (every compression), a renamed one and a nameless one enter; members extract exactly; text, a cut and a damaged package are r=4")
    return d


def test_unpack(work: Path, d: Path, pk: dict[str, tuple[bytes, bytes]]) -> None:
    exe = US.build(work / "ux86")
    ref = work / "ref.cpio"
    ref.write_bytes(pk["gz"][1])
    want = {p: v for p, v in disk_state(extract_of(ref, work / "refx")).items() if v[0] in "fd"}
    script = ""
    for k in ("gz", "xz", "none"):
        o = work / "o" / k
        o.mkdir(parents=True)
        script += US.U(d / f"demo_{k}.rpm", o, smart=0)
    script += f"T {d / 'demo_gz.rpm'}\nT {d / 'cut.rpm'}\n"
    res = US.run(exe, script)
    for i, k in enumerate(("gz", "xz", "none")):
        assert US.kv(res[i])["rc"] == 0, res[i]
        got = {p: v for p, v in disk_state(work / "o" / k).items() if v[0] in "fd"}
        assert {p: v[:2] for p, v in got.items()} == {p: v[:2] for p, v in want.items()}, (k, sorted(got), sorted(want))
    assert US.kv(res[3])["rc"] == 0 and US.kv(res[3])["files"] == len(FILES) and US.kv(res[4])["rc"] != 0, res[3:5]
    print("[PASS] RP3. packages of three compressions unpack to the tree cpio -idm leaves of their payload; the test counts the files, a cut package fails it")


def test_aarch64(x86: Path, work: Path, pk: dict[str, tuple[bytes, bytes]]) -> None:
    if not H.available("aarch64"):
        print("[SKIP] RP4. aarch64 toolchain / qemu-user missing")
        return
    recs = [record(r) for r, _ in pk.values()] + [record(r[:n]) for r, _ in pk.values() for n in (50, 200, 300, len(r) // 2)]
    assert run_records(build(work / "a64", "aarch64"), recs, "aarch64") == run_records(x86, recs), "aarch64 and x86_64 disagree"
    d = work / "vfs"
    script = f"N {d}\n" + "".join(f"E {n}\nL\nU\n" for n in ("demo_gz.rpm", "demo_xz.rpm", "demo_none.rpm"))
    assert V.run(V.build(work / "a64v", "aarch64"), script, "aarch64") == V.run(V.build(work / "x64v"), script), "aarch64 and x86_64 disagree on the folder"
    print("[PASS] RP4. packages decode and list identically under qemu-aarch64")


# Not mutated, being behaviourally equal in a test: the 256 MiB bound of a header's data store (a package of that size would be needed to reach it; the data of any smaller
# forged size runs off the end of the file and is refused as such).
MUTANTS = [
    ("lead magic", "arc_rpm.c", "h[0] == 0xED && h[1] == 0xAB && h[2] == 0xEE && h[3] == 0xDB", "h[0] == 0xED && h[1] == 0xAB && h[2] == 0xEE"),
    ("lead major", "arc_rpm.c", "(h[4] == 3 || h[4] == 4)", "true"),
    ("lead type", "arc_rpm.c", "h[7] <= 1 && ", ""),
    ("signature type", "arc_rpm.c", "h[78] == 0 && h[79] == 5", "true"),
    ("short lead", "arc_rpm.c", "n >= RPM_LEAD && h[0]", "h[0]"),
    ("header magic", "arc_rpm.c", "h[2] != 0xE8 || h[3] != 0x01", "h[2] != 0xE8"),
    ("entry bound", "arc_rpm.c", "entries > 0xFFFF || ", ""),
    ("header size", "arc_rpm.c", "*size = 16 + 16 * entries + data;", "*size = 16 + data;"),
    ("header start", "arc_rpm.c", "if (off > len || len - off < 16) return false;", "if (off > len) return false;"),
    ("signature padding", "arc_rpm.c", "at = (at + 7) & ~(uint64_t)7;", ""),
    ("no payload", "arc_rpm.c", "return *off < len ? 0 : -EINVAL;", "return 0;"),
    ("consumed", "arc_rpm.c", "if (r == 0) res->consumed += off;", ""),
    ("gzip", "arc_unwrap.c", "h[0] == 0x1F && h[1] == 0x8B && h[2] == 8) return gzip_decode", "false) return gzip_decode"),
    ("xz", "arc_unwrap.c", 'len >= 6 && !__builtin_memcmp(h, "\\xFD" "7zXZ", 6)', "false"),
    ("zstd frame", "arc_unwrap.c", '!__builtin_memcmp(h, "\\x28\\xB5\\x2F\\xFD", 4) || ', ""),
    ("zstd skippable", "arc_unwrap.c", "((h[0] & 0xF0) == 0x50 && h[1] == 0x2A && h[2] == 0x4D && h[3] == 0x18)", "false"),
    ("bzip2", "arc_unwrap.c", "h[3] >= '1' && h[3] <= '9') return bzip2_decode", "false) return bzip2_decode"),
    ("lz4", "arc_unwrap.c", 'return -EOPNOTSUPP;                  /* lz4', "return -EINVAL;                  /* lz4"),
    ("lzma", "arc_unwrap.c", "if (lzma_alone_plausible(h, len))", "if (false)"),
    ("plain cpio", "arc_unwrap.c", "if (hr == 0 || hr == -EOPNOTSUPP) return copy_through", "if (hr == 0) return copy_through"),
    ("copy limit", "arc_unwrap.c", "if (n > max_out - done) n = max_out - done;", ""),
    ("copy chunk", "arc_unwrap.c", "uint64_t n = len - done < CODEC_CHUNK ? len - done : CODEC_CHUNK;", "uint64_t n = len - done;"),
    ("copy result", "arc_unwrap.c", "res->consumed = r ? 0 : len;", "res->consumed = 0;"),
]


def test_mutants(work: Path, pk: dict[str, tuple[bytes, bytes]]) -> None:
    cpio = pk["gz"][1]
    recs = [record(r) for r, _ in pk.values()] + [record(r[:n]) for r, _ in pk.values() for n in (30, 96, 120, 200, 400)] + [record(v) for v in bad_packages(pk).values()]
    big = payload_cpio({"big": random.Random(9).randbytes(200000)})
    stripped = payload_cpio({"x": b"1"}).replace(b"070701", b"07070X", 1)
    zst = packed(cpio)["zst"]
    recs += [record(pk["none"][0], max_out=100), record(pk["none"][0], max_out=len(cpio) + 100), record(pk["none"][1], flags=1), record(bytes.fromhex("04224d18") + bytes(40), flags=1),
             record(rpm(big)), record(rpm(stripped)), record(rpm(bytes.fromhex("502a4d18") + bytes(4) + zst)), record(rpm(packed(cpio)["gz"], sig_tags={62: b"x" * 8})),
             record(rpm(packed(cpio)["gz"], sig_tags={62: b"abc"})), record(rpm(packed(cpio)["gz"], hdr_tags={t: b"v" for t in range(2000, 2300)}))]
    base, limit = base_records(build(work / "mbase"), recs)
    memo = H.KillMemo(__file__)
    texts = {f: (ROOT / "src/fs" / f).read_text() for f in ("arc_rpm.c", "arc_unwrap.c")}
    for name, f, old, _ in MUTANTS:
        assert old in texts[f], f"mutation anchor vanished: {name}"
    survivors: list[str] = []

    def job(i: int, name: str, f: str, old: str, new: str):
        def go() -> None:
            md = work / f"m{i}"
            md.mkdir()
            p = md / f
            p.write_text(texts[f].replace(old, new, 1))
            try:
                exe = H.build("x86_64", md, [str(p) if s.endswith("/" + f) else s for s in SRCS], cflags=["-I", str(ROOT / "tests/harness")])
                same = same_records(exe, recs, base, limit=limit, memo=memo, name=name)
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError):
                same = False
            if same:
                survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {sorted(survivors)}"
    print(f"[PASS] RP5. {len(MUTANTS)}/{len(MUTANTS)} mutants of arc_rpm.c / arc_unwrap.c are noticed")


def main() -> None:
    with H.workdir() as t:
        w = Path(t).resolve()
        exe = build(w / "x86")
        pk = test_decoder(exe)
        test_cuts_and_fuzz(exe, pk)
        d = test_vfs(V.build(w / "vfs86"), w, pk)
        test_unpack(w, d, pk)
        test_aarch64(exe, w, pk)
        test_mutants(w, pk)
    print("ALL C ARC RPM TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
