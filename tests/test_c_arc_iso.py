#!/usr/bin/env python3
"""src/fs/arc_iso.c + arc_iso_rr.c + arc_iso_name.c: .iso disc images in the archive layer (docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 5) - ISO 9660 with Rock Ridge (names, permissions,
symlinks, times, relocated folders, continuation areas), Joliet (UCS-2) and plain ISO names; members in place, no decoder.

IS1 images of genisoimage and xorriso (plain, -R, -J, -R -J, a 12-level tree that needs relocation, 2500 files in one folder, a 5 MiB file): the members equal what isoinfo
    lists and prints, and (Rock Ridge) the source tree - names, bytes, symlink targets, permission bits
IS2 hand-made images: Rock Ridge names in several entries and in continuation areas, symlink components, devices, an empty file with any extent, files in several extents, a relocated
    folder, folders that point at each other
IS3 damage: a cut image, an extent past the end, bad records, no descriptor (-EINVAL), a block size that is none;  IS4 1500 mutants on a guard page: never a fault, never a member outside the image
IS5 the virtual folder: an .iso (also renamed, no extension) is entered by its contents, members extract exactly, text with "CD001" elsewhere is a file
IS6 unpack and test equal what xorriso extracts;  IS7 aarch64 (qemu-user) equals x86_64;  IS8 mutation check (tests/iso_mut.py);  IS9 edge images, one rule each (tests/iso_edge.py)
"""

import os
import random
import re
import shutil
import subprocess
import sys
import zlib
from pathlib import Path

import arcunp_support as US
import c_harness as H
import iso_craft as C
import iso_edge as E
import test_c_arc_vfs as V
from iso_support import Image, SECTOR, dir_extent, dot_records, rec
from test_c_arc_detect import kids

ROOT = H.ROOT
SRCS = ["tests/harness/arcparse_cli.c", "src/fs/arc_iso.c", "src/fs/arc_iso_rr.c", "src/fs/arc_iso_name.c", "src/fs/arc_index.c", "src/core/hash.c", "src/core/string.c", "src/core/utf8.c",
        "src/core/memory.c", "src/core/syscall.c", "src/core/try_rt.c", "src/core/mem_prims.c"]
SYM, DIR, SPECIAL, TRUNC = 2, 1, 32, 64
EINVAL, EFBIG = -22, -27
README = b"read me\n" * 40


def build(work: Path, arch: str = "x86_64", srcs: list[str] | None = None) -> Path:
    work.mkdir(parents=True, exist_ok=True)
    return H.build(arch, work, srcs or SRCS, cflags=["-I", str(ROOT / "tests/harness"), "-DWITH_ISO"])


def parse(exe: Path, paths: list, arch: str = "x86_64", timeout: int = 300) -> list[list[str]]:
    """One block per image path; a str item is a raw script line (\"D <n>\": the folder limit of the parses behind it)."""
    res = H.run(arch, exe, [], "".join(p if isinstance(p, str) else f"I {p}\n" for p in paths).encode(), timeout=timeout)
    assert res.returncode == 0, res.stderr[-300:]
    blocks: list[list[str]] = []
    for line in res.stdout.decode().splitlines():
        if line.startswith("I "):
            blocks.append([line])
        else:
            blocks[-1].append(line)
    assert len(blocks) == sum(not isinstance(p, str) for p in paths), (len(blocks), len(paths))
    return blocks


def entries(blk: list[str]) -> dict[str, list[int]]:
    """{name (a folder with its '/'): [flags, size, off, mtime, mode]} of a parse block; the link target is under 'name->'."""
    out = {}
    for ln in blk[1:]:
        f = ln.split()
        out[bytes.fromhex(f[0]).decode()] = [int(f[1]), int(f[2]), int(f[4]), int(f[5]), int(f[6])]
        if f[9] != "-":
            out[bytes.fromhex(f[0]).decode() + "->"] = [bytes.fromhex(f[9]).decode()]
    return out


