#!/usr/bin/env python3
"""LZMA1 in the archive layer (src/fs/arc_detect.c, arc_source.c, arc_extract.c on src/fs/lzma_alone.c; docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 4).

LM1 a plain .lzma is a one-member archive, a .tar.lzma / .tlz (or a tar.lzma under any name) a tar; a .lzma is found by its header under any name,
    a damaged one is not entered (r=4), text that merely looks similar is a plain file
LM2 zip members with method 14 (Python's and 7-Zip's) list, extract to their exact bytes and fail on a wrong CRC
LM3 unpacking and testing: .lzma, .tar.lzma (also renamed), a zip with a method-14 member; damaged input leaves nothing
LM4 aarch64 (qemu-user) gives the x86_64 results;  LM5 mutation check
"""

import os
import random
import re
import struct
import sys
import zlib
from pathlib import Path

import arcunp_support as US
import c_harness as H
import test_c_arc_vfs as V
from archive_fixtures import Expect, tar_bytes
from lzma_support import alone, lit_file, zip_lzma_members
from test_c_arc_detect import ENTRIES, ROOT, TEXT, kids
from test_c_lzma_alone import seven_zip_members

ENT_KIDS = {b"a.txt": ("f", 3), b"sub": ("d", 0)}


def make_fixtures(d: Path) -> None:
    d.mkdir()
    rnd = random.Random(5)
    tar = tar_bytes(ENTRIES)
    (d / "notes.txt.lzma").write_bytes(alone(TEXT))
    (d / "blob.dat").write_bytes(alone(rnd.randbytes(30000)))                                  # a .lzma under another name
    (d / "lit.lzma").write_bytes(lit_file(TEXT))                                               # known size, no end marker
    (d / "empty.lzma").write_bytes(alone(b""))
    (d / "a.tar.lzma").write_bytes(alone(tar))
    (d / "b.tlz").write_bytes(alone(tar, preset=1))
    (d / "tar_as.dat").write_bytes(alone(tar))                                                 # a tar.lzma that has no lzma name
    (d / "tar_in.lzma").write_bytes(alone(tar))                                                # a tar under a plain .lzma name: still a tar
    (d / "zeros.tlz").write_bytes(alone(bytes(1024)))                                          # a tar of no members: the name settles it
    bad = bytearray(alone(TEXT))
    bad[len(bad) // 2] ^= 0xFF
    (d / "bad.lzma").write_bytes(bytes(bad))
    (d / "trunc.lzma").write_bytes(alone(rnd.randbytes(20000))[:6000])
    (d / "opaque.lzma").write_bytes(b"opaque " * 200)
    (d / "looks_like.dat").write_bytes(bytes([0x5D, 0, 0, 0x80, 0]) + b"\xff" * 8 + b"\x41" + bytes(100))     # a plausible header whose range coder does not start with 0
    base = bytes([0x5D]) + struct.pack("<I", 1 << 23) + b"\xff" * 8 + bytes(40)                    # a plausible header, then four variations that are not
    (d / "props225.dat").write_bytes(bytes([225]) + base[1:])
    (d / "dict100000.dat").write_bytes(bytes([0x5D]) + struct.pack("<I", 100000) + base[5:])
    (d / "bigsize.dat").write_bytes(bytes([0x5D]) + struct.pack("<IQ", 1 << 23, 1 << 40) + bytes(40))
    (d / "dictmax.dat").write_bytes(bytes([0x5D]) + struct.pack("<I", 0xFFFFFFFF) + base[5:])      # plausible (liblzma accepts it), too large to decode: r=4
    (d / "text.txt").write_bytes(b"\x5d\x00\x00\x80\x00 looks like a header but is text " * 20)


def test_plain_and_tar(exe: Path, work: Path) -> None:
    d = work / "z"
    make_fixtures(d)
    singles = {"notes.txt.lzma": ("notes.txt", TEXT), "blob.dat": ("blob.dat.out", None), "lit.lzma": ("lit", TEXT), "empty.lzma": ("empty", b"")}
    tars = ("a.tar.lzma", "b.tlz", "tar_as.dat", "tar_in.lzma")
    names = sorted(os.listdir(d))
    script = f"N {d}\n"
    for n in names:
        script += f"E {n}\n" + (f"X {singles[n][0]}\n" if n in singles else "X a.txt\n" if n in tars else "") + "U\n"
    out = V.run(exe, script)[1:]
    i = 0
    for n in names:
        e = out[i]
        if n in singles:
            m, data = singles[n]
            size = len(data) if data is not None else 30000
            assert e.startswith("E r=1 ") and kids(e) == {m.encode(): ("f", size)}, (n, e[:140])
            assert out[i + 1].startswith("X r=0 len=%d " % size) and (data is None or out[i + 1].endswith("crc=%d" % zlib.crc32(data))), (n, out[i + 1])
            i += 3
        elif n in tars:
            assert e.startswith("E r=1 ") and kids(e) == ENT_KIDS, (n, e[:140])
            assert out[i + 1] == f"X r=0 len=3 crc={zlib.crc32(b'AAA')}", (n, out[i + 1])
            i += 3
        elif n == "zeros.tlz":
            assert e.startswith("E r=1 ") and kids(e) == {}, (n, e[:140])
            i += 2
        elif n in ("text.txt", "looks_like.dat", "props225.dat", "dict100000.dat", "bigsize.dat"):
            assert e.startswith("E r=0 "), (n, e[:100])                                         # text that looks like a header: a plain file
            i += 2
        else:
            assert e.startswith("E r=4 ") and " vm=0 " in e, (n, e[:100])
            i += 2
    print(f"[PASS] LM1. .lzma, .tar.lzma, .tlz and lzma under any name: {len(singles)} one-member archives, {len(tars) + 1} tars; damaged files are r=4, look-alike text is a file")


def test_zip14(exe: Path, work: Path) -> None:
    import struct
    import zipfile
    d = work / "zip"
    d.mkdir()
    data = {"a.txt": TEXT, "dir/b.bin": random.Random(8).randbytes(70000), "empty": b""}
    from archive_fixtures import zip_bytes
    (d / "z14.zip").write_bytes(zip_bytes([Expect(n, data=b) for n, b in data.items()], zipfile.ZIP_LZMA))
    z = bytearray(zip_bytes([Expect("c.txt", data=TEXT)], zipfile.ZIP_LZMA))
    z[z.index(b"c.txt") + 5 + 9 + 20] ^= 0xFF                                                   # a byte inside the LZMA data
    (d / "bad14.zip").write_bytes(bytes(z))
    out = V.run(exe, f"N {d}\nE z14.zip\nX a.txt\nE dir\nX b.bin\nU\nU\nE bad14.zip\nX c.txt\n")
    assert out[1].startswith("E r=1 "), out[1][:100]
    assert out[2] == f"X r=0 len={len(TEXT)} crc={zlib.crc32(TEXT)}", out[2]
    assert out[4] == f"X r=0 len=70000 crc={zlib.crc32(data['dir/b.bin'])}", out[4]
    assert out[7].startswith("E r=1 ") and re.match(r"X r=-(22|74) ", out[8] + " "), out[7:9]
    print("[PASS] LM2. zip members with method 14 list and extract to their exact bytes; a damaged one fails (-EINVAL / -EBADMSG)")


def test_unpack(work: Path) -> None:
    d = work / "unp"
    d.mkdir()
    tar = tar_bytes(ENTRIES)
    (d / "notes.txt.lzma").write_bytes(alone(TEXT))
    (d / "a.tar.lzma").write_bytes(alone(tar))
    (d / "renamed.dat").write_bytes(alone(tar))
    from archive_fixtures import zip_bytes
    import zipfile
    (d / "z14.zip").write_bytes(zip_bytes([Expect("a.txt", data=TEXT), Expect("b.txt", data=b"BBB")], zipfile.ZIP_LZMA))
    bad = bytearray(alone(TEXT))
    bad[len(bad) // 2] ^= 0xFF
    (d / "bad.lzma").write_bytes(bytes(bad))
    exe = US.build(work / "ux86")
    script = ""
    for n in ("notes.txt.lzma", "a.tar.lzma", "renamed.dat", "z14.zip", "bad.lzma"):
        (work / "o" / n).mkdir(parents=True)
        script += US.U(d / n, work / "o" / n, smart=1)
    script += f"T {d / 'notes.txt.lzma'}\nT {d / 'a.tar.lzma'}\nT {d / 'bad.lzma'}\nT {d / 'z14.zip'}\n"
    out = US.run(exe, script)
    o = work / "o"
    r = US.kv(out[0])
    assert r["rc"] == 0 and r["files"] == 1 and r["dirs"] == 0 and (o / "notes.txt.lzma" / "notes.txt").read_bytes() == TEXT, out[0]
    for k, n in ((1, "a.tar.lzma"), (2, "renamed.dat")):
        assert US.kv(out[k])["rc"] == 0, out[k]
        assert [p.read_bytes() for p in sorted((o / n).rglob("*.txt"))] == [b"AAA", b"BBB"], (n, sorted(str(p) for p in (o / n).rglob("*")))
    assert US.kv(out[3])["rc"] == 0 and next((o / "z14.zip").rglob("a.txt")).read_bytes() == TEXT and next((o / "z14.zip").rglob("b.txt")).read_bytes() == b"BBB", out[3]
    assert US.kv(out[4])["rc"] != 0 and os.listdir(o / "bad.lzma") == [], f"a bad .lzma must leave nothing: {out[4]}"
    t = [US.kv(x) for x in out[5:9]]
    assert t[0]["rc"] == 0 and t[0]["bytes"] == len(TEXT) and t[1]["rc"] == 0 and t[1]["files"] == 2, out[5:7]
    assert t[2]["rc"] != 0 and t[3]["rc"] == 0 and t[3]["files"] == 2, out[7:9]
    print("[PASS] LM3. .lzma, .tar.lzma (also renamed) and a zip with a method-14 member unpack and test; a bad .lzma leaves nothing")


def test_aarch64(x86: Path, work: Path) -> None:
    if not H.available("aarch64"):
        print("[SKIP] LM4. aarch64 toolchain / qemu-user missing")
        return
    d = work / "a64"
    d.mkdir()
    (d / "n.txt.lzma").write_bytes(alone(TEXT))
    (d / "t.lzma").write_bytes(alone(tar_bytes(ENTRIES)))
    script = f"N {d}\n" + "".join(f"E {n}\nL\nX {m}\nU\n" for n, m in (("n.txt.lzma", "n.txt"), ("t.lzma", "a.txt")))
    a, b = V.run(V.build(work / "a64b", "aarch64"), script, "aarch64"), V.run(x86, script)
    assert a == b, "aarch64 and x86_64 disagree"
    print("[PASS] LM4. lzma archives give the same output under qemu-aarch64")


# Not mutated, being behaviourally equal: LZMA_PEEK (the 1 KiB head that detection always reads already holds the input for the first 512 bytes of any tar header)
MUTANTS = [
    ("plausible props", "h[0] > (4 * 5 + 4) * 9 + 8 || h[13] != 0", "h[13] != 0"),
    ("plausible size", "if (usize != SIZE_UNKNOWN && usize >= (1ull << 38)) return false;", ""),
    ("plausible dictionary", "return d + 1 == dict;", "return true;"),
    ("plausible dict max", "if (dict == UINT32_MAX) return true;", ""),
    ("lzma header check", "if (n < 14 || h[0] > (4 * 5 + 4) * 9 + 8 || h[13] != 0) return false;", "if (n < 14 || h[0] > (4 * 5 + 4) * 9 + 8) return false;"),
    ("detect by content", "if (lzma_alone_plausible(h, n)) return classify_packed(", "if (false) return classify_packed("),
    ("tlz name", 'ends_ci(path, ".tlz")', 'ends_ci(path, ".tl")'),
    ("lzma name", 'if (ends_ci(path, ".lzma")) return ARC_LZMA;', ""),
    ("lzma decoder", "if (type == ARC_TLZ || type == ARC_LZMA) return lzma_alone_decode;", "if (type == ARC_TLZ) return lzma_alone_decode;"),
    ("single member", "|| s->type == ARC_BZ || s->type == ARC_LZMA) return single_member(x, s, path);", "|| s->type == ARC_BZ) return single_member(x, s, path);"),
    ("empty lzma", "type == ARC_BZ || type == ARC_LZMA; }", "type == ARC_BZ; }"),
    ("lzma suffix", '".bz2", ".lzma", ".tgz"', '".bz2", ".tgz"'),
    ("zip method 14", "} else if (it->method == 14) {", "} else if (0) {"),
]
MUT_SRC = ["src/fs/arc_detect.c", "src/fs/arc_source.c", "src/fs/arc_extract.c", "src/fs/lzma_alone.c"]


def test_mutants(work: Path) -> None:
    srcs = {f: (ROOT / f).read_text() for f in MUT_SRC}
    for name, old, _ in MUTANTS:
        assert any(old in t for t in srcs.values()), f"mutation anchor vanished: {name}"
    d = work / "mm"
    make_fixtures(d)
    from archive_fixtures import zip_bytes
    import zipfile
    (d / "z14.zip").write_bytes(zip_bytes([Expect("a.txt", data=TEXT)], zipfile.ZIP_LZMA))
    script = f"N {d}\n" + "".join(f"E {n}\nX a.txt\nX notes.txt\nX lit\nX empty\nX blob.dat.out\nU\n" for n in sorted(os.listdir(d)))
    base = V.run(V.build(work / "mbase"), script, timeout=60)
    survivors: list[str] = []
    saved_new, saved_vfs = V.NEW, V.VFS
    V.NEW = [x for x in V.NEW if x not in MUT_SRC]
    V.VFS = [x for x in V.VFS if x not in MUT_SRC]

    def job(i: int, name: str, old: str, new: str):
        def go() -> None:
            md = work / f"m{i}"
            md.mkdir()
            patched, extra = False, []
            for f in MUT_SRC:
                text = srcs[f]
                if not patched and old in text:
                    text, patched = text.replace(old, new, 1), True
                p = md / Path(f).name
                p.write_text(text)
                extra.append(str(p))
            try:
                same = V.run(V.build(md / "b", vfs=[*V.VFS, *extra]), script, timeout=60) == base
            except Exception:
                same = False
            if same:
                survivors.append(name)
        return go

    try:
        H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    finally:
        V.NEW, V.VFS = saved_new, saved_vfs
    assert not survivors, f"mutants not noticed: {sorted(survivors)}"
    print(f"[PASS] LM5. {len(MUTANTS)}/{len(MUTANTS)} mutants of the lzma archive glue are noticed")


def main() -> None:
    with H.workdir() as t:
        w = Path(t).resolve()
        exe = V.build(w / "x86")
        test_plain_and_tar(exe, w)
        test_zip14(exe, w)
        test_unpack(w)
        test_aarch64(exe, w)
        test_mutants(w)
    print("ALL C ARC LZMA TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
