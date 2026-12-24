"""Shared pieces of tests/test_c_arc_cache.py: the harness build, the archive corpus (every compressed kind the virtual folder unpacks to a
temporary file) and the runner with its own cache folder."""

import bz2
import gzip
import lzma
import os
import shutil
import subprocess
from pathlib import Path

import c_harness as H
from archive_fixtures import Expect, payload, tar_bytes
from arc_container_srcs import CONTAINERS

ROOT = H.ROOT
SRCS = ["tests/harness/arccache_cli.c", "src/fs/arc_cache.c", "src/fs/arc_source.c", "src/fs/arc_extract.c", "src/fs/arc_detect.c", "src/fs/arc_index.c",
        "src/fs/arc_tar.c", "src/fs/arc_zip.c", "src/fs/gzip_dec.c", "src/fs/inflate_stream.c", "src/fs/inflate.c", "src/fs/zstd_dec.c", "src/fs/zstd_fse.c",
        "src/fs/zstd_huf.c", "src/fs/zstd_seq.c", "src/core/hash_xxh.c", "src/fs/xz_dec.c", "src/fs/xz_filter.c", "src/fs/lzma_alone.c", "src/fs/lzma2_dec.c",
        "src/fs/lzma_dec.c", "src/core/hash_crc64.c", "src/fs/bzip2_dec.c", "src/core/hash.c", *CONTAINERS, "src/fs/arc_limits.c", "src/fs/arc_temp.c",
        "src/core/tmpfile.c", "src/core/string.c", "src/core/string_path.c", "src/core/utf8.c", "src/core/memory.c", "src/core/syscall.c", "src/core/try_rt.c",
        "src/core/mem_prims.c", "src/fs/arc_points.c", "src/fs/arc_open_index.c"]
MIB = 1 << 20


def build(work: Path, arch: str = "x86_64", srcs: list[str] | None = None) -> Path:
    work.mkdir(parents=True, exist_ok=True)
    have = [s for s in dict.fromkeys(srcs or SRCS) if (ROOT / s).exists() or Path(s).is_absolute()]
    return H.build(arch, work, have, cflags=["-I", str(ROOT / "tests/harness"), "-I", str(ROOT / "build")])


def run(exe: Path, script: str, cache: Path, arch: str = "x86_64", timeout: float = 300) -> list[str]:
    env = {"PATH": "/usr/bin:/bin", "XDG_CACHE_HOME": str(cache), "HOME": str(cache / "home")}
    res = subprocess.run([*H.ARCHS[arch]["run"], str(exe)], input=script.encode(), capture_output=True, env=env, timeout=timeout)
    assert res.returncode == 0, (res.returncode, res.stderr[-300:])
    return res.stdout.decode(errors="backslashreplace").splitlines()


def members() -> list[Expect]:
    """3.4 MiB in files of every size class, folders, links and a name with ".." (kept, flagged unsafe)."""
    out = [Expect("d/", "dir"), Expect("d/e/", "dir"), Expect("empty.txt", data=b""), Expect("d/small.txt", data=b"small\n")]
    out += [Expect(f"d/e/f{i}.bin", data=payload(70 + i, (i + 1) * 300000)) for i in range(4)]
    out += [Expect("late.bin", data=payload(90, 400000)), Expect("ln", "symlink", link="d/small.txt"), Expect("x/../up.txt", data=b"up\n")]
    return out


def zstd_frames(data: bytes, size: int) -> bytes:
    """independent frames of size bytes each, as pzstd and seekable writers make them"""
    return b"".join(subprocess.run(["zstd", "-q", "-c", "-3"], input=data[i:i + size], capture_output=True, check=True).stdout for i in range(0, len(data), size))


def corpus(d: Path) -> dict[str, Path]:
    d.mkdir(parents=True, exist_ok=True)
    tar = tar_bytes(members())
    single = payload(95, 3 * MIB)
    kinds = {"a.tar.gz": gzip.compress(tar, 6, mtime=0), "a.tar.xz": lzma.compress(tar, preset=1), "a.tar.bz2": bz2.compress(tar, 9),
             "a.tar.lzma": lzma.compress(tar, format=lzma.FORMAT_ALONE, preset=1), "one.bin.gz": gzip.compress(single, 1, mtime=1700000000),
             "one.bin.xz": lzma.compress(single, preset=0), "one.bin.bz2": bz2.compress(single, 1), "small.tar.gz": gzip.compress(tar_bytes(members()[:4]), 6)}
    if shutil.which("zstd"):
        kinds["a.tar.zst"] = subprocess.run(["zstd", "-q", "-c", "-3"], input=tar, capture_output=True, check=True).stdout
        kinds["b.tar.zst"] = zstd_frames(tar, 262144)                    # a frame per 256 KiB: access points
    if shutil.which("xz"):                                               # blocks of 256 KiB: access points (a single-block .xz has none)
        kinds["b.tar.xz"] = subprocess.run(["xz", "-q", "-c", "-1", "-T1", "--block-size=262144"], input=tar, capture_output=True, check=True).stdout
    out = {}
    for name, data in kinds.items():
        (d / name).write_bytes(data)
        out[name] = d / name
    return out


def slot_files(cache: Path) -> list[Path]:
    return sorted((cache / "duop" / "arcidx").glob("*.idx"))


def tamper(f: Path, pos: int, xor: int = 0x40) -> bytes:
    """flips bits of one byte of a cache file; returns the original content (to restore it)"""
    data = f.read_bytes()
    b = bytearray(data)
    b[pos % len(b)] ^= xor
    f.write_bytes(bytes(b))
    return data


def same_listing(a: list[str], b: list[str]) -> bool:
    return [ln for ln in a if ln[:2] in ("I ", "X ")] == [ln for ln in b if ln[:2] in ("I ", "X ")]


def utime_shift(p: Path, delta: float) -> None:
    st = p.stat()
    os.utime(p, ns=(st.st_atime_ns, st.st_mtime_ns + int(delta * 1e9)))
