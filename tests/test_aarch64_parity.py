#!/usr/bin/env python3
"""The whole freestanding C23 application -- not just the PAL walking skeleton (test_pal_selftest.py) -- must behave
identically on Linux AArch64. This builds the real aarch64 `duop` with the cross toolchain and drives it through a
PTY under qemu-aarch64: it renders both panes, copies a file with the background worker, shows the "Copied
successfully" status, writes the destination byte-exact, and quits cleanly with the terminal restored. The binary
is also checked to be the same kind of static, libc-free ELF as the x86_64 build. Skipped when the cross toolchain
or qemu-aarch64 is unavailable, so a host without them is not blocked.

PA1 the aarch64 build is a static, dependency-free AArch64 ELF
PA2 under qemu it renders, copies a file (worker + status + byte-exact destination), and quits clean
"""

from __future__ import annotations

import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools/faultlab"))
import flab  # noqa: E402

BIN = ROOT / "build_aarch64" / "duop"
QEMU = "qemu-aarch64"
BINFMT = Path("/proc/sys/fs/binfmt_misc/qemu-aarch64")   # kernel runs the AArch64 ELF transparently via qemu-user


def _binfmt_ready() -> bool:
    try:
        return BINFMT.exists() and BINFMT.read_text().splitlines()[0].strip() == "enabled"
    except OSError:
        return False


def _have_toolchain() -> bool:
    return all(shutil.which(t) for t in ("clang", "aarch64-linux-gnu-ld", QEMU)) and _binfmt_ready()


def _build() -> None:
    # TARGET is the repo-root `duop` for every ARCH, so force a separate output path: never clobber the x86_64 binary.
    cmd = ["make", "-s", "ARCH=aarch64", f"TARGET={BIN.relative_to(ROOT)}"]
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=900)
    assert r.returncode == 0 and BIN.exists(), f"aarch64 build failed:\n{r.stdout[-2000:]}{r.stderr[-2000:]}"


def _check_elf() -> None:
    hdr = subprocess.run(["readelf", "-h", str(BIN)], capture_output=True, text=True).stdout
    assert "ELF64" in hdr and "AArch64" in hdr, hdr
    seg = subprocess.run(["readelf", "-lW", str(BIN)], capture_output=True, text=True).stdout
    assert "INTERP" not in seg and "GNU_RELRO" in seg and "file type is DYN" in seg, "aarch64 duop must be a static PIE"
    assert "NEEDED" not in subprocess.run(["readelf", "-d", str(BIN)], capture_output=True, text=True).stdout
    print("[PASS] PA1. aarch64 duop is a static, dependency-free AArch64 ELF")


def _copy_scenario() -> None:
    base = Path(tempfile.mkdtemp(prefix="aaparity.", dir="/dev/shm"))
    left, right, home = base / "L", base / "R", base / "home"
    for d in (left, right, home):
        d.mkdir()
    (left / "a_note.txt").write_text("hello aarch64\n")
    (left / "big.bin").write_bytes(b"Z" * 200000)
    (left / "keep.txt").write_text("k\n")
    (right / "keep.txt").write_text("r\n")
    s = flab.Session([str(BIN), str(left), str(right)], str(left), {"HOME": str(home)})   # binfmt -> qemu-aarch64
    try:
        assert s.wait_for(lambda: s.on_screen("a_note.txt") and s.on_screen("big.bin"), 12.0), "panes did not render"
        s.send(flab.K_DOWN * 2, 0.2)                 # cursor onto big.bin (.., a_note.txt, big.bin)
        s.send(flab.K_F5, 0.2)
        assert s.wait_for(lambda: s.on_screen("destination path"), 4.0), "copy dialog did not open"
        s.send(b"\r", 0.1)
        assert s.wait_for(lambda: "Copied successfully" in s.seen, 16.0), f"no copy success (seen={sorted(s.seen)})"
        dst = right / "big.bin"
        assert dst.exists() and dst.read_bytes() == (left / "big.bin").read_bytes(), "destination not byte-exact"
        s.send(flab.K_F10, 0.3)
        assert s.wait_exit(8.0), "F10 did not quit"
        s.drain(0.2)
        assert not s.tty_dirty(), f"terminal left dirty: {s.tty_dirty()}"
        print("[PASS] PA2. aarch64 renders, copies via the worker, and quits clean under qemu")
    finally:
        s.close()
        shutil.rmtree(base, ignore_errors=True)


def main() -> int:
    if not _have_toolchain():
        print("[SKIP] aarch64 cross toolchain or qemu-aarch64 unavailable")
        return 0
    _build()
    _check_elf()
    _copy_scenario()
    print("ALL AARCH64 PARITY TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