def source_tree(src: Path, links: bool, joliet_safe: bool) -> dict[str, bytes]:
    rnd = random.Random(21)
    files = {"docs/readme.txt": README, "docs/guide/ch1.md": rnd.randbytes(70001), "empty": b"", "bin/tool": rnd.randbytes(3000), "Ünï-é-日本.txt": "unicode ✓\n".encode(),
             "n" * (50 if joliet_safe else 120) + ".txt": b"long name\n", "x" * 3 + ".y": b"short"}
    files.update({f"many/f{i:04d}": b"%d" % i for i in range(2500)})
    files["/".join(f"d{i}" for i in range(1, 13 if links else 7)) + "/leaf"] = b"deep leaf\n"      # ISO 9660 trees are 8 levels deep; Rock Ridge relocates the rest
    files["big.bin"] = rnd.randbytes(5 * 1024 * 1024 + 123)
    for n, b in files.items():
        p = src / n
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(b)
        p.chmod(0o755 if n == "bin/tool" else 0o644)
        os.utime(p, (C.T0, C.T0))
    if links:
        os.symlink("docs/readme.txt", src / "link")
        os.symlink("docs", src / "dlink")
        os.symlink("/etc/hostname", src / "abs")
        os.link(src / "empty", src / "hardlink")
    return files


def make_image(tool: str, src: Path, out: Path, *opts: str) -> None:
    cmd = ["genisoimage", "-quiet", *opts, "-o", str(out), str(src)] if tool == "gen" else ["xorriso", "-as", "mkisofs", "-quiet", *opts, "-o", str(out), str(src)]
    subprocess.run(cmd, check=True, capture_output=True)


def isoinfo(img: Path, mode: str, *args: str) -> bytes:
    return subprocess.run(["isoinfo", *([mode] if mode else []), *args, "-i", str(img)], check=True, capture_output=True).stdout


def ref_names(img: Path, mode: str) -> set[str]:
    out = set()
    for p in isoinfo(img, mode, "-f").decode(errors="surrogateescape").split("\n"):
        p = re.sub(r";\d+$", "", p.lstrip("/"))
        if p:
            out.add(p[:-1] if p.endswith(".") and mode == "" else p)
    return out


def test_real(exe: Path, work: Path) -> dict[str, Path]:
    d = work / "real"
    d.mkdir()
    rr_src, j_src, plain_src = d / "rr_src", d / "j_src", d / "plain_src"
    rr_src.mkdir(), j_src.mkdir(), plain_src.mkdir()
    rr_files = source_tree(rr_src, True, False)
    j_files = source_tree(j_src, False, True)
    for n, b in {"README.TXT": b"plain readme", "DIR/FILE.DAT": b"data" * 100, "A.B": b"ab", "NOEXT": b"no extension"}.items():
        (plain_src / n).parent.mkdir(parents=True, exist_ok=True)
        (plain_src / n).write_bytes(b)
    imgs = {"rr": ("gen", rr_src, ["-R", "-iso-level", "3"], "-R"), "rrj": ("gen", rr_src, ["-R", "-J", "-iso-level", "3"], "-R"), "joliet": ("gen", j_src, ["-J", "-iso-level", "3"], "-J"),
            "plain": ("gen", plain_src, [], ""), "xrr": ("xor", rr_src, ["-R", "-J", "-iso-level", "3"], "-R")}
    paths = {}
    for k, (tool, src, opts, mode) in imgs.items():
        paths[k] = d / f"{k}.iso"
        make_image(tool, src, paths[k], *opts)
    total = 0
    for (k, (tool, src, opts, mode)), blk in zip(imgs.items(), parse(exe, list(paths.values()))):
        assert blk[0].startswith("I rc=0 ") and " dmg=0 " in blk[0], (k, blk[0])
        ent = entries(blk)
        raw = paths[k].read_bytes()
        got = {n.rstrip("/") for n in ent if not n.endswith("->")} - {".rr_moved", "rr_moved"}
        if mode:                                                                                          # isoinfo does not follow relocated folders and mangles Unicode: the source tree is the reference
            want = {str(q.relative_to(src)) for q in src.rglob("*")}
        else:
            want = {w for w in ref_names(paths[k], mode) if not w.startswith(".rr_moved") and not w.startswith("rr_moved")}
        assert got == want, (k, sorted(got ^ want)[:6])
        files = rr_files if src == rr_src else j_files if src == j_src else None
        for n in got:
            flags, size, off, mtime, pmode = ent.get(n, ent.get(n + "/"))
            if flags & DIR or flags & SYM:
                continue
            data = raw[off:off + size]
            if not mode and size < 100000:
                assert data == isoinfo(paths[k], mode, "-x", "/" + n + ("" if "." in n.rsplit("/", 1)[-1] else ".") + ";1"), (k, n)
            if files is not None and n in files:
                assert data == files[n] and mtime == C.T0, (k, n, mtime)                                      # the record date (with its GMT offset) or the TF entry
                total += 1
        if k in ("rr", "rrj", "xrr"):
            assert ent["link->"] == ["docs/readme.txt"] and ent["abs->"] == ["/etc/hostname"] and ent["dlink->"] == ["docs"], (k, ent.get("link->"))
            assert ent["bin/tool"][4] & 0o111 == 0o111 and ent["docs/readme.txt"][4] & 0o111 == 0, (k, ent["bin/tool"])
            assert ent["docs/readme.txt"][3] == C.T0, (k, ent["docs/readme.txt"])
    print(f"[PASS] IS1. {len(paths)} images of genisoimage and xorriso (plain, Rock Ridge, Joliet, both, a relocated 12-level tree, 2500 files in a folder, 5 MiB): {total} files equal their source")
    return paths


