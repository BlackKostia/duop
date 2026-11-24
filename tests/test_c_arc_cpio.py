#!/usr/bin/env python3
"""src/fs/arc_cpio.c + arc_cpio_hdr.c (+ arc_unwrap.c): .cpio archives in the archive layer (docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 5) - newc, crc, odc and the old
binary format (both byte orders), concatenated archives (initramfs), hard-link groups, symlink targets, a cpio compressed as a whole.

CP1 archives written by GNU cpio in every format (files of 0 / odd / large sizes, folders, symlinks, hard links, fifo): the index equals what cpio -idm leaves
    on disk - names, kinds, bytes, link targets, modes, times
CP2 hand-made archives: hard-link groups (data on the last link, links in front of it, a group without data), "." and "../" and "/" names, odd name padding in
    every format, concatenated archives with zero padding between them, a stripped (07070X) archive, a compressed part behind the trailer
CP3 damage: a bad header after good members, a cut name, a cut member, a name without NUL, a first header that is none (-EINVAL), a stripped first header (-EOPNOTSUPP)
CP4 1500 mutants of the corpus read from the end of a page with a guard page behind: never a fault, never a member outside the data
CP5 the virtual folder: .cpio, .cpio.gz / .xz / .zst / .bz2 / .lzma enter by contents under any name, members extract exactly; text that looks like a header is a file
CP6 unpacking and testing: the tree equals the one cpio -idm makes;  CP7 aarch64 (qemu-user) equals x86_64;  CP8 mutation check
"""

import bz2
import gzip
import lzma
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

import arcunp_support as US
from cpio_support import FORMATS, SPECIAL, SYM, DIR, TRAILERS, binf, disk_state, extract, extract_of as _extract_of, index_state, newc, odc, packed, tree, write_cpio
import c_harness as H
import test_c_arc_vfs as V
from archive_fixtures import MTIME
from test_c_arc_detect import kids
from test_c_arc_tar import lines, want_line

ROOT = H.ROOT
SRC = "src/fs/arc_cpio.c"
SRCS = ["tests/harness/arcparse_cli.c", SRC, "src/fs/arc_cpio_hdr.c", "src/fs/arc_index.c", "src/core/hash.c", "src/core/string.c", "src/core/utf8.c",
        "src/core/memory.c", "src/core/syscall.c", "src/core/try_rt.c", "src/core/mem_prims.c"]
TRUNC = 64
EINVAL, EOPNOTSUPP = -22, -95


def build(work: Path, arch: str = "x86_64", srcs: list[str] | None = None) -> Path:
    work.mkdir(parents=True, exist_ok=True)
    return H.build(arch, work, srcs or SRCS, cflags=["-I", str(ROOT / "tests/harness"), "-DWITH_CPIO"])


def parse(exe: Path, paths: list[Path], arch: str = "x86_64", timeout: int = 120) -> list[list[str]]:
    res = H.run(arch, exe, [], "".join(f"C {p}\n" for p in paths).encode(), timeout=timeout)
    assert res.returncode == 0, res.stderr[-300:]
    blocks: list[list[str]] = []
    for line in res.stdout.decode().splitlines():
        if line.startswith("C "):
            blocks.append([line])
        else:
            blocks[-1].append(line)
    assert len(blocks) == len(paths), (len(blocks), len(paths))
    return blocks


def test_corpus(exe: Path, work: Path) -> dict[str, Path]:
    src = work / "src"
    src.mkdir()
    tree(src)
    paths = {}
    for fmt in FORMATS:
        paths[fmt] = work / f"corpus_{fmt}.cpio"
        write_cpio(src, paths[fmt], fmt)
    n = 0
    for fmt, blk in zip(paths, parse(exe, list(paths.values()))):
        assert blk[0].startswith("C rc=0 ") and " dmg=0 " in blk[0], (fmt, blk[0])
        got = index_state(paths[fmt].read_bytes(), blk)
        ex = work / f"ex_{fmt}"
        extract(paths[fmt], ex)
        want = disk_state(ex)
        for k, (kind, val, mode) in want.items():                                                    # cpio -idm turns hard links into one inode, data kept
            assert k in got, (fmt, k, sorted(got))
            g = got[k]
            assert g[0] == kind and g[1] == val, (fmt, k, g[0], kind)
            if kind != "l":
                assert g[2] & 0o777 == mode & 0o777, (fmt, k, oct(g[2]), oct(mode))
            n += 1
        assert set(got) == set(want), (fmt, sorted(set(got) ^ set(want)))
    print(f"[PASS] CP1. {len(paths)} cpio formats written by GNU cpio: {n} members equal what cpio -idm leaves on disk")
    return paths


