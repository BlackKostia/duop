#!/usr/bin/env python3
"""Packages on the archive engine (src/fs/pkg_unpack.c, used by src/fs/pkg_manager.c).

PU1 a package of 3000 files and more than 4 MiB installs whole, every file hashed and verifiable (the old loader read 4 MiB / 1024 entries)
PU2 packages in .tar.zst / .tar.xz / .tar.bz2 / .7z and under a name without an extension; the recorded sha256 is the archive's
PU3 nothing is installed (no package folder, no files left in the temporary one) from a package that is cut short, has a member with a wrong CRC,
    an encrypted member, a hard link without a target, or is not an archive
PU4 hostile members: ".." is never written, an absolute name lands inside the package, links are not followed, a hard link becomes a copy
PU5 qemu-aarch64 gives the same trees; PU6 mutation check
"""

import bz2
import hashlib
import io
import lzma
import os
import shutil
import subprocess
import tarfile
import zipfile
from pathlib import Path

import c_harness as H
import test_c_pkg_manager as M

ROOT = H.ROOT
SRC = "src/fs/pkg_unpack.c"


def member(name: str, data: bytes = b"", typ: bytes = tarfile.REGTYPE, link: str = "") -> tuple[tarfile.TarInfo, bytes]:
    ti = tarfile.TarInfo(name)
    ti.type, ti.linkname, ti.size = typ, link, len(data)
    return ti, data


def tar_of(members: list[tuple[tarfile.TarInfo, bytes]]) -> bytes:
    bio = io.BytesIO()
    with tarfile.open(fileobj=bio, mode="w", format=tarfile.GNU_FORMAT) as tf:
        for ti, data in members:
            tf.addfile(ti, io.BytesIO(data))
    return bio.getvalue()


def man(name: str) -> tuple[tarfile.TarInfo, bytes]:
    return member("manifest.ini", M.manifest(name))


def big_files() -> dict[str, bytes]:
    return {f"data/{i % 40:02d}/file{i:04d}.bin": hashlib.sha256(str(i).encode()).digest() * 64 for i in range(3000)}


def zip_of(name: str, flip_crc: bool = False, encrypted: bool = False) -> bytes:
    bio = io.BytesIO()
    with zipfile.ZipFile(bio, "w") as zf:
        for n, d in (("manifest.ini", M.manifest(name)), ("a.txt", b"first"), ("payload", b"payload" * 99)):
            zf.writestr(zipfile.ZipInfo(n, (2020, 1, 1, 0, 0, 0)), d, compress_type=zipfile.ZIP_STORED)
    z = bytearray(bio.getvalue())
    if flip_crc:
        z[z.index(b"payloadpayload") + 20] ^= 1
    if encrypted:
        z[z.rindex(b"PK\x01\x02") + 8] |= 1
    return bytes(z)


def populate(arc: Path) -> None:
    arc.mkdir(parents=True, exist_ok=True)
    good = tar_of([man("small"), member("bin/tool", b"#!/bin/sh\n" * 300)])

    def put(name: str, data: bytes) -> None:
        (arc / name).write_bytes(data)
    put("big.tar", tar_of([man("big"), *(member(n, d) for n, d in big_files().items())]))
    put("s.tar.zst", subprocess.run(["zstd", "-q", "-c"], input=good, capture_output=True, check=True).stdout)
    put("s.tar.xz", lzma.compress(good))
    put("s.tar.bz2", bz2.compress(good))
    put("s_noext", lzma.compress(good))
    d7 = arc / "d7"
    (d7 / "bin").mkdir(parents=True)
    (d7 / "manifest.ini").write_bytes(M.manifest("small"))
    (d7 / "bin" / "tool").write_bytes(b"#!/bin/sh\n" * 300)
    subprocess.run(["7z", "a", "-bd", str(arc / "s.7z"), "manifest.ini", "bin"], cwd=d7, check=True, capture_output=True)
    put("cut.tar", good[:2048 + 100])
    put("cuthdr.tar", good[:1024 + 100])                                     # the manifest is whole, the next header is not
    put("crc.zip", zip_of("bad", flip_crc=True))
    put("enc.zip", zip_of("bad", encrypted=True))
    put("nolink.tar", tar_of([man("bad"), member("h", typ=tarfile.LNKTYPE, link="absent")]))
    put("text.tar.gz", b"not an archive at all")
    put("empty.tar.gz", b"")
    put("evil.tar", tar_of([man("evil"), member("../evil1", b"x"), member("sub/../../evil2", b"x"), member("/abs", b"abs"),
                            member("ln", typ=tarfile.SYMTYPE, link="../../../out"), member("ln/through", b"t"), member("orig", b"original"),
                            member("copy", typ=tarfile.LNKTYPE, link="orig"), member("copy2", typ=tarfile.LNKTYPE, link="copy"),
                            member("fifo", typ=tarfile.FIFOTYPE)]))


GOOD = ("big.tar", "s.tar.zst", "s.tar.xz", "s.tar.bz2", "s_noext", "s.7z", "evil.tar")
BAD = ("cut.tar", "cuthdr.tar", "crc.zip", "enc.zip", "nolink.tar", "text.tar.gz", "empty.tar.gz")