def test_crafted(exe: Path, work: Path) -> dict[str, Path]:
    d = work / "crafted"
    d.mkdir()
    img, want = C.rr_basic()
    paths = {"rr_basic": d / "rr_basic.iso"}
    paths["rr_basic"].write_bytes(img)
    special = C.rr_special()
    for k, (b, _) in special.items():
        paths[k] = d / f"{k}.iso"
        paths[k].write_bytes(b)
    res = dict(zip(paths, parse(exe, list(paths.values()))))
    blk = res["rr_basic"]
    assert blk[0].startswith("I rc=0 ") and " dmg=0 " in blk[0], blk[0]
    assert blk[1:] == want, [(a, b) for a, b in zip(blk[1:], want) if a != b][:3]
    m = res["multi"]
    assert m[0].startswith("I rc=0 n=2 dmg=0 skip=0 uns=2 "), m[0]
    ent = entries(m)
    assert ent["big"][1] == 4796 and ent["after"][1] == 700 and "broken" not in ent and "inter" not in ent, ent
    assert set(entries(res["relocated"])) == {"shallow/", "shallow/leaf", ".rr_moved/"}, entries(res["relocated"]).keys()
    assert res["relocated"][0].startswith("I rc=0 n=3 dmg=0 "), res["relocated"][0]
    assert set(entries(res["loops"])) == {"a/", "a/b/", "a/c/", "loop/", "a2/"} and res["loops"][0].startswith("I rc=0 n=5 dmg=0 "), res["loops"][0]
    print(f"[PASS] IS2. {len(paths)} hand-made images: Rock Ridge names / links / CE / SL, extents of one file and of two that are apart, relocated folders, folders that point at each other")
    return paths


def test_damage(exe: Path, work: Path) -> list[Path]:
    img, _ = C.rr_basic()
    cases: dict[str, tuple[bytes, str, int | None]] = {}                                                 # name -> (data, rc, dmg or None)
    cases["intact"] = (img, "0", 0)
    cases["no descriptor"] = (bytes(40 * SECTOR), str(EINVAL), None)
    cases["empty"] = (b"", str(EINVAL), None)
    cases["short"] = (img[:16 * SECTOR + 100], str(EINVAL), None)
    rl = int.from_bytes(img[16 * SECTOR + 158:16 * SECTOR + 162], "little")                              # the root folder's sector
    third = rl * SECTOR + img[rl * SECTOR] + img[rl * SECTOR + img[rl * SECTOR]]                          # the third record, behind "." and ".."
    cases["cut after the root"] = (img[:(rl + 1) * SECTOR], "0", 1)
    cases["cut inside the data"] = (img[:img.index(b"BBBB") + 100], "0", 1)
    cases["block size 0"] = (img[:16 * SECTOR + 128] + bytes(2) + img[16 * SECTOR + 130:], str(EINVAL), None)
    for name, size in (("block size 1000", 1000), ("block size 512", 512)):
        pv = bytearray(img)
        pv[16 * SECTOR + 128:16 * SECTOR + 130] = size.to_bytes(2, "little")
        cases[name] = (bytes(pv), str(EINVAL) if size == 1000 else "0", None)
    r1 = bytearray(img)
    r1[16 * SECTOR + 166:16 * SECTOR + 170] = (50).to_bytes(4, "little")                                   # the root extent is shorter than its records
    cases["root extent too short"] = (bytes(r1), "0", 1)
    r2 = bytearray(img)
    r2[third + 32] = 250                                                                                  # an identifier longer than its record
    cases["identifier past the record"] = (bytes(r2), "0", 1)
    r3 = bytearray(img)
    r3[third] = 20                                                                                        # a record too short to be one
    cases["record too short"] = (bytes(r3), "0", 1)
    r4 = bytearray(img)
    r4[16 * SECTOR + 158:16 * SECTOR + 162] = (10**6).to_bytes(4, "little")
    cases["root past the end"] = (bytes(r4), str(EINVAL), None)
    r5 = bytearray(img)
    r5[third + 2:third + 6] = (10**6).to_bytes(4, "little")                                                # a file whose data lies past the end
    cases["data past the end"] = (bytes(r5), "0", 1)
    out = []
    d = work / "damage"
    d.mkdir()
    for i, (data, *_) in enumerate(cases.values()):
        (d / f"{i}.iso").write_bytes(data)
        out.append(d / f"{i}.iso")
    for (n, (_, rc, dmg)), blk in zip(cases.items(), parse(exe, out)):
        assert blk[0].startswith(f"I rc={rc} "), (n, blk[0])
        if dmg is not None:
            assert f" dmg={dmg} " in blk[0], (n, blk[0])
        if n == "cut inside the data":
            assert entries(blk)["beta.bin"][:2] == [TRUNC, 100], entries(blk)["beta.bin"]                   # the part of the last sector that is there
    print(f"[PASS] IS3. {len(cases)} damaged / foreign images: a cut image, extents past the end and bad records are reported, no descriptor / block size is -EINVAL")
    return out


