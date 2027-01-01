#!/usr/bin/env python3
"""The persistent index of compressed archives (src/fs/arc_cache.c) and lazy extraction (src/fs/arc_extract.c on a lazy ArcSource).

AC1 .tar.gz / .tar.xz / .tar.bz2 / .tar.lzma / .tar.zst and plain .gz / .xz / .bz2: after a full open the index is stored; arc_cache_load gives the
    same listing (names, flags, sizes, offsets, times, modes, links, the ".." member) with a lazy source of the unpacked length, and every member
    extracted lazily has the bytes of the full open; an archive below 2 MiB unpacked is not stored
AC2 the key: a new mtime (seconds or a microsecond), one more byte, other bytes at the head or the tail (mtime restored) - each a miss; the old state again is a hit
AC3 a damaged cache - any byte of the header, an item, a name or the checksum flipped, cut short, grown, emptied, a symlink, a folder in its place -
    is a miss, never a fault; the next store replaces it; a cache folder that cannot be made is a store error, nothing more
AC3b crafted caches that pass the checksums (names outside the arena, no NUL, a name that normalises to nothing, a member past the stream)
AC4 the lazy budget: members ending past it are -EFBIG (the virtual folder unpacks the archive then), members before it are read; the budgets per codec
AC5 qemu-aarch64 stores and loads the same;  AC7 / AC8 the access points of a .tar.gz, a multi-block .tar.xz, a .tar.bz2, a .tar.zst of frames;  AC9 the streaming open
AC6 mutation check (tests/arccache_mut.py)
"""

import os
import shutil
import struct
import sys
import zlib
from pathlib import Path

import c_harness as H
from arccache_support import MIB, build, corpus, run, same_listing, slot_files, tamper, utime_shift


def roundtrip(exe: Path, arcs: dict[str, Path], cache: Path) -> dict[str, list[str]]:
    script = "".join(f"O {p}\nL {p}\nF {p}\n" for p in arcs.values())
    out = run(exe, script, cache)
    blocks, cur = {}, None
    names = iter(arcs)
    for ln in out:
        if ln.startswith("O "):
            cur = next(names)
            blocks[cur] = {"O": ln, "L": [], "F": []}
            key = None
        elif ln.startswith(("L ", "F ")):
            key = ln[0]
            blocks[cur][key].append(ln)
        else:
            blocks[cur][key].append(ln)
    return blocks


def test_roundtrip(exe: Path, arcs: dict[str, Path], cache: Path) -> None:
    blocks = roundtrip(exe, arcs, cache)
    for name, b in blocks.items():
        if name.startswith("small"):
            assert " s=0 " in b["O"] and b["L"][0].startswith("L r=0 "), (name, b["O"], b["L"][:1])
            continue
        assert " s=1 " in b["O"] and b["O"].startswith("O r=0 "), (name, b["O"])
        head, full = b["L"][0], b["F"][0]
        assert head.startswith("L r=1 ") and " lazy=1 " in head, (name, head)
        assert head.split(" len=")[1].split()[0] == full.split(" len=")[1].split()[0], (name, head, full)
        assert same_listing(b["L"], b["F"]), (name, [x for x in zip(b["L"], b["F"]) if x[0] != x[1]][:3])
        assert all(ln.startswith("X r=0 ") for ln in b["L"] if ln.startswith("X ")), (name, [ln for ln in b["L"] if ln.startswith("X ")])
    tars = [n for n in blocks if ".tar." in n]
    assert any("up.txt" in ln and " 16 " in ln for ln in blocks[tars[0]]["L"]), "the '..' member is listed with ARC_F_UNSAFE"
    print(f"[PASS] AC1. {len(blocks) - 1} compressed archives: the cached index lists exactly what a full open lists and every member reads "
          "lazily to the same bytes; below 2 MiB nothing is stored")


def test_key(exe: Path, arcs: dict[str, Path], cache: Path) -> None:
    p = arcs["a.tar.gz"]
    orig = p.read_bytes()
    st = p.stat()

    def load() -> str:
        return run(exe, f"L {p}\n", cache)[0]

    run(exe, f"O {p}\n", cache)                                         # an archive of another test can have taken the slot (32 of them, picked by the inode)
    assert load().startswith("L r=1 ")
    for delta in (2, 0.000001):
        utime_shift(p, delta)
        assert load().startswith("L r=0 "), f"an mtime moved by {delta} s must miss"
        os.utime(p, ns=(st.st_atime_ns, st.st_mtime_ns))
        assert load().startswith("L r=1 "), "the old mtime again is a hit"
    for change, what in ((orig + b"\0", "one more byte"), (orig[:100] + bytes([orig[100] ^ 1]) + orig[101:], "a byte at the head"),
                         (orig[:-3] + bytes([orig[-3] ^ 1]) + orig[-2:], "a byte at the tail")):
        p.write_bytes(change)
        os.utime(p, ns=(st.st_atime_ns, st.st_mtime_ns))
        assert load().startswith("L r=0 "), f"{what} must miss"
    p.write_bytes(orig)
    os.utime(p, ns=(st.st_atime_ns, st.st_mtime_ns))
    assert load().startswith("L r=1 ")
    print("[PASS] AC2. a new mtime (2 s, 1 us), one more byte, a byte changed at the head or at the tail (mtime restored): misses; the old file again: a hit")


