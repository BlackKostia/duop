#!/usr/bin/env python3
"""src/fs/arc_pack_sel.c (+ arc_pack.c): what a pack run leaves out and what it stores once (docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 6).

PS1 hard links in a tar (.tar, .tar.gz, .tar.zst): the first name of a file in walk order holds the data, every other name of it is a link entry ('1')
    naming the first; GNU tar and Python extract them as one file (same inode), the data is read once; a zip stores the data under every name
PS2 the first name failing (unreadable) does not leave the others pointing at nothing: the next readable name holds the data
PS3 exclude patterns: a name without '/' matches the last part of a path at any depth ("*.bin", ".git"), one with '/' matches the end of the path at a
    part boundary ("deep/a"), a trailing '/' matches folders only; '*' and '?' never cross '/', case counts; an excluded folder is not walked; the
    report counts what was left out; a named entry itself can be excluded (an empty but valid archive)
PS4 aarch64 (qemu-user) gives the same bytes; PS5 mutation check of arc_pack_sel.c
PS6 the hard-link table alone with 20000 pseudo-random keys (collisions, five growths): every key added is found with its own name, none other is
"""

import os
import shutil
import subprocess
import sys
import tarfile
import zipfile
from pathlib import Path

import arcpack_support as S
import c_harness as H

DATA = b"shared data\n" * 1000


def link_tree(root: Path) -> Path:
    h = root / "h"
    (h / "sub").mkdir(parents=True)
    (h / "a.txt").write_bytes(DATA)
    os.link(h / "a.txt", h / "b.txt")
    os.link(h / "a.txt", h / "sub" / "c.txt")
    (h / "solo.txt").write_bytes(b"solo\n")
    (h / "x.bin").write_bytes(b"pair\n" * 7)
    os.link(h / "x.bin", h / "y.bin")
    (h / "zmany").mkdir()
    for i in range(700):                                            # enough linked files to make the table grow twice
        (h / "zmany" / f"f{i:03}").write_bytes(b"%d\n" % i)
        os.link(h / "zmany" / f"f{i:03}", h / "zmany" / f"g{i:03}")
    return h


def P(dst: Path, fmt: int, base: Path, names: list[str], flags: int = 0) -> str:
    return S.P(dst, fmt, 6, base, names, flags)


def report(exe: Path, lines: list[str]) -> list[dict]:
    return [r for r in S.run(exe, lines) if "rc" in r]


def test_hardlinks(exe: Path, work: Path) -> None:
    tmp = work / "hl"
    tmp.mkdir()
    link_tree(tmp)
    rs = report(exe, [P(tmp / "a.tar", S.TAR, tmp, ["h"]), P(tmp / "a.tar.gz", S.TGZ, tmp, ["h"]), P(tmp / "a.tar.zst", S.TZST, tmp, ["h"]),
                      P(tmp / "a.zip", S.ZIP, tmp, ["h"])])
    assert all(r["rc"] == 0 for r in rs), rs
    for ext in ("tar", "tar.gz", "tar.zst"):
        with S.open_tar(tmp / f"a.{ext}") as tf:
            ms = {m.name: m for m in tf}
        assert ms["h/a.txt"].isreg() and ms["h/a.txt"].size == len(DATA), ext
        assert ms["h/b.txt"].islnk() and ms["h/b.txt"].linkname == "h/a.txt", (ext, ms["h/b.txt"].type)
        assert ms["h/sub/c.txt"].islnk() and ms["h/sub/c.txt"].linkname == "h/a.txt", ext
        assert ms["h/x.bin"].isreg() and ms["h/y.bin"].islnk() and ms["h/y.bin"].linkname == "h/x.bin", ext
        assert ms["h/solo.txt"].isreg(), ext
        assert all(ms[f"h/zmany/g{i:03}"].linkname == f"h/zmany/f{i:03}" for i in range(700)), ext
    many = sum(len(b"%d\n" % i) for i in range(700))
    r = rs[0]
    assert r["bytes"] == len(DATA) + 5 + 35 + many, f"the data of a linked file is read once: {r}"
    assert rs[3]["bytes"] == 3 * len(DATA) + 5 + 70 + 2 * many, f"a zip has no hard links: every name holds the data: {rs[3]}"
    with zipfile.ZipFile(tmp / "a.zip") as zf:
        assert zf.read("h/b.txt") == DATA and zf.read("h/sub/c.txt") == DATA and zf.read("h/y.bin") == b"pair\n" * 7
    if shutil.which("tar"):
        out = tmp / "gnu"
        out.mkdir()
        subprocess.run(["tar", "-xf", str(tmp / "a.tar"), "-C", str(out)], check=True)
        a, b, c = (out / "h/a.txt").stat(), (out / "h/b.txt").stat(), (out / "h/sub/c.txt").stat()
        assert a.st_ino == b.st_ino == c.st_ino and a.st_nlink == 3 and (out / "h/b.txt").read_bytes() == DATA, "GNU tar makes them one file again"
    out = tmp / "py"
    with tarfile.open(tmp / "a.tar") as tf:
        tf.extractall(out, filter="tar")
    assert (out / "h/sub/c.txt").read_bytes() == DATA and (out / "h/y.bin").stat().st_ino == (out / "h/x.bin").stat().st_ino
    fixed = report(exe, [P(tmp / "f1.tar", S.TAR, tmp, ["h"], S.FIXED), P(tmp / "f2.tar", S.TAR, tmp, ["h"], S.FIXED)])
    assert fixed[0]["rc"] == fixed[1]["rc"] == 0 and (tmp / "f1.tar").read_bytes() == (tmp / "f2.tar").read_bytes()
    print("[PASS] PS1. hard links: one data entry, link entries ('1') for the other names (tar / tar.gz / tar.zst); GNU tar and Python relink them; zip copies")