def crafted() -> dict[str, tuple[bytes, list[str]]]:
    out: dict[str, tuple[bytes, list[str]]] = {}
    for fmt, mk in (("newc", newc), ("odc", odc), ("bin", binf), ("binbe", lambda *a, **k: binf(*a, big=True, **k))):
        buf, e = bytearray(), []
        hdr = {"newc": 110, "odc": 76, "bin": 26, "binbe": 26}[fmt]
        for name, data in ((b"a", b"x"), (b"dir/bb", b"yy"), (b"ccc", b"zzz"), (b"dddd", b"")):
            pad = {"newc": -(hdr + len(name) + 1) % 4, "odc": 0, "bin": (len(name) + 1) % 2, "binbe": (len(name) + 1) % 2}[fmt]
            off = len(buf) + hdr + len(name) + 1 + pad
            buf += mk(name, data)
            e.append(want_line(name, 0, len(data), off, MTIME, 0o644))
        buf += TRAILERS[fmt]
        out[fmt] = (bytes(buf), lines(e))
    b, e = bytearray(), []
    b += newc(b"group_a", mode=0o100644, ino=7, nlink=3)                                              # hard links in front of the member that holds the data
    b += newc(b"group_b", mode=0o100644, ino=7, nlink=3)
    pos = len(b) + 110 + len(b"group_c") + 1
    pos += -pos % 4
    b += newc(b"group_c", b"shared!", mode=0o100644, ino=7, nlink=3)
    for n in (b"group_a", b"group_b", b"group_c"):
        e.append(want_line(n, 0, 7, pos, MTIME, 0o644))
    b += newc(b"lonely", mode=0o100600, ino=9, nlink=2)                                               # a group whose data never comes: an empty file
    e.append(want_line(b"lonely", 0, 0, 0, MTIME, 0o600))
    b += newc(b"d/", mode=0o040755, ino=11, nlink=2)
    e.append(want_line(b"d/", 0, 0, 0, MTIME, 0o755))
    b += newc(b"sym", b"target/x", mode=0o120777, ino=12)
    e.append(want_line(b"sym", SYM, 0, 0, MTIME, 0o777, link=b"target/x"))
    b += newc(b"dev", mode=0o020644, ino=13)
    e.append(want_line(b"dev", SPECIAL, 0, 0, MTIME, 0o644))
    b += newc(b".", mode=0o040755, ino=14)                                                            # nothing: "." has no name
    b += newc(b"../up", b"u", mode=0o100644, ino=15)
    pos = len(b) - 4 - 0
    b += TRAILERS["newc"]
    out["links"] = (bytes(b), [])                                                                      # checked by hand below
    return out