def test_damage(exe: Path, arcs: dict[str, Path], cache: Path) -> None:
    p = arcs["a.tar.xz"]
    run(exe, f"O {p}\n", cache)
    f = max(slot_files(cache), key=lambda q: q.stat().st_mtime_ns)
    size = f.stat().st_size
    positions = list(range(0, 128, 3)) + [128 + 56 * k + o for k in (0, 1, 5) for o in (0, 4, 8, 16, 40, 48, 50)] + [size - 1, size - 7, size // 2]
    for pos in positions:
        good = tamper(f, pos)
        out = run(exe, f"L {p}\n", cache)
        assert out[0].startswith("L r=0 ") or out[0].startswith("L r=-"), (pos, out[0])
        f.write_bytes(good)
    good = f.read_bytes()
    for bad in (good[: size // 2], good + b"x" * 9, b"", good[:127]):
        f.write_bytes(bad)
        assert not run(exe, f"L {p}\n", cache)[0].startswith("L r=1 "), len(bad)
    f.unlink()
    os.symlink(arcs["a.tar.gz"], f)
    assert not run(exe, f"L {p}\n", cache)[0].startswith("L r=1 "), "a symlink in place of the cache is never followed"
    f.unlink()
    f.mkdir()
    assert not run(exe, f"L {p}\n", cache)[0].startswith("L r=1 ")
    f.rmdir()
    out = run(exe, f"O {p}\nL {p}\n", cache)
    assert " s=1 " in out[0] and out[1].startswith("L r=1 "), out[:2]
    blocked = cache / "blocked"
    blocked.write_text("a file where the cache folder should be")
    out = run(exe, f"O {p}\n", blocked)
    assert out[0].startswith("O r=0 ") and " s=-" in out[0], out[0]
    print(f"[PASS] AC3. {len(positions)} flipped bytes, cut / grown / empty caches, a symlink and a folder in place: misses, no fault; "
          "the next store replaces it; an unusable cache folder is a store error")


def test_crafted(exe: Path, arcs: dict[str, Path], cache: Path) -> None:
    """caches with valid checksums but contents a store never writes: a name or link outside the arena or without its NUL, a name that normalises to
    nothing, a member past the end of the unpacked stream - misses, or (the last) a member that fails to read, never a fault"""
    p = arcs["a.tar.gz"]
    run(exe, f"O {p}\n", cache)
    f = max(slot_files(cache), key=lambda q: q.stat().st_mtime_ns)
    good = f.read_bytes()
    count, names_len = struct.unpack_from("<I", good, 60)[0], struct.unpack_from("<Q", good, 72)[0]
    arena = 128 + 56 * count
    cases = {"name outside": lambda b: struct.pack_into("<I", b, 128, names_len + 5), "link outside": lambda b: struct.pack_into("<I", b, 132, names_len),
             "no NUL": lambda b: b.__setitem__(slice(len(b) - 1, len(b)), b"x"), "empty name": lambda b: b.__setitem__(slice(arena, arena + 1), b"\0"),
             "dot name": lambda b: b.__setitem__(slice(arena, arena + 3), b"./\0")}                          # the first name is "d/"
    for what, edit in cases.items():
        b = bytearray(good)
        edit(b)
        f.write_bytes(recrc(bytes(b)))
        assert not run(exe, f"L {p}\n", cache)[0].startswith("L r=1 "), what
    b = bytearray(good)                                                  # the last member made longer than the stream holds
    ulen = struct.unpack_from("<Q", b, 64)[0]
    files = [i for i in range(count) if not struct.unpack_from("<H", b, 128 + 56 * i + 50)[0] & 0x37]     # a regular member (no dir / link / unsafe / special)
    k = max(files, key=lambda i: struct.unpack_from("<Q", b, 128 + 56 * i + 8)[0])
    off = struct.unpack_from("<Q", b, 128 + 56 * k + 8)[0]
    struct.pack_into("<Q", b, 64, ulen + 4096)
    struct.pack_into("<Q", b, 128 + 56 * k + 16, ulen + 4096 - off)
    f.write_bytes(recrc(bytes(b)))
    out = run(exe, f"L {p}\n", cache)
    assert out[0].startswith("L r=1 ") and any(ln.startswith("X r=-22 ") for ln in out), out[:3]
    f.write_bytes(good)
    print(f"[PASS] AC3b. {len(cases)} caches with valid checksums but impossible names are misses; a member past the stream reads as -EINVAL")


def recrc(b: bytes) -> bytes:
    """the payload and header CRC-32 of a cache recomputed (a deliberately crafted cache that passes the checksums)"""
    out = bytearray(b)
    struct.pack_into("<I", out, 120, zlib.crc32(out[128:]))
    struct.pack_into("<I", out, 124, zlib.crc32(out[:124]))
    return bytes(out)


def test_budget(exe: Path, arcs: dict[str, Path], cache: Path) -> None:
    out = run(exe, "B 2\nB 5\nB 7\nB 9\nB 11\nB 4\nC 1048576\nB 2\nB 9\n", cache)
    b = [int(ln.split()[1]) for ln in out]
    assert b[:6] == [128 * MIB, 512 * MIB, 128 * MIB, 16 * MIB, 128 * MIB, 128 * MIB] and b[6:] == [MIB, MIB], b
    p = arcs["a.tar.gz"]
    run(exe, f"O {p}\n", cache)
    out = run(exe, f"C 1048576\nL {p}\n", cache)
    xs = [ln for ln in out if ln.startswith(("I ", "X "))]
    pairs = [(xs[i], xs[i + 1]) for i in range(len(xs) - 1) if xs[i].startswith("I ") and xs[i + 1].startswith("X ")]
    for item, x in pairs:
        f = item.split()
        end = int(f[3]) + int(f[4])
        assert (x.startswith("X r=-27 ") if end > MIB else x.startswith("X r=0 ")), (item, x)
    assert any(x.startswith("X r=-27 ") for _, x in pairs) and any(x.startswith("X r=0 ") for _, x in pairs)
    print("[PASS] AC4. budgets: gzip / xz / lzma 128 MiB, zstd 512 MiB, bzip2 16 MiB (capped by g_arc_lazy_cap); members ending past it are -EFBIG, "
          "the others read")


def test_points(exe: Path, arcs: dict[str, Path], cache: Path) -> None:
    """AC7: the access points of the first open let a lazy member decode from the last point before it"""
    p = arcs["a.tar.gz"]
    cap = 3 * MIB // 2
    out = run(exe, f"S 262144\nP {p}\nO {p}\nC {cap}\nL {p}\n", cache)
    assert out[0].startswith("P r=0 ") and out[2].startswith("L r=1 "), out[:3]
    xs = [ln for ln in out if ln.startswith("X ")]
    assert xs and all(x.startswith("X r=0 ") for x in xs), xs
    full = run(exe, f"F {p}\n", cache)
    assert same_listing(out[2:], full), "members read through the points equal the full open"
    cpt = [f for f in (cache / "duop" / "arcidx").glob("*.cpt")]
    assert len(cpt) == 1 and oct(cpt[0].stat().st_mode & 0o777) == "0o600", cpt
    good = cpt[0].read_bytes()
    count = struct.unpack_from("<I", good, 60)[0]
    hist = 80 + 32 * count
    for pos, expect in ((hist + 5, "X r=-74 "), (90, "X r=-27 "), (3, "X r=-27 ")):   # a history byte: -EBADMSG; the table or the header: no points
        cpt[0].write_bytes(good[:pos] + bytes([good[pos] ^ 1]) + good[pos + 1:])
        xs = [ln for ln in run(exe, f"C {cap}\nL {p}\n", cache) if ln.startswith("X ")]
        assert any(x.startswith(expect) for x in xs), (pos, xs)
    out = run(exe, f"S 4096\nP {p}\nC {cap}\nL {p}\n", cache)                 # ~830 points: thinned to every other one, the step doubled
    assert same_listing(out[1:], full), "thinned points read the same bytes"
    cpt[0].unlink()
    xs = [ln for ln in run(exe, f"C {cap}\nL {p}\n", cache) if ln.startswith("X ")]
    assert any(x.startswith("X r=-27 ") for x in xs), "without points the far members are past the budget again"
    g = arcs["one.bin.gz"]
    out = run(exe, f"S 262144\nP {g}\nO {g}\nC {cap}\nL {g}\n", cache)
    assert out[2].startswith("L r=1 ") and any(ln.startswith("X r=-27 ") for ln in out), "a single 3 MiB member stays past a 1.5 MiB budget"
    print(f"[PASS] AC7. access points (every 256 KiB): every member of a lazy .tar.gz reads within a 1.5 MiB budget; a damaged history is -EBADMSG, "
          f"a damaged table or header or no points file falls back to decoding from the start ({count} points)")


def test_points_xz_bz2(exe: Path, arcs: dict[str, Path], cache: Path) -> None:
    """AC8: the points of a multi-block .tar.xz, a .tar.bz2 and a .tar.zst of many frames bring far members within the budget as well"""
    for name, cap in (("b.tar.xz", 3 * MIB // 2), ("a.tar.bz2", 5 * MIB // 2), ("b.tar.zst", 3 * MIB // 2)):
        if name not in arcs:
            print(f"[SKIP] AC8 {name}: no tool to write it")
            continue
        p = arcs[name]
        before = [ln for ln in run(exe, f"O {p}\nC {cap}\nL {p}\n", cache) if ln.startswith("X ")]
        assert any(x.startswith("X r=-27 ") for x in before), (name, "without points a far member is past the budget")
        out = run(exe, f"S 262144\nP {p}\nC {cap}\nL {p}\n", cache)
        assert out[0].startswith("P r=0 "), out[0]
        assert all(x.startswith("X r=0 ") for x in out if x.startswith("X ")), (name, [x for x in out if x.startswith("X ")])
        assert same_listing(out[1:], run(exe, f"F {p}\n", cache)), name
    print("[PASS] AC8. a .tar.xz of 256 KiB blocks, a .tar.bz2 and a .tar.zst of 256 KiB frames: without points a far member is -EFBIG, with them every member reads within the budget")


def test_streaming(exe: Path, arcs: dict[str, Path], cache: Path) -> None:
    """AC9: the worker's streaming open leaves in the cache the index a full open builds (no temporary file); a cancel or a damaged stream leaves none"""
    n = 0
    for name, p in arcs.items():
        if name.startswith("small"):
            continue
        out = run(exe, f"I {p}\nL {p}\n", cache / name)
        assert out[0].startswith("I r=0 ") and out[1].startswith("L r=1 "), (name, out[:2])
        assert same_listing(out[1:], run(exe, f"F {p}\n", cache)), name
        n += 1
    p = arcs["a.tar.gz"]
    out = run(exe, f"K 100000\nI {p}\nL {p}\n", cache / "cancel")
    assert out[0].startswith("I r=-125 ") and out[1].startswith("L r=0 "), out[:2]
    cut = p.parent / "cut.tar.gz"
    cut.write_bytes(p.read_bytes()[: p.stat().st_size * 2 // 3])
    out = run(exe, f"I {cut}\nL {cut}\n", cache / "cut")
    assert out[0].startswith("I r=-") and out[1].startswith("L r=0 "), out[:2]
    small = arcs["small.tar.gz"]
    out = run(exe, f"I {small}\nL {small}\n", cache / "small")
    assert out[0].startswith("I r=0 ") and out[1].startswith("L r=1 "), ("the streaming open stores even a small index: it is the way to the UI", out[:2])
    print(f"[PASS] AC9. the streaming open of {n} compressed archives leaves the full open's index in the cache; a cancel or a cut stream leaves none")


def main() -> None:
    with H.workdir() as d:
        w = Path(d).resolve()
        exe = build(w / "x86")
        arcs = corpus(w / "arcs")
        cache = w / "cache"
        test_roundtrip(exe, arcs, cache)
        test_key(exe, arcs, cache)
        test_damage(exe, arcs, cache)
        test_crafted(exe, arcs, cache)
        test_budget(exe, arcs, cache)
        test_points(exe, arcs, cache)
        test_points_xz_bz2(exe, arcs, cache)
        test_streaming(exe, arcs, cache)
        if H.available("aarch64"):
            a64, c64 = build(w / "a64", "aarch64"), w / "cache64"
            script = "".join(f"O {p}\nL {p}\n" for n, p in arcs.items() if n in ("a.tar.gz", "a.tar.xz", "one.bin.bz2"))
            assert run(a64, script, c64, "aarch64", 900) == run(exe, script, w / "cache86"), "aarch64 and x86_64 disagree"
            print("[PASS] AC5. qemu-aarch64 stores and loads the same")
        else:
            print("[SKIP] AC5: aarch64 toolchain/qemu not installed")
        from arccache_mut import test_mutants
        test_mutants(w, arcs)
        shutil.rmtree(cache, ignore_errors=True)
    print("ALL C ARC CACHE TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
