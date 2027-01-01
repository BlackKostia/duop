#!/usr/bin/env python3
"""src/fs/arc_job.c + arc_box.c: archives are parsed and unpacked by children without rights, and what such a child says is not believed.

AI1 a member decoder that was taken over: a wrong result, too much, too little, a piece without end, a fault, an early end - each is an error of that member, the
    destination gets no more than the member has, and the next member is read by a new child; another file stays closed to it
AI2 a parser that was taken over: names outside its table, without an end or empty, a count beyond the limit - no index; a comment outside the archive is dropped
AI3 the real program: list, test, unpack of each kind of packed archive - with every child that decodes under both locks, and the
    process that writes the files makes no other kind of child
AI4 no other module calls a parser or a decoder of an archive
AI5 an encrypted member of more than 64 MiB (a nameless file of its parent's) and a wrong password
"""

import os
import random
import re
import resource
import shutil
import subprocess
import sys
import tarfile
import zipfile
from pathlib import Path

import c_harness as H
from test_isolate import has_landlock

ROOT = H.ROOT
DUOP = ROOT / "duop"
SRCS = ["tests/harness/arcbox_cli.c", "src/fs/arc_box.c", "src/fs/arc_job.c", "src/fs/arc_index.c", "src/fs/isolate.c", "src/fs/proc_stray.c", "src/core/syscall.c",
        "src/core/string.c", "src/core/utf8.c", "src/core/memory.c", "src/core/mem_prims.c", "src/core/try_rt.c", "src/core/secret.c", "src/core/crypto_sha1.c"]
EIO, EBADMSG, EINVAL, EACCES, ENOKEY, ENOSPC, SIZE = -5, -74, -22, -13, -126, -28, 100000


def ask(arch: str, exe: Path, mode: str, other: Path) -> dict[str, int]:
    res = subprocess.run([*H.ARCHS[arch]["run"], str(exe), mode, str(other)], capture_output=True, text=True, timeout=60)
    assert res.returncode == 0, (mode, res)
    return {k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)", res.stdout)}


def test_members(arch: str, exe: Path, other: Path) -> None:
    want = {"n": (0, SIZE), "d": (EIO, 0), "k": (EIO, 0), "p": (EIO, 0), "l": (EIO, 0), "f": (EIO, 0), "m": (EBADMSG, None), "s": (EBADMSG, SIZE - 1), "w": (ENOSPC, 65536)}
    for mode, (rc, n) in want.items():
        r = ask(arch, exe, mode, other)
        assert r["rc"] == rc and r["n"] <= SIZE and (n is None or r["n"] == n), (mode, r)
        assert r["again"] == 1 and r["owner"] == 255 and r["password"] == ENOKEY, (mode, r)
    if arch == "x86_64":
        assert ask(arch, exe, "o", other)["rc"] == EACCES


def test_index(arch: str, exe: Path, other: Path) -> None:
    for mode, want in {"G": (0, 2, 4), "C": (0, 2, 0), "I": (EINVAL, 0, None), "J": (EINVAL, 0, None), "K": (EINVAL, 0, None), "L": (EIO, 0, None)}.items():
        r = ask(arch, exe, mode, other)
        assert (r["rc"], r["files"]) == want[:2] and want[2] in (None, r["comment"]), (mode, r)


def traced(args: list[str], log: Path, **kw: object) -> tuple[str, str]:
    res = subprocess.run([shutil.which("strace"), "-f", "-o", str(log), "-e", "trace=clone,clone3,fork,vfork,prctl,landlock_restrict_self,seccomp", str(DUOP), *args],
                         capture_output=True, text=True, timeout=120, **kw)
    assert res.returncode == 0, (args, res)
    return res.stdout, log.read_text()


def locked_children(text: str) -> int:
    """every process the program started holds the locks, but the worker that writes the files; how many there were"""
    kids = set(re.findall(r"(?:clone|clone3|fork|vfork)(?:\(| resumed).*= (\d+)$", text, re.M))
    locks = set(re.findall(r"^(\d+) +prctl\(PR_SET_SECCOMP, SECCOMP_MODE_FILTER.*= 0$", text, re.M))
    assert locks <= kids and len(kids - locks) <= 1, (kids, locks, text)
    assert not has_landlock() or set(re.findall(r"^(\d+) +landlock_restrict_self\(.*= 0$", text, re.M)) == locks, text
    return len(locks)


