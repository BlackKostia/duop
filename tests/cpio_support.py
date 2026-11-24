"""Writers and readers shared by the cpio and rpm tests (tests/test_c_arc_cpio.py, tests/test_c_arc_rpm.py): hand-made newc / odc / old-binary members, the corpus
tree written by GNU cpio, what cpio -idm leaves on disk, and the index of the parser seen as the same kind of tree."""

import bz2
import gzip
import lzma
import os
import random
import shutil
import struct
import subprocess
from pathlib import Path

from archive_fixtures import MTIME

SYM, HARD, SPECIAL, DIR = 2, 4, 32, 1
FORMATS = ("newc", "crc", "odc", "bin")


def newc(name: bytes, data: bytes = b"", mode: int = 0o100644, ino: int = 1, nlink: int = 1, mtime: int = MTIME, dev: int = 3, magic: bytes = b"070701", base: int = 0,
         size: int | None = None, namesize: int | None = None, nul: bool = True, minor: int = 0, lower: bool = False) -> bytes:
    nm = name + (b"\0" if nul else b"")
    f = b"%08x" if lower else b"%08X"
    h = magic + b"".join(f % v for v in (ino, mode, 0, 0, nlink, mtime, len(data) if size is None else size, dev, minor, 0, 0, len(nm) if namesize is None else namesize, 0))
    out = h + nm
    out += b"\0" * (-(base + len(out)) % 4)
    return out + data + b"\0" * (-len(data) % 4)


def odc(name: bytes, data: bytes = b"", mode: int = 0o100644, ino: int = 1, nlink: int = 1, mtime: int = MTIME, dev: int = 3) -> bytes:
    nm = name + b"\0"
    return b"070707" + b"%06o%06o%06o%06o%06o%06o%06o%011o%06o%011o" % (dev, ino, mode, 0, 0, nlink, 0, mtime, len(nm), len(data)) + nm + data


def binf(name: bytes, data: bytes = b"", mode: int = 0o100644, ino: int = 1, nlink: int = 1, mtime: int = MTIME, big: bool = False) -> bytes:
    e = ">" if big else "<"
    nm = name + b"\0"
    h = struct.pack(e + "HHHHHHHH", 0o070707, 3, ino, mode, 0, 0, nlink, 0) + struct.pack(e + "HH", mtime >> 16, mtime & 0xFFFF) + struct.pack(e + "H", len(nm))
    h += struct.pack(e + "HH", len(data) >> 16, len(data) & 0xFFFF)
    return h + nm + b"\0" * (len(nm) % 2) + data + b"\0" * (len(data) % 2)


TRAILERS = {"newc": newc(b"TRAILER!!!", ino=0, mode=0, nlink=1, mtime=0, dev=0), "odc": odc(b"TRAILER!!!", ino=0, mode=0, mtime=0, dev=0),
            "bin": binf(b"TRAILER!!!", mode=0, ino=0, mtime=0), "binbe": binf(b"TRAILER!!!", mode=0, ino=0, mtime=0, big=True)}


def tree(src: Path) -> dict[str, bytes]:
    """The files of the corpus: sizes 0, odd, even, a block and a large one; names of every length."""
    rnd = random.Random(7)
    files = {"empty": b"", "one": b"1", "odd3": b"abc", "even": b"abcd", "dir/a.txt": b"A" * 5, "dir/sub/b.bin": rnd.randbytes(70001), "long_" + "n" * 90 + ".txt": b"long\n",
             "block": rnd.randbytes(4096), "x/y/z/deep": b"deep\n", "sp ace": b"blank"}
    for n, b in files.items():
        p = src / n
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(b)
        p.chmod(0o755 if n == "even" else 0o644)
        os.utime(p, (MTIME, MTIME))
    os.symlink("dir/a.txt", src / "link")
    os.symlink("../one", src / "dir" / "up")
    os.link(src / "odd3", src / "hard1")
    os.link(src / "odd3", src / "hard2")
    os.mkfifo(src / "fifo")
    os.utime(src / "link", (MTIME, MTIME), follow_symlinks=False)
    for d in ("dir", "dir/sub", "x", "x/y", "x/y/z"):
        os.utime(src / d, (MTIME, MTIME))
    return files


def write_cpio(src: Path, out: Path, fmt: str) -> None:
    names = subprocess.run(["find", ".", "-mindepth", "1", "-print0"], cwd=src, capture_output=True, check=True).stdout
    names = b"\0".join(sorted(n for n in names.split(b"\0") if n)) + b"\0"
    r = subprocess.run(["cpio", "-o", "--null", "-H", fmt, "--quiet", "--reproducible"], cwd=src, input=names, capture_output=True, check=True)
    out.write_bytes(r.stdout)


def extract(arch: Path, dst: Path) -> None:
    dst.mkdir(parents=True, exist_ok=True)
    subprocess.run(["cpio", "-idm", "--quiet", "--no-absolute-filenames"], cwd=dst, input=arch.read_bytes(), capture_output=True, check=True)


def disk_state(root: Path) -> dict[str, tuple]:
    """{name: (kind, content or target, mode)} of a tree left by cpio -idm (links as the copy-in made them)."""
    out = {}
    for p in sorted(root.rglob("*")):
        rel = str(p.relative_to(root))
        st = p.lstat()
        mode = st.st_mode & 0o7777
        if p.is_symlink():
            out[rel] = ("l", os.readlink(p), 0)
        elif p.is_dir():
            out[rel] = ("d", "", mode)
        elif p.is_file():
            out[rel] = ("f", p.read_bytes(), mode)
        else:
            out[rel] = ("s", "", mode)
    return out


def index_state(raw: bytes, block: list[str]) -> dict[str, tuple]:
    out = {}
    for ln in block[1:]:
        f = ln.split()
        name = bytes.fromhex(f[0]).decode().rstrip("/")
        fl, size, off, mode = int(f[1]), int(f[2]), int(f[4]), int(f[6])
        link = bytes.fromhex(f[9]).decode() if f[9] != "-" else ""
        if fl & SYM:
            out[name] = ("l", link, 0)
        elif fl & DIR:
            out[name] = ("d", "", mode)
        elif fl & SPECIAL:
            out[name] = ("s", "", mode)
        else:
            assert off + size <= len(raw), ln
            out[name] = ("f", raw[off:off + size], mode)
    return out


def packed(raw: bytes) -> dict[str, bytes]:
    out = {"gz": gzip.compress(raw, 6, mtime=0), "bz2": bz2.compress(raw), "xz": lzma.compress(raw, format=lzma.FORMAT_XZ), "lzma": lzma.compress(raw, format=lzma.FORMAT_ALONE)}
    if shutil.which("zstd"):
        out["zst"] = subprocess.run(["zstd", "-q", "-c"], input=raw, capture_output=True, check=True).stdout
    return out


def extract_of(arch: Path, dst: Path) -> Path:
    extract(arch, dst)
    return dst


