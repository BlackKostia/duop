#!/usr/bin/env python3
"""src/fs/arc_ar.c: .ar / .a / .deb in the archive layer (docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 5) - GNU and BSD long names, symbol tables skipped,
members in place (no decoder: a .deb lists debian-binary, control.tar.* and data.tar.*).

AR1 archives written by GNU ar (short and long names, symbol table, deterministic, spaces) and dpkg-deb (gzip / xz / zstd / none): every member
    ar t lists is in the index with the bytes ar p prints, mtime and mode of ar
AR2 hand-made archives: GNU // table and /N references, BSD #1/N names, symbol tables of every dialect (/, //, /SYM64/, __.SYMDEF*), odd sizes and
    their padding byte, a missing last padding byte, duplicate names, '..' and '/' names, trailing blanks, a name that is empty
AR3 damage: a cut member, a cut header, a bad fmag / size field after good members, a first header that is none: earlier members kept and
    damage reported, non-ar refused (-EINVAL), a thin archive -EOPNOTSUPP
AR4 1500 mutants of the corpus read from the end of a page with a guard page behind: never a fault, never a member outside the data
AR5 the virtual folder: .a and .deb are entered by their contents under any name, members extract to their exact bytes; look-alikes are files
AR6 unpacking and testing an .a and a .deb;  AR7 aarch64 (qemu-user) equals x86_64;  AR8 mutation check
"""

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
from archive_fixtures import MTIME
from test_c_arc_detect import kids
from test_c_arc_tar import lines, want_line

ROOT = H.ROOT
SRC = "src/fs/arc_ar.c"
SRCS = ["tests/harness/arcparse_cli.c", SRC, "src/fs/arc_index.c", "src/core/hash.c", "src/core/string.c", "src/core/utf8.c",
        "src/core/memory.c", "src/core/syscall.c", "src/core/try_rt.c", "src/core/mem_prims.c"]
MAGIC = b"!<arch>\n"
TRUNC = 64
EINVAL, EOPNOTSUPP = -22, -95


def build(work: Path, arch: str = "x86_64", srcs: list[str] | None = None) -> Path:
    work.mkdir(parents=True, exist_ok=True)
    return H.build(arch, work, srcs or SRCS, cflags=["-I", str(ROOT / "tests/harness"), "-DWITH_AR"])


def parse(exe: Path, paths: list[Path], arch: str = "x86_64", timeout: int = 120) -> list[list[str]]:
    res = H.run(arch, exe, [], "".join(f"A {p}\n" for p in paths).encode(), timeout=timeout)
    assert res.returncode == 0, res.stderr[-300:]
    blocks: list[list[str]] = []
    for line in res.stdout.decode().splitlines():
        if line.startswith("A "):
            blocks.append([line])
        else:
            blocks[-1].append(line)
    assert len(blocks) == len(paths), (len(blocks), len(paths))
    return blocks


def member(name: bytes, data: bytes, mtime: int = MTIME, mode: int = 0o100644, size: int | None = None, fmag: bytes = b"`\n", pad: bool = True) -> bytes:
    """One ar member: the 60-byte header (name field as given, blank-padded) and the data with its padding byte."""
    h = name.ljust(16, b" ") + b"%-12d%-6d%-6d%-8o%-10d" % (mtime, 0, 0, mode, len(data) if size is None else size) + fmag
    assert len(h) == 60, (name, len(h))
    return h + data + (b"\n" if len(data) % 2 and pad else b"")


class Ar:
    """A growing archive that remembers where each member's data starts."""

    def __init__(self, magic: bytes = MAGIC) -> None:
        self.buf = bytearray(magic)

    def add(self, name: bytes, data: bytes, **kw) -> int:
        off = len(self.buf) + 60
        self.buf += member(name, data, **kw)
        return off

    def raw(self, b: bytes) -> None:
        self.buf += b


def run_tool(*cmd: str, cwd: Path | None = None) -> bytes:
    return subprocess.run(cmd, check=True, capture_output=True, cwd=cwd).stdout