def make_archives(d: Path) -> list[Path]:
    src = d / "src"
    src.mkdir(parents=True)
    for i in range(3):
        (src / f"m{i}.txt").write_bytes(b"line of member %d\n" % i * 900)
    out = []
    for name, mode in (("a.tar", "w"), ("a.tar.gz", "w:gz"), ("a.tar.xz", "w:xz"), ("a.tar.bz2", "w:bz2")):
        with tarfile.open(d / name, mode) as tf:
            tf.add(src, "src")
        out.append(d / name)
    with zipfile.ZipFile(d / "a.zip", "w", zipfile.ZIP_DEFLATED) as zf:
        for p in sorted(src.iterdir()):
            zf.write(p, f"src/{p.name}")
    out.append(d / "a.zip")
    if shutil.which("7z"):
        subprocess.run(["7z", "a", "-bd", str(d / "a.7z"), "src"], cwd=d, check=True, capture_output=True)
        out.append(d / "a.7z")
    return out


def test_program(t: Path) -> None:
    if not shutil.which("strace"):
        print("[SKIP] AI3: no strace")
        return
    total = 0
    for a in make_archives(t / "arcs"):
        for args in (["l", str(a)], ["t", str(a)], ["x", str(a), str(t / "out")]):
            shutil.rmtree(t / "out", ignore_errors=True)
            _, text = traced(args, t / "log")
            n = locked_children(text)
            assert n >= 1, (args, text)
            total += n
        for i in range(3):
            assert (t / "out" / "src" / f"m{i}.txt").read_bytes() == b"line of member %d\n" % i * 900, a
    print(f"[PASS] AI3. l, t and x of 6 kinds: {total} children, all of them without rights")


def test_callers() -> None:
    """a parser or decoder of an archive is called by the modules of the child alone"""
    inside = {"arc_source.c", "arc_extract.c", "arc_job.c", "arc_box.c", "arc_points.c", "arc_detect.c", "arc_unwrap.c", "arc_rpm.c", "arc_flow.c", "arc_crypt.c", "arc_preview.c"}
    call = re.compile(r"\b(arc_(?:tar|zip|ar|iso|7z|cpio)_parse|arc_(?:parse|extract)_here|arc_tar_owner|arc_tar_stream_feed|zip_lock_open|arc_7z_decode|arc_points_collect|"
                      r"(?:gzip|xz|bzip2|zstd|lzma_alone|lzma_zip|lzma1|arc_unwrap|arc_rpm)_decode|(?:gzip|xz|bzip2|zstd)_resume|inflate_stream)\(")
    bad = []
    for p in sorted((ROOT / "src").rglob("*.c")):
        if p.name in inside or re.match(r"(inflate|zstd_|xz_|lzma|bzip2|gzip|arc_7z|arc_tar|arc_zip|arc_ar\.|arc_iso|arc_cpio|img_)", p.name):
            continue
        bad += [f"{p.name}:{i}" for i, ln in enumerate(p.read_text().splitlines(), 1) if call.search(ln.split("/*")[0]) and not ln.startswith(" *")]
    assert not bad, bad
    print("[PASS] AI4. archives are parsed and decoded by the modules of the child alone")


def test_large_secret(t: Path) -> None:
    if not shutil.which("7z"):
        print("[SKIP] AI5: no 7z")
        return
    d = t / "big"
    d.mkdir()
    (d / "b").write_bytes(random.Random(5).randbytes(70 << 20).hex().encode())          # packs to about half
    for name, kind in (("s.zip", ["-tzip", "-mem=AES256"]), ("s.7z", ["-m0=Deflate"])):
        subprocess.run(["7z", "a", "-bd", *kind, "-psecret", "-mx1", str(d / name), "b"], cwd=d, check=True, capture_output=True)
        for word, rc in ((b"secret\n", 0), (b"wrong\n", 2)):
            r, w = os.pipe()
            os.write(w, word)
            os.close(w)
            res = subprocess.run([str(DUOP), "t", "--password-fd", str(r), str(d / name)], capture_output=True, pass_fds=[r], timeout=120)
            os.close(r)
            assert res.returncode == rc, (name, word, res)
        assert (d / name).stat().st_size > 64 << 20
    print("[PASS] AI5. large encrypted members are read, a wrong password is one")


def main() -> None:
    resource.setrlimit(resource.RLIMIT_CORE, (0, resource.getrlimit(resource.RLIMIT_CORE)[1]))    # children die here on purpose: qemu writes its core dumps into the current folder
    with H.workdir() as w:
        t = Path(w)
        other = t / "other"
        other.write_text("secret")
        for arch in ("x86_64", "aarch64"):
            if not H.available(arch):
                print(f"[SKIP] {arch}: toolchain/qemu not installed")
                continue
            (t / arch).mkdir()
            exe = H.build(arch, t / arch, SRCS, cflags=["-I", str(ROOT / "tests/harness")])
            test_members(arch, exe, other)
            test_index(arch, exe, other)
            print(f"[PASS] AI1-AI2. {arch}: a decoder or a parser that lies costs its member or its archive, nothing else")
        test_program(t)
        test_callers()
        test_large_secret(t)
    print("ALL ARCHIVE ISOLATION TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
