"""What the VFS providers of Duop share (scripts/build_vfs_pkgs.py puts a copy into every package).

A provider is run as `<exec> LIST <uri>` or `<exec> READ <uri> <file>`. Duop stops it after a moment without output, so an empty line goes out while
it works - an empty line is no entry - and the provider itself ends at its own deadline. What a server, a container or a search tool says is
data: a name never leaves its folder, never reaches a shell and never brings a control character to the terminal.
"""

from __future__ import annotations

import os
import re
import signal
import stat
import subprocess
import sys
from typing import Callable, Iterable, NamedTuple, NoReturn

LIST_SECONDS, READ_SECONDS = 10.0, 25.0
BEAT = 0.4
MAX_ENTRIES = 100_000
NAME_BYTES = 255                                   # Duop keeps no more of a name
LIST_BYTES = 7 << 20                               # Duop refuses a listing above 8 MiB


class Fail(Exception):
    """the call cannot be done: its text goes to stderr"""


class Timeout(Fail):
    pass


class Entry(NamedTuple):
    name: bytes
    size: int = 0
    mtime: int = 0
    is_dir: bool = False


def start_clock(seconds: float) -> None:
    """an empty line every BEAT seconds; Timeout wherever the program is once the time is over"""
    left = [int(seconds / BEAT)]

    def beat(_sig: int, _frame: object) -> None:
        left[0] -= 1
        if left[0] <= 0:
            stop_clock()
            raise Timeout(f"no answer within {seconds:g} s")
        os.write(1, b"\n")

    signal.signal(signal.SIGALRM, beat)
    signal.setitimer(signal.ITIMER_REAL, BEAT, BEAT)


def stop_clock() -> None:
    signal.setitimer(signal.ITIMER_REAL, 0)


def encode(name: bytes) -> bytes:
    """a name as the listing and the URI hold it: control characters as %XX, and a % only where it would be read as such"""
    return re.sub(rb"[\x00-\x1f\x7f]|%(?=[0-9A-Fa-f]{2})", lambda m: b"%%%02X" % m[0][0], name)


def decode(text: bytes) -> bytes:
    return re.sub(rb"%([0-9A-Fa-f]{2})", lambda m: bytes([int(m[1], 16)]), text)


def safe_name(name: bytes, inner: bool = False) -> bool:
    """one component of a path, or with inner a relative path of such components"""
    parts = name.split(b"/") if inner else [name]
    return all(p not in (b"", b".", b"..") and b"/" not in p for p in parts)


def print_listing(entries: Iterable[Entry], note: str = "", inner: bool = False) -> None:
    """every entry, or a last line that says how many are missing"""
    lines, size, missing = [], 0, 0
    for e in entries:
        name = encode(e.name)
        if not safe_name(e.name, inner) or len(name) > NAME_BYTES or len(lines) >= MAX_ENTRIES or size > LIST_BYTES:
            missing += 1
            continue
        lines.append(b"%s\t%d\t%d%s\n" % (name, max(e.size, 0), max(e.mtime, 0), b"\td" if e.is_dir else b""))
        size += len(lines[-1])
    notes = [note] if note else []
    if missing:
        notes.append(f"{missing} not shown")
    lines += [b"(%s)\t0\t0\n" % n.encode() for n in notes]
    stop_clock()
    out = memoryview(b"".join(lines))
    while out:
        out = out[os.write(1, out):]


class Target:
    """the file Duop made for READ: written in place, never above the limit"""

    def __init__(self, path: str) -> None:
        self.max = int(os.environ.get("DUOP_VFS_MAX_MB") or 256) << 20
        self.fd = os.open(path, os.O_WRONLY | os.O_TRUNC | os.O_NOFOLLOW | os.O_CLOEXEC)

    def write_at(self, offset: int, data: bytes) -> None:
        if offset + len(data) > self.max:
            raise Fail(f"the file is larger than {self.max >> 20} MiB (DUOP_VFS_MAX_MB)")
        view = memoryview(data)
        while view:
            n = os.pwrite(self.fd, view, offset)
            view, offset = view[n:], offset + n

    def copy_from(self, read: Callable[[int], bytes]) -> int:
        offset = 0
        while data := read(1 << 18):
            self.write_at(offset, data)
            offset += len(data)
        return offset

    def close(self) -> None:
        os.close(self.fd)                          # a full disk may be reported only here


def copy_file(path: bytes, target: str) -> None:
    fd = os.open(path, os.O_RDONLY | os.O_NONBLOCK | os.O_CLOEXEC)
    if not stat.S_ISREG(os.fstat(fd).st_mode):
        raise Fail("not a regular file")
    out = Target(target)
    out.copy_from(lambda n: os.read(fd, n))
    out.close()


def spawn(argv: list[str | bytes], **kw: object) -> subprocess.Popen:
    """a program without a shell and without the terminal: it can neither ask nor print there"""
    try:
        return subprocess.Popen(argv, **{"stdin": subprocess.DEVNULL, "stdout": subprocess.PIPE, "stderr": subprocess.DEVNULL, **kw})
    except OSError as e:
        raise Fail(f"{os.fsdecode(argv[0])}: {e.strerror}") from None


def output(argv: list[str | bytes], limit: int = 32 << 20, **kw: object) -> tuple[int, bytes]:
    """exit status and stdout; the program is stopped when the time is over or it says more than limit"""
    p = spawn(argv, **kw)
    data = bytearray()
    try:
        while chunk := os.read(p.stdout.fileno(), 1 << 16):
            data += chunk
            if len(data) > limit:
                raise Fail(f"{os.fsdecode(argv[0])}: too much output")
        return p.wait(), bytes(data)
    except BaseException:
        p.kill()
        raise


def main(scheme: str, listing: Callable[[bytes], None], read: Callable[[bytes, str], None]) -> NoReturn:
    """listing and read get what follows <scheme>:// ; exit status 0 only when all of it was done"""
    args, prefix = sys.argv[1:], f"{scheme}://"
    if not (len(args) == 2 and args[0] == "LIST" or len(args) == 3 and args[0] == "READ") or not args[1].startswith(prefix):
        print(f"usage: LIST {prefix}... | READ {prefix}... <file>", file=sys.stderr)
        sys.exit(2)
    rest = os.fsencode(args[1][len(prefix):])
    try:
        start_clock(LIST_SECONDS if args[0] == "LIST" else READ_SECONDS)
        if args[0] == "LIST":
            listing(rest)
        else:
            read(rest, args[2])
        stop_clock()
    except (Fail, OSError, ValueError) as e:
        stop_clock()
        print(f"{scheme}: {encode(str(e).encode(errors='replace')).decode(errors='replace')}", file=sys.stderr)
        sys.exit(1)
    sys.exit(0)