def make_corpus(d: Path) -> dict[str, dict[str, bytes]]:
    """Archives made by the real tools: {file name: {member: data}}."""
    d.mkdir(parents=True, exist_ok=True)
    src = d / "src"
    src.mkdir()
    rnd = random.Random(11)
    files = {"a.txt": b"AAA", "b.bin": rnd.randbytes(5001), "even.dat": rnd.randbytes(4000), "empty": b"", "with space.txt": b"spaced\n",
             "a_rather_long_member_name_that_needs_the_table.txt": rnd.randbytes(77), "exactly16chars.o": b"x" * 9, "fifteen_chars.o": b"y" * 10,
             "second_quite_long_member_name_of_the_table.c": b"int main(void) { return 0; }\n"}
    for n, b in files.items():
        (src / n).write_bytes(b)
        os.utime(src / n, (MTIME, MTIME))
        (src / n).chmod(0o644)
    (src / "b.bin").chmod(0o755)
    out: dict[str, dict[str, bytes]] = {}
    names = sorted(files)
    run_tool("ar", "rcU", str(d / "plain.a"), *names, cwd=src)
    out["plain.a"] = files
    nospace = [n for n in names if " " not in n]                                              # the folder harness separates names by blanks
    run_tool("ar", "rcU", str(d / "libs.a"), *nospace, cwd=src)
    out["libs.a"] = {n: files[n] for n in nospace}
    run_tool("ar", "rcD", str(d / "determ.a"), *names, cwd=src)
    out["determ.a"] = files
    (d / "empty.a").write_bytes(MAGIC)                                                       # what ar leaves of an archive without members
    out["empty.a"] = {}
    if shutil.which("gcc"):                                                                  # real objects: ar builds the "/" symbol table
        (src / "x.c").write_text("int xfun(int a) { return a + 1; }\nint xvar = 3;\n")
        (src / "very_long_object_name_for_the_gnu_table.c").write_text("int yfun(void) { return 2; }\n")
        run_tool("gcc", "-c", "-o", str(src / "x.o"), str(src / "x.c"))
        run_tool("gcc", "-c", "-o", str(src / "very_long_object_name_for_the_gnu_table.o"), str(src / "very_long_object_name_for_the_gnu_table.c"))
        objs = {n: (src / n).read_bytes() for n in ("x.o", "very_long_object_name_for_the_gnu_table.o")}
        run_tool("ar", "rcs", str(d / "libx.a"), *objs, cwd=src)
        out["libx.a"] = objs
    if shutil.which("dpkg-deb"):
        for z in ("gzip", "xz", "zstd", "none"):
            root = d / f"pkg_{z}"
            (root / "DEBIAN").mkdir(parents=True)
            (root / "usr/bin").mkdir(parents=True)
            (root / "DEBIAN/control").write_text("Package: demo\nVersion: 1.0\nArchitecture: all\nMaintainer: x <x@example.org>\nDescription: demo\n")
            (root / "usr/bin/demo").write_bytes(rnd.randbytes(3000))
            run_tool("dpkg-deb", f"-Z{z}", "--root-owner-group", "--build", str(root), str(d / f"demo_{z}.deb"))
            out[f"demo_{z}.deb"] = {}                                                            # members are checked against ar t / ar p
    return out


def check_corpus_file(path: Path, block: list[str]) -> int:
    """Every member `ar t` lists is in the index with the bytes `ar p` prints; the index holds nothing else."""
    raw = path.read_bytes()
    names = [n for n in run_tool("ar", "t", str(path)).decode().split("\n") if n]
    assert block[0].startswith(f"A rc=0 n={len(names)} dmg=0 "), (path.name, block[0], len(names))
    by = {bytes.fromhex(ln.split()[0]).decode(): ln.split() for ln in block[1:]}
    assert sorted(by) == sorted(names), (path.name, sorted(by), sorted(names))
    for n in names:
        f = by[n]
        size, off = int(f[2]), int(f[4])
        assert int(f[1]) == 0 and f[2] == f[3], (n, f)
        assert raw[off:off + size] == run_tool("ar", "p", str(path), n), (path.name, n)
    return len(names)