def test_crafted(exe: Path, work: Path) -> dict[str, Path]:
    d = work / "crafted"
    d.mkdir()
    cases = crafted()
    paths = {n: d / f"{n}.cpio" for n in cases}
    for n, (data, _) in cases.items():
        paths[n].write_bytes(data)
    res = dict(zip(cases, parse(exe, list(paths.values()))))
    for n, (_, want) in cases.items():
        if n == "links":
            continue
        blk = res[n]
        assert blk[0].startswith("C rc=0 ") and " dmg=0 " in blk[0], (n, blk[0])
        assert blk[1:] == want, (n, blk[1:], want)
    blk = res["links"]
    names = {bytes.fromhex(ln.split()[0]).decode(): ln.split() for ln in blk[1:]}
    assert blk[0].startswith("C rc=0 n=8 dmg=0 "), blk[0]
    assert names["group_a"][2] == names["group_b"][2] == names["group_c"][2] == "7" and names["group_a"][4] == names["group_c"][4], names["group_a"]   # the links share the data
    assert names["lonely"][2] == "0" and int(names["sym"][1]) & SYM and names["sym"][9] == b"target/x".hex() and int(names["dev"][1]) & SPECIAL, names
    assert int(names["../up"][1]) & 16 and int(names["d/"][1]) & DIR, names.keys()
    cat = bytearray()                                                                                  # an initramfs: several archives, zero padding between them
    for i, fmt in enumerate(("newc", "newc", "newc")):
        cat += newc(b"part%d" % i, b"data%d" % i, ino=i + 1) + TRAILERS["newc"] + b"\0" * (1 + 2 * i)                       # the next archive starts off the 4-byte grid
    (d / "concat.cpio").write_bytes(bytes(cat))
    (d / "stripped.cpio").write_bytes(newc(b"x", b"1", magic=b"07070X") + TRAILERS["newc"])
    (d / "stripped_later.cpio").write_bytes(newc(b"ok", b"1") + newc(b"x", b"1", magic=b"07070X"))
    (d / "tail_compressed.cpio").write_bytes(newc(b"early", b"e") + TRAILERS["newc"] + b"\0\0\0\0" + gzip.compress(newc(b"late", b"l") + TRAILERS["newc"]))
    (d / "lower.cpio").write_bytes(newc(b"low", b"abc", lower=True) + TRAILERS["newc"])
    (d / "devkey.cpio").write_bytes(newc(b"a", mode=0o100644, ino=5, nlink=2, minor=1) + newc(b"b", b"bb", mode=0o100644, ino=5, nlink=2, minor=2) + TRAILERS["newc"])
    (d / "toolong.cpio").write_bytes(newc(b"ok", b"1") + newc(b"n" * 5000, b"2") + newc(b"fine", b"3") + TRAILERS["newc"])
    lo, dk, tl = parse(exe, [d / "lower.cpio", d / "devkey.cpio", d / "toolong.cpio"])
    assert lo[0].startswith("C rc=0 n=1 dmg=0 ") and lo[1].split()[2] == "3", lo
    assert dk[0].startswith("C rc=0 n=2 dmg=0 ") and [ln.split()[2] for ln in dk[1:]] == ["0", "2"], dk                # the same inode number on another device: another file
    assert tl[0].startswith("C rc=0 n=2 dmg=0 skip=1 "), tl[0]
    c, s, sl, tc = parse(exe, [d / "concat.cpio", d / "stripped.cpio", d / "stripped_later.cpio", d / "tail_compressed.cpio"])
    assert c[0].startswith("C rc=0 n=3 dmg=0 ") and [bytes.fromhex(x.split()[0]) for x in c[1:]] == [b"part0", b"part1", b"part2"], c
    assert s[0].startswith(f"C rc={EOPNOTSUPP} ") and sl[0].startswith("C rc=0 n=1 dmg=0 skip=0 uns=1 "), (s[0], sl[0])
    assert tc[0].startswith("C rc=0 n=1 dmg=0 skip=0 uns=1 "), tc[0]
    for extra in ("lower", "devkey", "toolong", "stripped", "stripped_later"):
        paths[extra] = d / f"{extra}.cpio"
    paths["concat"] = d / "concat.cpio"
    paths["tail"] = d / "tail_compressed.cpio"
    print(f"[PASS] CP2. {len(cases) + 4} hand-made archives: four formats, hard-link groups, '.' / '../' names, concatenated archives, stripped and compressed parts")
    return paths