def test_edges(exe: Path, work: Path) -> list:
    d = work / "edge"
    d.mkdir()
    cases = E.cases()
    paths = {k: d / f"{k}.iso" for k in cases}
    for k, (img, _) in cases.items():
        paths[k].write_bytes(img)
    for k, blk in zip(cases, parse(exe, list(paths.values()))):
        E.check(k, blk, cases[k][1], entries(blk))
    limited = ["D 1000\n", paths["many_folders"], f"D {1 << 21}\n"]
    blk = parse(exe, limited)[0]
    assert blk[0].startswith(f"I rc={EFBIG} "), blk[0]
    print(f"[PASS] IS9. {len(cases)} edge images: dates, Joliet surrogates, Rock Ridge NM / SL / TF / ST / CE chains, SP, sector padding, records across a sector, a cut folder, "
          "a big relocated folder, descriptor order, 1100 folders (-EFBIG over the limit), the path bound")
    return list(paths.values()) + limited


def mutants_of(rnd: random.Random, data: bytes, hot: list[int]) -> bytes:
    b = bytearray(data)
    if not b:
        return bytes(b)

    def at(span: int) -> int:                                                                              # a position near the descriptors and the first folders
        return min(rnd.choice(hot) + rnd.randrange(span), len(b) - 1)

    k = rnd.randrange(5)
    if k == 0:
        for _ in range(rnd.randrange(1, 9)):
            b[at(64)] = rnd.randrange(256)
    elif k == 1:
        b = b[:rnd.randrange(len(b) + 1)]
    elif k == 2:
        pos = at(64)
        b[pos:pos + 4] = rnd.choice((b"\xff\xff\xff\xff", b"\0\0\0\0", b"\xff\xff\xff\x7f", b"\0\0\0\x80", (len(b) // SECTOR).to_bytes(4, "little")))
    elif k == 3:
        for _ in range(rnd.randrange(1, 20)):
            b[at(300)] ^= 1 << rnd.randrange(8)
    else:
        i = at(300)
        b[i:i + 64] = bytes(64)
    return bytes(b)


def test_fuzz(exe: Path, work: Path, seeds: list[Path]) -> None:
    rnd = random.Random(0x150)
    imgs = [p.read_bytes() for p in seeds if p.stat().st_size < 700000]
    hot = [SECTOR * s for s in (16, 17, 18, 24, 25, 26, 27, 28, 29, 30)]
    done, faults = 0, []
    for _ in range(0, 1500, 50):
        batch = []
        for j in range(50):
            data = mutants_of(rnd, rnd.choice(imgs), hot)
            q = work / f"fz_{j}.iso"
            q.write_bytes(data)
            batch.append((q, len(data)))
        for (q, n), blk in zip(batch, parse(exe, [q for q, _ in batch])):
            done += 1
            if "fault" in blk[0]:
                faults.append((q.name, blk[0]))
                continue
            assert blk[0].split()[1] in ("rc=0", f"rc={EINVAL}"), blk[0]
            for ln in blk[1:]:
                f = ln.split()
                size, off, flags = int(f[2]), int(f[4]), int(f[1])
                assert off <= n and (flags & (SYM | DIR | SPECIAL) or off + size <= n), f"member outside the image ({n} B): {ln[:80]}"
    assert not faults, faults[:3]
    print(f"[PASS] IS4. {done} mutated images: no fault, no member outside the image")


def test_vfs(exe: Path, work: Path, real: dict[str, Path]) -> Path:
    d = work / "vfs"
    d.mkdir()
    shutil.copy(real["rrj"], d / "disc.iso")
    shutil.copy(real["rrj"], d / "renamed.dat")
    shutil.copy(real["plain"], d / "noext")
    (d / "text.iso").write_bytes(b"CD001 appears in this text file, but not where a descriptor lives\n" * 50)
    (d / "fake.iso").write_bytes(bytes(40000))
    (d / "plain.txt").write_bytes(b"\x01CD001\x01" + b"text\n" * 20)
    names = sorted(os.listdir(d))
    script = f"N {d}\n" + "".join(f"E {n}\nX empty\nX docs\nX link\nU\n" for n in names)
    out = V.run(exe, script)[1:]
    for k, n in enumerate(names):
        o = out[k * 5:(k + 1) * 5]
        if n in ("disc.iso", "renamed.dat"):
            ks = kids(o[0])
            assert o[0].startswith("E r=1 ") and ks[b"docs"] == ("d", 0) and ks[b"empty"] == ("f", 0) and ks[b"bin"] == ("d", 0) and ks[b"link"][0] == "f", (n, o[0][:200])
            assert o[1] == f"X r=0 len=0 crc=0" and o[2].startswith("X r=-") and o[3].startswith("X r=-"), (n, o[1:4])       # a folder and a symlink are not extracted
        elif n == "noext":
            ks = kids(o[0])
            assert o[0].startswith("E r=1 ") and set(ks) >= {b"README.TXT", b"DIR", b"A.B"}, (n, sorted(ks))
        elif n in ("text.iso", "fake.iso"):
            assert o[0].startswith("E r=4 ") and " vm=0 " in o[0], (n, o[0][:100])
        else:
            assert o[0].startswith("E r=0 "), (n, o[0][:100])
    d2 = work / "vfs2"
    d2.mkdir()
    shutil.copy(real["rr"], d2 / "rr.iso")
    big = (d2 / "rr.iso")
    out = V.run(exe, f"N {d2}\nE rr.iso\nE many\nL\nX f0042\nX f2499\nU\nE docs\nX readme.txt\nU\nU\n")
    assert out[2].startswith("E r=1 ") and len(kids(out[2])) == 2500 and out[4] == f"X r=0 len=2 crc={zlib.crc32(b'42')}" and out[5] == f"X r=0 len=4 crc={zlib.crc32(b'2499')}", (out[2][:100], out[4:6])
    assert out[8] == f"X r=0 len=320 crc={zlib.crc32(README)}", out[8]
    print("[PASS] IS5. an .iso (also renamed, or without extension) is entered by its contents, members and a 2500-entry folder extract exactly; text and zeros named .iso are r=4, text with CD001 is a file")
    return d


def test_unpack(work: Path, real: dict[str, Path]) -> None:
    exe = US.build(work / "ux86")
    o = work / "uo"
    o.mkdir()
    ref = work / "uref"
    subprocess.run(["xorriso", "-osirrox", "on", "-indev", f"stdio:{real['rr']}", "-extract", "/", str(ref)], check=True, capture_output=True)
    res = US.run(exe, US.U(real["rr"], o, smart=0) + f"T {real['rr']}\nT {real['plain']}\n")
    assert US.kv(res[0])["rc"] == 0 and US.kv(res[1])["rc"] == 0 and US.kv(res[2])["rc"] == 0, res

    def tree(root: Path) -> dict[str, tuple]:
        out = {}
        for p in sorted(root.rglob("*")):
            rel = str(p.relative_to(root))
            if rel.startswith(".rr_moved") or rel.startswith("rr_moved"):
                continue
            out[rel] = ("l", os.readlink(p)) if p.is_symlink() else ("d", "") if p.is_dir() else ("f", p.read_bytes())
        return out

    got, want = tree(o), tree(ref)
    assert want.pop("abs") == ("l", "/etc/hostname") and "abs" not in got, "an absolute symlink is not created by an unpack (the layer's policy), xorriso makes it"
    assert {k: v for k, v in got.items() if not k.startswith("d1/")} == {k: v for k, v in want.items() if not k.startswith("d1/")}, sorted(set(got) ^ set(want))[:5]
    assert got.get("d1/d2/d3/d4/d5/d6/d7/d8/d9/d10/d11/d12/leaf") == ("f", b"deep leaf\n"), "the relocated 12-level folder is unpacked in its place"
    print("[PASS] IS6. an unpack of a Rock Ridge image equals what xorriso extracts (files, folders, symlinks; the relocated tree in its place); the test passes")


def test_aarch64(x86: Path, work: Path, paths: list[Path], vfs_dir: Path) -> None:
    if not H.available("aarch64"):
        print("[SKIP] IS7. aarch64 toolchain / qemu-user missing")
        return
    assert parse(build(work / "a64", "aarch64"), paths, "aarch64") == parse(x86, paths), "aarch64 and x86_64 disagree"
    script = f"N {vfs_dir}\nE disc.iso\nL\nE docs\nL\nU\nU\n"
    assert V.run(V.build(work / "a64v", "aarch64"), script, "aarch64") == V.run(V.build(work / "x64v"), script), "aarch64 and x86_64 disagree on the folder"
    print(f"[PASS] IS7. {len(paths)} images parse and list identically under qemu-aarch64")


def split_paths(paths: list, base: list[list[str]], size: int = 64) -> list[tuple[list, list[list[str]]]]:
    """(script items, expected blocks) in pieces of `size` images; a piece starts with the "D <n>" limit in force there."""
    pieces: list[tuple[list, list[list[str]]]] = []
    items: list = []
    limit, n, done = None, 0, 0
    for p in paths:
        if isinstance(p, str):
            limit = p
            items.append(p)
            continue
        items.append(p)
        n += 1
        if n == size:
            pieces.append((items, base[done:done + n]))
            items, done, n = ([limit] if limit else []), done + n, 0
    if n:
        pieces.append((items, base[done:done + n]))
    assert sum(len(b) for _, b in pieces) == len(base)
    return pieces


def test_mutants(work: Path, paths: list[Path]) -> None:
    from iso_mut import MUTANTS
    texts: dict[str, str] = {}
    for name, f, old, _new in MUTANTS:
        texts.setdefault(f, (ROOT / f).read_text())
        assert old in texts[f], f"mutation anchor vanished: {name} in {f}"
    base = parse(build(work / "mbase"), paths)
    pieces, memo, survivors = split_paths(paths, base), H.KillMemo(__file__), []

    def job(i: int, name: str, f: str, old: str, new: str):
        def go() -> None:
            md = work / f"m{i}"
            md.mkdir()
            q = md / Path(f).name
            q.write_text(texts[f].replace(old, new, 1))
            try:
                exe = H.build("x86_64", md, [str(q) if s == f else s for s in SRCS], cflags=["-I", str(ROOT / "tests/harness"), "-DWITH_ISO"])
                same = not memo.noticed(name, range(len(pieces)), lambda k: parse(exe, pieces[k][0], timeout=20) != pieces[k][1])
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError):
                same = False
            if same:
                survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {sorted(survivors)}"
    print(f"[PASS] IS8. {len(MUTANTS)}/{len(MUTANTS)} mutants of arc_iso.c / arc_iso_rr.c / arc_iso_name.c are noticed")


def main() -> None:
    with H.workdir() as t:
        w = Path(t).resolve()
        exe = build(w / "x86")
        real = test_real(exe, w)
        crafted = test_crafted(exe, w)
        damage = test_damage(exe, w)
        small = [p for p in list(crafted.values()) + damage]
        edges = test_edges(exe, w)
        test_fuzz(exe, w, small + [p for p in edges if isinstance(p, Path)])
        vfs = test_vfs(V.build(w / "vfs86"), w, real)
        test_unpack(w, real)
        every = small + edges + [real["plain"], real["joliet"]]
        test_aarch64(exe, w, every, vfs)
        test_mutants(w, every)
    print("ALL C ARC ISO TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