def test_corpus(exe: Path, work: Path) -> dict[str, Path]:
    d = work / "corpus"
    made = make_corpus(d)
    paths = {n: d / n for n in made}
    blocks = parse(exe, list(paths.values()))
    total = 0
    for (n, p), blk in zip(paths.items(), blocks):
        total += check_corpus_file(p, blk)
        expect = made[n]
        if expect:
            assert {bytes.fromhex(ln.split()[0]).decode(): ln for ln in blk[1:]}.keys() == expect.keys(), n
    plain = {bytes.fromhex(ln.split()[0]).decode(): ln.split() for ln in blocks[list(paths).index("plain.a")][1:]}
    assert plain["b.bin"][5] == str(MTIME) and plain["b.bin"][6] == str(0o755), plain["b.bin"]      # mtime and mode of the source file
    assert plain["a.txt"][6] == str(0o644), plain["a.txt"]
    det = {bytes.fromhex(ln.split()[0]).decode(): ln.split() for ln in blocks[list(paths).index("determ.a")][1:]}
    assert det["a.txt"][5] == "0", det["a.txt"]                                                   # ar D: no times
    print(f"[PASS] AR1. {len(paths)} archives of GNU ar and dpkg-deb: {total} members equal what ar t / ar p show")
    return paths


def crafted() -> dict[str, tuple[bytes, list[str]]]:
    out: dict[str, tuple[bytes, list[str]]] = {}
    long1, long2 = b"a_long_member_name_number_one.txt", b"another/long/name with spaces.c"
    table = long1 + b"/\n" + long2 + b"/\n"
    a, e = Ar(), []
    a.add(b"/", b"\0\0\0\x01symtab-bytes")                                                          # GNU symbol table: not a member
    o = a.add(b"//", table)                                                                       # the long-name table: not a member
    o1 = a.add(b"/0", b"first", mtime=100, mode=0o100600)
    e.append(want_line(long1, 0, 5, o1, 100, 0o600))
    o2 = a.add(b"/%d" % (len(long1) + 2), b"second!!", mtime=200)
    e.append(want_line(long2, 0, 8, o2, 200))
    o3 = a.add(b"short.o/", b"abc")                                                                # odd size: a padding byte follows
    e.append(want_line(b"short.o", 0, 3, o3))
    o4 = a.add(b"/SYM64/", b"64-bit symbols")
    o5 = a.add(b"last.txt/", b"z")
    e.append(want_line(b"last.txt", 0, 1, o5))
    out["gnu"] = (bytes(a.buf), lines(e))
    a, e = Ar(), []
    name = b"a_bsd_long_name_over_sixteen.txt"
    pad = name + b"\0" * (-len(name) % 4)
    o = a.add(b"#1/20", b"__.SYMDEF SORTED".ljust(20, b"\0") + b"symbols")             # BSD symbol table inside a #1/N name
    o = a.add(b"#1/%d" % len(pad), pad + b"bsd data!", mtime=7, mode=0o100755)
    e.append(want_line(name, 0, 9, o + len(pad), 7, 0o755))
    o = a.add(b"__.SYMDEF", b"old style table")
    o = a.add(b"plain.o", b"data")
    e.append(want_line(b"plain.o", 0, 4, o))
    o = a.add(b"has space.o", b"sp")                                                               # a blank inside a name without a slash is kept
    e.append(want_line(b"has space.o", 0, 2, o))
    out["bsd"] = (bytes(a.buf), lines(e))
    a, e = Ar(), []
    o = a.add(b"dup.txt/", b"old")
    o = a.add(b"dup.txt/", b"newer data")
    e.append(want_line(b"dup.txt", 0, 10, o))
    o = a.add(b"#1/8", b"../evil\0" + b"x")                                                       # slashes in a name need the BSD form
    e.append(want_line(b"../evil", 16, 1, o + 8))
    o = a.add(b"#1/12", b"/abs/path\0\0\0" + b"y")
    e.append(want_line(b"/abs/path", 0, 1, o + 12))
    o = a.add(b"../", b"dd")                                                                       # a GNU name ends at its first slash: "..", unsafe
    e.append(want_line(b"..", 16, 2, o))
    o = a.add(b"zero/", b"")
    e.append(want_line(b"zero", 0, 0, o))
    a.add(b"/", b"")                                                                               # the second linker member of a Windows library
    a.add(b"        ", b"blank name")                                                              # nothing left of this name: not listed
    o = a.add(b"odd/", b"12345", pad=False)                                                        # no padding byte at the end of the file
    e.append(want_line(b"odd", 0, 5, o))
    out["odd"] = (bytes(a.buf), lines(e))
    a, e = Ar(), []
    o = a.add(b"/0", b"no table", mtime=3)                                                         # a /N reference without a // table: not listed
    o = a.add(b"ok/", b"fine")
    e.append(want_line(b"ok", 0, 4, o))
    a.raw(member(b"//", b"late_table.txt/\n"))                                                     # a table behind the members that need it does not help them
    out["late table"] = (bytes(a.buf), lines(e))
    return out