def test_damage(exe: Path, work: Path) -> None:
    good = newc(b"m0", b"data0") + newc(b"m1", b"data1") + newc(b"m2", b"data2")
    full = good + TRAILERS["newc"]
    cases: dict[str, tuple[bytes, str, int, int]] = {}
    cases["intact"] = (full, "0", 3, 0)
    cases["no magic"] = (b"hello, this is not an archive at all" * 5, str(EINVAL), 0, 0)
    cases["empty file"] = (b"", str(EINVAL), 0, 0)
    cases["only trailer"] = (TRAILERS["newc"], "0", 0, 0)
    cases["no trailer"] = (good, "0", 3, 0)
    cases["bad header after members"] = (good + b"070701" + b"ZZZZZZZZ" * 13 + full, "0", 3, 1)
    cases["bad magic after members"] = (good + b"junk" * 40, "0", 3, 1)
    cases["junk after the trailer"] = (full + b"junk" * 40, "0", 3, 0)
    cases["odc digit 9"] = (good + odc(b"x", b"y").replace(b"070707", b"070707", 1)[:36] + b"000009" + odc(b"x", b"y")[42:], "0", 3, 1)
    cases["cut member"] = (good[:-6], "0", 3, 1)
    cases["cut name"] = (good + newc(b"cut_name_here", b"x")[:116], "0", 3, 1)
    cases["cut header"] = (good + newc(b"cut", b"x")[:60], "0", 3, 1)
    cases["name without NUL"] = (good + newc(b"nonul", b"x", nul=False, namesize=5), "0", 3, 1)
    cases["name size zero"] = (good + newc(b"zero", b"x", namesize=0), "0", 3, 1)
    cases["name size huge"] = (good + newc(b"huge", b"x", namesize=0xFFFFFFF0), "0", 3, 1)
    cases["size huge"] = (good + newc(b"big", b"x", size=0xFFFFFFF0), "0", 4, 1)
    cases["stripped first"] = (newc(b"x", b"1", magic=b"07070X"), str(EOPNOTSUPP), 0, 0)
    paths = []
    d = work / "damage"
    d.mkdir()
    for i, (data, *_) in enumerate(cases.values()):
        (d / f"{i}.cpio").write_bytes(data)
        paths.append(d / f"{i}.cpio")
    for (n, (_, rc, cnt, dmg)), blk in zip(cases.items(), parse(exe, paths)):
        assert blk[0].startswith(f"C rc={rc} n={cnt} dmg={dmg} "), (n, blk[0])
    last = parse(exe, [paths[9]])[0][-1].split()
    assert int(last[1]) & TRUNC, last
    print(f"[PASS] CP3. {len(cases)} damaged / foreign inputs: earlier members kept and damage reported, non-cpio refused, stripped archives -EOPNOTSUPP")


def mutants_of(rnd: random.Random, data: bytes) -> bytes:
    b = bytearray(data)
    k = rnd.randrange(6)
    if k == 0 and b:
        for _ in range(rnd.randrange(1, 9)):
            b[rnd.randrange(len(b))] = rnd.randrange(256)
    elif k == 1:
        b = b[:rnd.randrange(len(b) + 1)]
    elif k == 2 and len(b) > 120:                                                                       # a header field of a newc archive set to an extreme
        pos = b.find(b"070701", rnd.randrange(len(b) - 110))
        if pos >= 0 and pos + 110 <= len(b):
            field = rnd.choice((6, 14 + 8 * 4, 14 + 8 * 5 + 8, 6 + 8 * 11))
            b[pos + field:pos + field + 8] = rnd.choice((b"FFFFFFFF", b"00000000", b"7FFFFFFF", b"80000000", b"0000FFFF"))
    elif k == 3 and b:
        for _ in range(rnd.randrange(1, 30)):
            b[rnd.randrange(len(b))] ^= 1 << rnd.randrange(8)
    elif k == 4 and len(b) > 30:
        pos = rnd.randrange(len(b) - 26)
        b[pos:pos + 2] = rnd.choice((b"\x71\xc7", b"\xc7\x71", b"07", b"\0\0"))
    else:
        i = rnd.randrange(len(b) + 1)
        b[i:i + 120] = bytes(120)
    return bytes(b)