def test_first_unreadable(exe: Path, work: Path) -> None:
    if os.geteuid() == 0:
        print("[SKIP] PS2. running as root: an unreadable file cannot be made")
        return
    tmp = work / "hl2"
    tmp.mkdir()
    h = link_tree(tmp)
    os.chmod(h / "a.txt", 0)                                        # all three names share the inode: none can be read
    (h / "z.txt").write_bytes(b"later\n")
    os.link(h / "z.txt", h / "sub" / "z2.txt")
    r = report(exe, [P(tmp / "b.tar", S.TAR, tmp, ["h"])])[0]
    os.chmod(h / "a.txt", 0o644)
    assert r["rc"] == 0 and r["skipped"] == 3, f"each name of the unreadable file is skipped, none becomes a dangling link: {r}"
    with tarfile.open(tmp / "b.tar") as tf:
        ms = {m.name: m for m in tf}
    assert not any(n in ms for n in ("h/a.txt", "h/b.txt", "h/sub/c.txt")), sorted(ms)
    assert ms["h/sub/z2.txt"].isreg() and ms["h/z.txt"].islnk() and ms["h/z.txt"].linkname == "h/sub/z2.txt"    # sub/ is walked before z.txt
    print("[PASS] PS2. a file that cannot be read is skipped under every name: no link entry ever names something missing")


def ex_tree(root: Path) -> None:
    s = root / "p"
    for name, data in {"keep.txt": b"k", "a.bin": b"b", "deep/a/x.txt": b"x", "deep/a/y.bin": b"y", "deep/b/a/z.txt": b"z", "other/a": b"file named a",
                       ".git/config": b"c", ".git/objects/o1": b"o", "sub/.git": b"a file named .git", "Big.TXT": b"T", "emptydir/f": b"f",
                       "other/emptydir": b"a file named emptydir", "q1.log": b"1", "q12.log": b"12", "dir.bin/inner.txt": b"i",
                       "xdeep/a/f.dat": b"not deep/a"}.items():
        p = s / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)


def names_of(path: Path) -> set[str]:
    with tarfile.open(path) as tf:
        return {m.name for m in tf}