def test_crafted(exe: Path, work: Path) -> dict[str, Path]:
    d = work / "crafted"
    d.mkdir()
    cases = crafted()
    paths = {}
    for n, (data, _) in cases.items():
        paths[n] = d / (n.replace(" ", "_") + ".a")
        paths[n].write_bytes(data)
    for (n, (_, want)), blk in zip(cases.items(), parse(exe, list(paths.values()))):
        assert blk[0].startswith("A rc=0 ") and " dmg=0 " in blk[0], (n, blk[0])
        assert blk[1:] == want, (n, blk[1:], want)
    sk = {n: blk[0] for n, blk in zip(cases, parse(exe, list(paths.values())))}
    assert " skip=1 " in sk["odd"] + " " and " skip=1 " in sk["late table"] + " ", (sk["odd"], sk["late table"])
    print(f"[PASS] AR2. {len(cases)} hand-made archives: GNU / BSD names, symbol tables, padding, duplicates, '..' and '/' names")
    return paths


def test_damage(exe: Path, work: Path) -> None:
    good = Ar()
    for i in range(3):
        good.add(b"m%d/" % i, b"data%d" % i * 3)
    good_b = bytes(good.buf)
    cases: dict[str, tuple[bytes, str, int, int]] = {}                                             # name -> (data, rc, members, damaged)
    cases["intact"] = (good_b, "0", 3, 0)
    cases["no magic"] = (b"hello world, this is not an archive" * 5, str(EINVAL), 0, 0)
    cases["empty file"] = (b"", str(EINVAL), 0, 0)
    cases["magic only"] = (MAGIC, "0", 0, 0)
    cases["magic and junk"] = (MAGIC + b"junk", str(EINVAL), 0, 0)
    cases["thin"] = (b"!<thin>\n" + member(b"x/", b""), str(EOPNOTSUPP), 0, 0)
    cases["bad first fmag"] = (MAGIC + member(b"x/", b"abc", fmag=b"XX"), str(EINVAL), 0, 0)
    cases["bad first size"] = (MAGIC + member(b"x/", b"abc", size=0).replace(b"0         `", b"abc       `", 1), str(EINVAL), 0, 0)
    cases["cut data"] = (good_b[:-4], "0", 3, 1)
    cases["cut header"] = (good_b + member(b"cut/", b"x")[:30], "0", 3, 1)
    cases["magic cut by a byte"] = (b"!<arch>X" + member(b"x/", b"abc"), str(EINVAL), 0, 0)
    cases["half an fmag"] = (good_b + member(b"half/", b"abc", fmag=b"`X") + member(b"after/", b"z"), "0", 3, 1)
    cases["bad middle fmag"] = (good_b + member(b"bad/", b"abc", fmag=b"##") + member(b"after/", b"z"), "0", 3, 1)
    cases["size past end"] = (good_b + member(b"huge/", b"abc", size=9999999999), "0", 4, 1)
    cases["junk size"] = (good_b + member(b"j/", b"abc").replace(b"3         `", b"3x        `", 1), "0", 3, 1)
    cases["bsd name too long"] = (good_b + member(b"#1/500", b"short"), "0", 3, 1)
    cases["trailing newline only"] = (good_b + b"\n", "0", 3, 1)
    paths = []
    d = work / "damage"
    d.mkdir()
    for i, (data, *_) in enumerate(cases.values()):
        (d / f"{i}.a").write_bytes(data)
        paths.append(d / f"{i}.a")
    for (n, (_, rc, cnt, dmg)), blk in zip(cases.items(), parse(exe, paths)):
        assert blk[0].startswith(f"A rc={rc} n={cnt} dmg={dmg} "), (n, blk[0])
    last = parse(exe, [paths[8]])[0][-1].split()                                                    # the cut member is flagged and clamped to what is there
    assert int(last[1]) & TRUNC and int(last[2]) == 12, last
    print(f"[PASS] AR3. {len(cases)} damaged / foreign inputs: earlier members kept and damage reported, non-ar refused, thin archives -EOPNOTSUPP")