def test_fuzz(exe: Path, work: Path, seeds_from: list[Path]) -> None:
    rnd = random.Random(0xC91)
    seeds = [p.read_bytes() for p in seeds_from if p.stat().st_size < 400000]
    done, faults = 0, []
    for _ in range(0, 1500, 50):
        batch = []
        for j in range(50):
            data = mutants_of(rnd, rnd.choice(seeds))
            q = work / f"fz_{j}.cpio"
            q.write_bytes(data)
            batch.append((q, len(data)))
        for (q, n), blk in zip(batch, parse(exe, [q for q, _ in batch])):
            done += 1
            if "fault" in blk[0]:
                faults.append((q.name, blk[0]))
                continue
            assert blk[0].split()[1] in ("rc=0", f"rc={EINVAL}", f"rc={EOPNOTSUPP}"), blk[0]
            for ln in blk[1:]:
                f = ln.split()
                size, off, flags = int(f[2]), int(f[4]), int(f[1])
                assert off <= n and (flags & (SYM | DIR | SPECIAL) or off + size <= n), f"member outside the data ({n} B): {ln[:80]}"
    assert not faults, faults[:3]
    print(f"[PASS] CP4. {done} mutants / forged size fields: no fault, no member outside the data")


def vfs_files(d: Path, corpus: dict[str, Path]) -> list[str]:
    """The folder of the VFS test (no blanks in names: the harness separates by blanks) and the names of the archives that must open."""
    d.mkdir()
    src = d.parent / "vfs_src"
    src.mkdir()
    files = {k: v for k, v in tree(src).items() if " " not in k}
    (src / "sp ace").unlink()
    write_cpio(src, d / "plain.cpio", "newc")
    raw = (d / "plain.cpio").read_bytes()
    shutil.copy(d / "plain.cpio", d / "renamed.dat")
    (d / "odc.cpio").write_bytes(newc(b"a.txt", b"AAA") + TRAILERS["newc"])
    for ext, b in packed(raw).items():
        (d / f"z.cpio.{ext}").write_bytes(b)
        (d / f"z_as_{ext}.dat").write_bytes(b)
    (d / "text.cpio").write_bytes(b"070701 looks like a header but is text\n" * 10)
    (d / "plain.txt").write_bytes(b"just text\n")
    return sorted(n for n in os.listdir(d) if n.startswith(("plain.cpio", "z", "renamed", "odc")))


def test_vfs(exe: Path, work: Path, corpus: dict[str, Path]) -> list[str]:
    d = work / "vfs"
    opened = vfs_files(d, corpus)
    ref = disk_state(_extract_of(d / "plain.cpio", work / "vfs_ref"))
    files = {k: v for k, v in ref.items() if v[0] == "f"}
    script = f"N {d}\n"
    for n in sorted(os.listdir(d)):
        script += f"E {n}\n" + "".join(f"X {k}\n" for k in files if "/" not in k and n in opened and n != "odc.cpio") + "U\n"
    out = V.run(exe, script)[1:]
    i = 0
    top = {k: v for k, v in files.items() if "/" not in k}
    for n in sorted(os.listdir(d)):
        e = out[i]
        if n == "odc.cpio":
            assert e.startswith("E r=1 ") and kids(e) == {b"a.txt": ("f", 3)}, e[:120]
            i += 2
        elif n in opened:
            assert e.startswith("E r=1 "), (n, e[:120])
            got = kids(e)
            assert {k.encode() for k in top} <= set(got), (n, sorted(got))
            for k, (_, data, _) in top.items():
                assert got[k.encode()] == ("f", len(data)), (n, k, got[k.encode()])
            for j, (k, (_, data, _)) in enumerate(top.items()):
                assert out[i + 1 + j] == f"X r=0 len={len(data)} crc={zlib.crc32(data)}", (n, k, out[i + 1 + j])
            i += 2 + len(top)
        elif n == "text.cpio":
            assert e.startswith("E r=4 "), (n, e[:100])
            i += 2
        else:
            assert e.startswith("E r=0 "), (n, e[:100])
            i += 2
    print(f"[PASS] CP5. {len(opened)} cpio files (plain, renamed, gz / bz2 / xz / lzma / zst) enter by contents; members extract exactly; text with a header-like start is r=4 / a file")
    return opened