def scenario(exe: Path, t: Path, arch: str = "x86_64") -> dict[str, object]:
    """archive -> (the output, the tree of packages) of an install into a fresh root"""
    out: dict[str, object] = {}
    populate(t / "arc")
    for a in GOOD + BAD:
        root = t / "w" / "pkgs"
        shutil.rmtree(t / "w", ignore_errors=True)
        (t / "w" / "cwd").mkdir(parents=True)
        o = M.run(exe, "c", f"I {t}/arc/{a} -\nT\n", t / "w", {"DUOP_PKG_DIR": str(root)}, arch, t / "w" / "cwd")
        out[a] = (o, {str(p.relative_to(t / "w")): p.read_bytes().replace(str(t).encode(), b"<T>")
                      for p in (t / "w").rglob("*") if p.is_file() and not p.is_symlink()}, [str(p) for p in (t / "w").rglob("*") if p.is_symlink()])
    return out


def check(res: dict[str, object], arc: Path) -> None:
    for a in GOOD:
        o, files, links = res[a]
        assert o == "I r=0\nT files=0\n" and not links, (a, o, links)
        name = {"big.tar": "big", "evil.tar": "evil"}.get(a, "small")
        assert files[f"pkgs/{name}/sha256"].decode() == hashlib.sha256((arc / a).read_bytes()).hexdigest(), a
        hashed = {ln[65:]: ln[:64] for ln in files[f"pkgs/{name}/hashes.sha256"].decode().splitlines()}
        own = {k: v for k, v in files.items() if k.split("/")[-1] not in ("sha256", "files.list", "hashes.sha256")}
        assert {k.removeprefix("<T>/w/") for k in hashed} == set(own), (a, len(hashed), len(own))
        assert all(hashed["<T>/w/" + k] == hashlib.sha256(v).hexdigest() for k, v in own.items()), a
        if name == "small":
            assert files["pkgs/small/bin/tool"] == b"#!/bin/sh\n" * 300, a
    files = res["big.tar"][1]
    want = big_files()
    assert (arc / "big.tar").stat().st_size > 4 << 20 and all(files.get(f"pkgs/big/{n}") == d for n, d in want.items()), "the big package is incomplete"
    evil = {k for k in res["evil.tar"][1]}
    assert evil == {f"pkgs/evil/{n}" for n in ("manifest.ini", "abs", "ln/through", "orig", "copy", "copy2", "sha256", "files.list", "hashes.sha256")}, evil
    assert res["evil.tar"][1]["pkgs/evil/copy2"] == b"original"
    for a in BAD:
        o, files, links = res[a]
        assert o == "I r=-1\nT files=0\n" and not files and not links, (a, o, sorted(files))


MUTANTS = [
    ("damaged accepted", "if (rc == 0 && a->info.damaged) rc = -EBADMSG;", ""),
    ("temp copy kept", "    (void)os_unlinkat(AT_FDCWD, tmp, 0);\n", ""),
    ("hash skipped", "        sha256_update(&sha, buf, (size_t)n);\n", ""),
    ("size cap", "#define PKG_FILE_MAX (1ull << 30)", "#define PKG_FILE_MAX (4ull << 20)"),
    ("special as file", "ARC_F_DIR | ARC_F_SYMLINK | ARC_F_SPECIAL | ARC_F_UNSAFE)) return 0;", "ARC_F_DIR | ARC_F_SYMLINK | ARC_F_UNSAFE)) return 0;"),
    ("symlink as file", "ARC_F_DIR | ARC_F_SYMLINK | ARC_F_SPECIAL | ARC_F_UNSAFE)) return 0;", "ARC_F_DIR | ARC_F_SPECIAL | ARC_F_UNSAFE)) return 0;"),
    ("one hop", "hops < 8", "hops < 1"),
    ("missing target skipped", "if (!t) return -ENOENT;", "if (!t) return 0;"),
    ("no check pass", "        if (r > 0) r = decode_to(a, data, (int)null);\n", ""),
]


def test_mutants(t: Path) -> None:
    src = (ROOT / SRC).read_text()
    for name, old, _ in MUTANTS:
        assert old in src, f"mutation anchor vanished: {name}"
    noticed: dict[str, bool] = {}

    def job(i: int, name: str, old: str, new: str):
        def go() -> None:
            mt = t / f"m{i}"
            mt.mkdir()
            (mt / "pkg_unpack.c").write_text(src.replace(old, new, 1))
            try:
                check(scenario(M.build("x86_64", mt / "b", engine=str(mt / "pkg_unpack.c")), mt), mt / "arc")
                noticed[name] = False
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError, KeyError):
                noticed[name] = True
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    survivors = sorted(n for n, ok in noticed.items() if not ok)
    assert not survivors, f"mutants not noticed: {survivors}"
    print(f"[PASS] PU6. {len(MUTANTS)}/{len(MUTANTS)} mutants of the C module are noticed")


def main() -> None:
    os.umask(0o022)
    with H.workdir() as d:
        t = Path(d).resolve()
        res = scenario(M.build("x86_64", t / "x86"), t / "x")
        check(res, t / "x" / "arc")
        print("[PASS] PU1-PU4. big / zstd / xz / bzip2 / 7z packages install whole and hashed; damaged, encrypted and hostile ones leave nothing")
        if H.available("aarch64"):
            check(scenario(M.build("aarch64", t / "a64"), t / "a", "aarch64"), t / "a" / "arc")
            print("[PASS] PU5. qemu-aarch64: the same trees")
        else:
            print("[SKIP] PU5: aarch64 toolchain/qemu not installed")
        test_mutants(t)
    print("ALL C PKG UNPACK TESTS PASSED.")


if __name__ == "__main__":
    main()