def mutants_of(rnd: random.Random, data: bytes) -> bytes:
    b = bytearray(data)
    k = rnd.randrange(6)
    if k == 0 and b:
        for _ in range(rnd.randrange(1, 9)):
            b[rnd.randrange(len(b))] = rnd.randrange(256)
    elif k == 1:
        b = b[:rnd.randrange(len(b) + 1)]
    elif k == 2 and len(b) > 70:
        pos = 8 + 60 * rnd.randrange((len(b) - 8) // 60)
        b[pos + 48:pos + 58] = rnd.choice([b"9999999999", b"0         ", b"-1        ", b"          ", b"4294967296", b"2147483647"])
    elif k == 3 and b:
        for _ in range(rnd.randrange(1, 30)):
            b[rnd.randrange(len(b))] ^= 1 << rnd.randrange(8)
    elif k == 4 and len(b) > 70:
        pos = 8 + 60 * rnd.randrange((len(b) - 8) // 60)
        b[pos:pos + 16] = rnd.choice([b"#1/9999999     ", b"#1/0           ", b"/99999999      ", b"//              ", b"/               ", b"#1/16          "]).ljust(16, b" ")
    else:
        i = rnd.randrange(len(b) + 1)
        b[i:i + 80] = bytes(80)
    return bytes(b)


def test_fuzz(exe: Path, work: Path, seeds_from: list[Path]) -> None:
    rnd = random.Random(0xA4C1)
    seeds = [p.read_bytes() for p in seeds_from if p.stat().st_size < 400000]
    done, faults = 0, []
    for _ in range(0, 1500, 50):
        batch = []
        for j in range(50):
            data = mutants_of(rnd, rnd.choice(seeds))
            q = work / f"fz_{j}.a"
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
                size, off = int(f[2]), int(f[4])
                assert off <= n and off + size <= n, f"member outside the data ({n} B): {ln[:80]}"
    assert not faults, faults[:3]
    print(f"[PASS] AR4. {done} mutants / forged size fields: no fault, no member outside the data")


def vfs_files(d: Path, corpus: dict[str, Path]) -> None:
    """Copies of the corpus under other names plus look-alikes."""
    d.mkdir()
    for n in ("libs.a", "demo_xz.deb", "empty.a"):
        if n in corpus:
            shutil.copy(corpus[n], d / n)
    shutil.copy(corpus["libs.a"], d / "renamed.dat")
    shutil.copy(corpus["libs.a"], d / "noext")
    (d / "empty_magic.txt").write_bytes(MAGIC)
    (d / "short.a").write_bytes(MAGIC + b"abc")
    (d / "text.a").write_bytes(b"this is a plain text file named like an archive\n" * 5)
    (d / "thin.a").write_bytes(b"!<thin>\n" + member(b"x/", b""))
    (d / "magicless.txt").write_bytes(b"!<arch> but not really" * 10)


def members_of(path: Path) -> dict[bytes, bytes]:
    return {n.encode(): run_tool("ar", "p", str(path), n) for n in run_tool("ar", "t", str(path)).decode().split("\n") if n}


def test_vfs(exe: Path, work: Path, corpus: dict[str, Path]) -> None:
    d = work / "vfs"
    vfs_files(d, corpus)
    names = sorted(os.listdir(d))
    ok = {"libs.a", "demo_xz.deb", "renamed.dat", "noext", "empty.a", "empty_magic.txt"}
    script = f"N {d}\n"
    mem = {n: members_of(d / n) for n in ok if n not in ("empty.a", "empty_magic.txt")}
    for n in names:
        script += f"E {n}\n" + "".join(f"X {m.decode()}\n" for m in mem.get(n, {})) + "U\n"
    out = V.run(exe, script)[1:]
    i = 0
    for n in names:
        e = out[i]
        if n in ok:
            want = mem.get(n, {})
            assert e.startswith("E r=1 ") and kids(e) == {m: ("f", len(b)) for m, b in want.items()}, (n, e[:200])
            for k, (m, b) in enumerate(want.items()):
                assert out[i + 1 + k] == f"X r=0 len={len(b)} crc={zlib.crc32(b)}", (n, m, out[i + 1 + k])
            i += 2 + len(want)
        elif n in ("thin.a",):
            assert e.startswith("E r=6 "), (n, e[:100])
            i += 2
        elif n in ("text.a", "short.a"):
            assert e.startswith("E r=4 ") and " vm=0 " in e, (n, e[:100])                       # named like an archive, damaged: said so
            i += 2
        else:
            assert e.startswith("E r=0 "), (n, e[:100])                                         # a plain file
            i += 2
    print(f"[PASS] AR5. .a / .deb enter by contents under any name ({len(ok)}), members extract exactly; thin archives r=6, look-alikes are files or r=4")


def test_unpack(work: Path, corpus: dict[str, Path]) -> None:
    exe = US.build(work / "ux86")
    script, outs = "", {}
    for n in ("plain.a", "demo_xz.deb"):
        o = work / "o" / n
        o.mkdir(parents=True)
        outs[n] = o
        script += US.U(corpus[n], o, smart=0)
    script += f"T {corpus['plain.a']}\nT {corpus['demo_xz.deb']}\n"
    bad = work / "bad.a"
    bad.write_bytes(corpus["plain.a"].read_bytes()[:-30])
    script += f"T {bad}\n"
    res = US.run(exe, script)
    for k, n in enumerate(outs):
        assert US.kv(res[k])["rc"] == 0, res[k]
        want = members_of(corpus[n])
        got = {p.name.encode(): p.read_bytes() for p in outs[n].rglob("*") if p.is_file()}
        assert got == want, (n, sorted(got), sorted(want))
    assert US.kv(res[2])["rc"] == 0 and US.kv(res[3])["rc"] == 0 and US.kv(res[4])["dmg"] == 1 and US.kv(res[4])["files"] == 8, res[2:5]
    print("[PASS] AR6. an .a and a .deb unpack to the bytes ar p prints and pass the test; a cut .a is reported damaged")


def test_aarch64(x86: Path, work: Path, paths: list[Path], corpus: dict[str, Path]) -> None:
    if not H.available("aarch64"):
        print("[SKIP] AR7. aarch64 toolchain / qemu-user missing")
        return
    assert parse(build(work / "a64", "aarch64"), paths, "aarch64") == parse(x86, paths), "aarch64 and x86_64 disagree"
    d = work / "a64v"
    vfs_files(d, corpus)
    script = f"N {d}\n" + "".join(f"E {n}\nL\nU\n" for n in ("libs.a", "demo_xz.deb"))
    assert V.run(V.build(work / "a64vb", "aarch64"), script, "aarch64") == V.run(V.build(work / "x64vb"), script), "aarch64 and x86_64 disagree on the folder"
    print(f"[PASS] AR7. {len(paths)} archives parse and list identically under qemu-aarch64")


MUTANTS = [
    ("magic", 'memcmp(data, AR_MAGIC, 8)', 'memcmp(data, AR_MAGIC, 7)'),
    ("thin archive", "return -EOPNOTSUPP;", "return -EINVAL;"),
    ("fmag", "h[58] != '`' || h[59] != '\\n'", "h[58] != '`'"),
    ("first header", "if (first) return -EINVAL;", ""),
    ("size clamp", "size = avail;", ""),
    ("padding byte", "if ((size & 1) && off < len) off++;", ""),
    ("symbol table", "if (is_symtab(h)) return 0;", "if (false) return 0;"),
    ("long name table", "if (is_table(h)) {", "if (false) {"),
    ("gnu long name", "if (h[0] == '/' && h[1] >= '0' && h[1] <= '9') {", "if (false) {"),
    ("bsd long name", "if (!__builtin_memcmp(h, \"#1/\", 3)) {", "if (false) {"),
    ("bsd name bound", "|| nl_bsd > size)", "|| false)"),
    ("bsd trailing nuls", "while (nl && nm[nl - 1] == 0) nl--;", ""),
    ("table name end", "while (e < tab_len && tab[e] != '\\n') e++;", "while (e < tab_len) e++;"),
    ("table slash", "if (e && tab[e - 1] == '/') e--;", ""),
    ("name slash", "for (n = 0; n < 16 && h[n] != '/'; n++)", "for (n = 0; n < 16; n++)"),
    ("name blanks", "while (n && h[n - 1] == ' ') n--;", ""),
    ("mtime", "pr.mtime = field_num(h + 16, 12, 10, &v) ? (int64_t)v : 0;", "pr.mtime = 0;"),
    ("mode", "pr.mode = field_num(h + 40, 8, 8, &v) ? (uint32_t)(v & 07777) : 0;", "pr.mode = 0;"),
    ("bsd data offset", "pr.off = doff + nl_bsd;", "pr.off = doff;"),
    ("truncated flag", "pr.flags |= ARC_F_TRUNCATED;", ""),
    ("skipped count", "if (r || !nl) p->info->skipped++;", "(void)0;"),
]


def test_mutants(work: Path, paths: list[Path]) -> None:
    text = (ROOT / SRC).read_text()
    for name, old, _ in MUTANTS:
        assert old in text, f"mutation anchor vanished: {name}"
    base = parse(build(work / "mbase"), paths)
    survivors: list[str] = []

    def job(i: int, name: str, old: str, new: str):
        def go() -> None:
            d = work / f"m{i}"
            d.mkdir()
            p = d / "arc_ar.c"
            p.write_text(text.replace(old, new, 1))
            try:
                exe = H.build("x86_64", d, [s if s != SRC else str(p) for s in SRCS], cflags=["-I", str(ROOT / "tests/harness"), "-DWITH_AR"])
                same = parse(exe, paths, timeout=30) == base
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError):
                same = False
            if same:
                survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {sorted(survivors)}"
    print(f"[PASS] AR8. {len(MUTANTS)}/{len(MUTANTS)} mutants of arc_ar.c are noticed")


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
        test_unpack(w, corpus)
        both = list(crafted_paths.values()) + small + sorted((w / "damage").glob("*.a"))
        test_aarch64(exe, w, both, corpus)
        test_mutants(w, both)
    print("ALL C ARC AR TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
