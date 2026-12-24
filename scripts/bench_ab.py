#!/usr/bin/env python3
"""Two Duop binaries side by side: is the new one slower? The runs alternate, so a busy machine hurts both alike.

  scripts/bench_ab.py OLD NEW [--rounds N] [--dir BIG_FOLDER] [--limit PERCENT]

Rows: process start, first frame of a small folder and of 100,000 files (tmpfs), the same folder loaded and sorted, peak memory; with --dir also that folder.
Exit status 1 when a median grew by more than --limit percent (10) and by more than 0.3 ms / 64 KiB."""

import argparse
import fcntl
import os
import pty
import select
import statistics
import struct
import sys
import tempfile
import termios
import time


def start(binary: str, *args: str) -> float:
    t0 = time.perf_counter()
    pid = os.posix_spawn(binary, [binary, *args], {"HOME": "/nonexistent"}, file_actions=[(os.POSIX_SPAWN_OPEN, 1, "/dev/null", os.O_WRONLY, 0)])
    os.waitpid(pid, 0)
    return (time.perf_counter() - t0) * 1000


def session(binary: str, folder: str, mark: bytes) -> tuple[float, float, float]:
    """The milliseconds until mark is drawn and until the last output (then 0.25 s of silence: loaded and sorted), the peak memory in KiB."""
    t0 = time.perf_counter()
    pid, fd = pty.fork()
    if pid == 0:
        fcntl.ioctl(0, termios.TIOCSWINSZ, struct.pack("HHHH", 40, 120, 0, 0))
        os.execve(binary, [binary, folder, "/dev/shm"], {"HOME": "/nonexistent", "TERM": "xterm-256color", "LANG": "C.UTF-8"})
    buf, first, last = b"", 0.0, 0.0
    while select.select([fd], [], [], 0.25 if first else 30)[0]:
        buf += os.read(fd, 1 << 16)
        last = (time.perf_counter() - t0) * 1000
        if not first and mark in buf:
            first = last
    if not first:
        raise SystemExit(f"{binary}: no {mark!r} in {folder}")
    with open(f"/proc/{pid}/status") as f:                      # ru_maxrss would report this Python, which the child was forked from
        peak = next(int(x.split()[1]) for x in f if x.startswith("VmHWM:"))
    os.write(fd, b"\x1b[21~")
    while True:
        try:
            if not os.read(fd, 1 << 16):
                break
        except OSError:
            break
    os.waitpid(pid, 0)
    os.close(fd)
    return first, last, peak


def measure(binary: str, small: str, big: str, extra: str | None, rows: dict) -> None:
    def put(name: str, value: float) -> None:
        rows.setdefault(name, []).append(value)
    for _ in range(10):
        put("start (--version), ms", start(binary, "--version"))
    for _ in range(3):
        t, _, rss = session(binary, small, b"file_07")
        put("small folder, first frame, ms", t)
        put("small folder, peak memory, KiB", rss)
    first, last, rss = session(binary, big, b".dat")
    put("100,000 files, first frame, ms", first)
    put("100,000 files, loaded and sorted, ms", last)
    put("100,000 files, peak memory, KiB", rss)
    if extra:
        t, _, rss = session(binary, extra, b".dat")
        put("--dir (*.dat), first frame, ms", t)
        put("--dir (*.dat), peak memory, KiB", rss)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("old")
    ap.add_argument("new")
    ap.add_argument("--rounds", type=int, default=15)
    ap.add_argument("--dir")
    ap.add_argument("--limit", type=float, default=10)
    a = ap.parse_args()
    bins = [os.path.abspath(a.old), os.path.abspath(a.new)]
    res: list[dict] = [{}, {}]
    with tempfile.TemporaryDirectory(prefix="duop_ab_", dir="/dev/shm" if os.path.isdir("/dev/shm") else None) as t:
        small, big = os.path.join(t, "small"), os.path.join(t, "big")
        for d, names in ((small, (f"file_{i:02d}" for i in range(20))), (big, (f"f_{i:06d}.dat" for i in range(100000)))):
            os.mkdir(d)
            for n in names:
                os.close(os.open(os.path.join(d, n), os.O_CREAT | os.O_WRONLY, 0o644))
        for r in range(a.rounds):
            for k in ((0, 1), (1, 0))[r % 2]:
                measure(bins[k], small, big, a.dir, res[k])
    slower = 0
    print(f"{'median':38s} {'old':>10s} {'new':>10s}   change")
    for name in res[0]:
        o, n = (statistics.median(x[name]) for x in res)
        bad = n > o * (1 + a.limit / 100) and n - o > (64 if "KiB" in name else 0.3)
        slower += bad
        print(f"{name:38s} {o:10.2f} {n:10.2f} {(n / o - 1) * 100:+7.1f} %{'  SLOWER' if bad else ''}")
    o, n = (os.path.getsize(b) for b in bins)
    print(f"{'binary, bytes':38s} {o:10d} {n:10d} {(n / o - 1) * 100:+7.1f} %")
    return 1 if slower else 0


if __name__ == "__main__":
    sys.exit(main())
