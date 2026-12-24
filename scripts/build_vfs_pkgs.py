#!/usr/bin/env python3
"""Builds the VFS provider packages (.tar.gz + .sha256) into dist/, or the folder given: duop-vfs-sftp, duop-vfs-docker, duop-vfs-search,
duop-vfs-rclone.
The same sources give the same bytes, so the sha256 of a registry can be checked by building again."""

from __future__ import annotations

import gzip
import hashlib
import io
import re
import sys
import tarfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
NAMES = ("duop-vfs-sftp", "duop-vfs-docker", "duop-vfs-search", "duop-vfs-rclone")


def build(name: str, dist: Path) -> Path:
    src = ROOT / "packages" / name
    version = re.search(r"^version = (\S+)$", (src / "manifest.ini").read_text(encoding="utf-8"), re.M)[1]
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w", format=tarfile.USTAR_FORMAT) as tf:
        for path, mode in ((src / "manifest.ini", 0o644), (ROOT / "packages/vfs-common/duop_vfs_kit.py", 0o644), (src / name, 0o755)):
            data = path.read_bytes()
            ti = tarfile.TarInfo(path.name)
            ti.size, ti.mode, ti.uname, ti.gname = len(data), mode, "root", "root"
            tf.addfile(ti, io.BytesIO(data))
    dist.mkdir(parents=True, exist_ok=True)
    out = dist / f"{name}-{version}.tar.gz"
    out.write_bytes(gzip.compress(raw.getvalue(), 9, mtime=0))
    digest = hashlib.sha256(out.read_bytes()).hexdigest()
    Path(f"{out}.sha256").write_text(f"{digest}  {out.name}\n", encoding="utf-8")
    print(f"{digest}  {out}")
    return out


if __name__ == "__main__":
    for package in NAMES:
        build(package, Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "dist")