def test_unpack(work: Path) -> None:
    src = work / "unp_src"
    src.mkdir()
    tree(src)
    exe = US.build(work / "ux86")
    d = work / "unp"
    d.mkdir()
    script, expect = "", {}
    for fmt in ("newc", "odc", "bin"):
        write_cpio(src, d / f"{fmt}.cpio", fmt)
        o = work / "o" / fmt
        o.mkdir(parents=True)
        script += US.U(d / f"{fmt}.cpio", o, smart=0)
        expect[fmt] = disk_state(_extract_of(d / f"{fmt}.cpio", work / "ref" / fmt))
    zr = d / "z.cpio.gz"
    zr.write_bytes(gzip.compress((d / "newc.cpio").read_bytes()))
    (work / "o" / "z").mkdir()
    script += US.U(zr, work / "o" / "z", smart=0) + f"T {d / 'newc.cpio'}\nT {zr}\n"
    res = US.run(exe, script)
    for k, fmt in enumerate(("newc", "odc", "bin")):
        assert US.kv(res[k])["rc"] == 0, res[k]
        got = {p: v for p, v in disk_state(work / "o" / fmt).items() if v[0] in "fld"}
        for p, v in expect[fmt].items():
            if v[0] == "s":
                continue
            assert p in got and got[p][:2] == v[:2], (fmt, p, got.get(p), v)
    assert US.kv(res[3])["rc"] == 0 and disk_state(work / "o" / "z").keys() >= {p for p, v in expect["newc"].items() if v[0] == "f"}, res[3]
    assert US.kv(res[4])["rc"] == 0 and US.kv(res[5])["rc"] == 0, res[4:6]
    print("[PASS] CP6. cpio archives (newc, odc, bin, gzipped) unpack to the tree cpio -idm leaves and pass the test")


def test_aarch64(x86: Path, work: Path, paths: list[Path]) -> None:
    if not H.available("aarch64"):
        print("[SKIP] CP7. aarch64 toolchain / qemu-user missing")
        return
    assert parse(build(work / "a64", "aarch64"), paths, "aarch64") == parse(x86, paths), "aarch64 and x86_64 disagree"
    d = work / "vfs"
    script = f"N {d}\n" + "".join(f"E {n}\nL\nU\n" for n in ("plain.cpio", "z.cpio.gz", "z.cpio.xz"))
    assert V.run(V.build(work / "a64v", "aarch64"), script, "aarch64") == V.run(V.build(work / "x64v"), script), "aarch64 and x86_64 disagree on the folder"
    print(f"[PASS] CP7. {len(paths)} archives parse and list identically under qemu-aarch64")


MUTANTS: list[tuple[str, str, str]] = []                                                               # filled with the sources in place (see MUTANTS_SRC)


def test_mutants(work: Path, paths: list[Path]) -> None:
    from cpio_mut import MUT_SRC, MUTANTS as MUT
    texts = {f: (ROOT / f).read_text() for f in MUT_SRC}
    for name, f, old, _ in MUT:
        assert old in texts[f], f"mutation anchor vanished: {name}"
    base = parse(build(work / "mbase"), paths)
    survivors: list[str] = []

    def job(i: int, name: str, f: str, old: str, new: str):
        def go() -> None:
            d = work / f"m{i}"
            d.mkdir()
            p = d / Path(f).name
            p.write_text(texts[f].replace(old, new, 1))
            try:
                exe = H.build("x86_64", d, [str(p) if s == f else s for s in SRCS], cflags=["-I", str(ROOT / "tests/harness"), "-DWITH_CPIO"])
                same = parse(exe, paths, timeout=30) == base
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError):
                same = False
            if same:
                survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUT)])
    assert not survivors, f"mutants not noticed: {sorted(survivors)}"
    print(f"[PASS] CP8. {len(MUT)}/{len(MUT)} mutants of arc_cpio.c / arc_cpio_hdr.c are noticed")


def main() -> None:
    with H.workdir() as d:
        w = Path(d).resolve()
        exe = build(w / "x86")
        corpus = test_corpus(exe, w)
        crafted_paths = test_crafted(exe, w)
        test_damage(exe, w)
        small = [p for p in corpus.values() if p.stat().st_size < 400000]
        test_fuzz(exe, w, list(crafted_paths.values()) + small)
        test_vfs(V.build(w / "vfs86"), w, corpus)
        test_unpack(w)
        every = list(crafted_paths.values()) + small + sorted((w / "damage").glob("*.cpio"))
        test_aarch64(exe, w, every)
        test_mutants(w, every)
    print("ALL C ARC CPIO TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