def test_excludes(exe: Path, work: Path) -> None:
    tmp = work / "ex"
    tmp.mkdir()
    ex_tree(tmp)
    cases = [
        ("*.bin", {"p/a.bin", "p/deep/a/y.bin", "p/dir.bin", "p/dir.bin/inner.txt"}, 3),
        (".git", {"p/.git", "p/.git/config", "p/.git/objects", "p/.git/objects/o1", "p/sub/.git"}, 2),
        ("deep/a", {"p/deep/a", "p/deep/a/x.txt", "p/deep/a/y.bin"}, 1),
        ("a", {"p/deep/a", "p/deep/a/x.txt", "p/deep/a/y.bin", "p/deep/b/a", "p/deep/b/a/z.txt", "p/other/a", "p/xdeep/a", "p/xdeep/a/f.dat"}, 4),
        ("deep/a?x.txt", set(), 0),
        ("/p/deep", {"p/deep", "p/deep/a", "p/deep/a/x.txt", "p/deep/a/y.bin", "p/deep/b", "p/deep/b/a", "p/deep/b/a/z.txt"}, 1),
        ("/deep", set(), 0),
        ("deep/*.txt", set(), 0),                                          # '*' never takes a '/': not deep/a/x.txt, not deep/b/a/z.txt
        ("q1.log*", {"p/q1.log"}, 1),
        ("emptydir/", {"p/emptydir", "p/emptydir/f"}, 1),
        ("*.txt", {"p/keep.txt", "p/deep/a/x.txt", "p/deep/b/a/z.txt", "p/dir.bin/inner.txt"}, 4),
        ("q?.log", {"p/q1.log"}, 1),
        ("p/*", None, None),
        ("p", None, 1),
        ("*.bin .git", {"p/a.bin", "p/deep/a/y.bin", "p/dir.bin", "p/dir.bin/inner.txt", "p/.git", "p/.git/config", "p/.git/objects", "p/.git/objects/o1",
                        "p/sub/.git"}, 5),
    ]
    full = report(exe, [P(tmp / "all.tar", S.TAR, tmp, ["p"])])[0]
    everything = names_of(tmp / "all.tar")
    assert full["rc"] == 0 and full["excluded"] == 0, full
    for i, (pats, gone, count) in enumerate(cases):
        r = report(exe, ["X\t" + "\t".join(pats.split()), P(tmp / f"e{i}.tar", S.TAR, tmp, ["p"]), "X"])[0]
        got = names_of(tmp / f"e{i}.tar")
        if pats == "p/*":                                           # every child of p: p stays, empty
            gone = everything - {"p"}
            count = len({n for n in everything if n.count("/") == 1})
        if pats == "p":
            gone = everything
        assert r["rc"] == 0 and got == everything - gone, (pats, sorted(everything - gone - got), sorted(got - (everything - gone)))
        assert r["excluded"] == count, (pats, r)
    print(f"[PASS] PS3. {len(cases)} exclude sets: names at any depth, paths at part boundaries, folders only with '/', wildcards within a part, case counts")


def test_aarch64(x86: Path, work: Path) -> None:
    if not H.available("aarch64"):
        print("[SKIP] PS4. aarch64 toolchain / qemu-user missing")
        return
    tmp = work / "a64"
    tmp.mkdir()
    link_tree(tmp)
    ex_tree(tmp)
    a64 = S.build(work / "a64b", "aarch64")
    lines = ["X\t*.bin\tdeep/a", P(tmp / "OUT.tar", S.TAR, tmp, ["h", "p"], S.FIXED)]
    assert report(x86, [ln.replace("OUT", "x") for ln in lines])[0]["rc"] == 0
    S.run(a64, [ln.replace("OUT", "y") for ln in lines], "aarch64")
    assert (tmp / "x.tar").read_bytes() == (tmp / "y.tar").read_bytes()
    print("[PASS] PS4. the same bytes under qemu-aarch64")


def test_table(exe: Path) -> None:
    got = [ln["line"] for ln in S.run(exe, ["K\t20000"])]
    assert got == ["K found=20000 right=20000 missing=20000"], got
    print("[PASS] PS6. the hard-link table: 20000 random keys through five growths, each found with its own name, unknown keys not found")


def main() -> None:
    with H.workdir() as t:
        w = Path(t).resolve()
        exe = S.build(w / "x86")
        test_hardlinks(exe, w)
        test_first_unreadable(exe, w)
        test_excludes(exe, w)
        test_aarch64(exe, w)
        test_table(exe)
        from pack_sel_mut import test_mutants
        test_mutants(w, link_tree, ex_tree)
    print("ALL C ARC PACK SELECTION TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
