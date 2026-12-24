"""What the VFS providers of Duop share (scripts/build_vfs_pkgs.py puts a copy into every package).

A provider is run as `<exec> LIST <uri>` or `<exec> READ <uri> <file>`, and with `caps` in its manifest also as WRITE, MKDIR, REMOVE, RENAME. Duop stops it after a moment without output, so an empty line goes out while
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
JOB = "DUOP_VFS_JOB" in os.environ                 # a copy in the background: the user decides how long it takes, notes go to stderr
EXISTS = 17                                        # exit status: something has the new name already
MAX_ENTRIES = 100_000
NAME_BYTES = 255                                   # Duop keeps no more of a name
LIST_BYTES = 7 << 20                               # Duop refuses a listing above 8 MiB


class Fail(Exception):
    """the call cannot be done: its text goes to stderr"""


class Timeout(Fail):
    pass


class Exists(Fail):
    """there is something under the new name"""


class Entry(NamedTuple):
    name: bytes
    size: int = 0
    mtime: int = 0
    is_dir: bool = False
    mode: int = -1                                 # rights, -1: not known
    link: bool = False                             # is_dir and size are those of what it leads to


def start_clock(seconds: float, done: Callable[[], int] | None = None) -> None:
    """an empty line every BEAT seconds, or the bytes that are done; Timeout wherever the program is once the time is over (0: never)"""
    left = [int(seconds / BEAT) or -1]

    def beat(_sig: int, _frame: object) -> None:
        left[0] -= 1
        if left[0] == 0:
            stop_clock()
            raise Timeout(f"no answer within {seconds:g} s")
        os.write(1, b"%d\n" % done() if done else b"\n")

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
        more = b"\td" if e.is_dir else b""
        if e.mode >= 0 or e.link:
            more = b"\t%s\t%d%s" % (b"d" if e.is_dir else b"f", e.mode & 0o7777 if e.mode >= 0 else 0o755 if e.is_dir else 0o644, b"\tl" if e.link else b"")
        lines.append(b"%s\t%d\t%d%s\n" % (name, max(e.size, 0), max(e.mtime, 0), more))
        size += len(lines[-1])
    notes = [note] if note else []
    if missing:
        notes.append(f"{missing} not shown")
    if notes and JOB:
        print(", ".join(notes), file=sys.stderr)
    else:
        lines += [b"(%s)\t0\t0\n" % n.encode() for n in notes]
    stop_clock()
    out = memoryview(b"".join(lines))
    while out:
        out = out[os.write(1, out):]


class Target:
    """the file Duop made for READ: written in place, never above the limit"""

    def __init__(self, path: str) -> None:
        self.max = 1 << 62 if JOB else int(os.environ.get("DUOP_VFS_MAX_MB") or 256) << 20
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


def main(scheme: str, listing: Callable[[bytes], None], read: Callable[[bytes, str], None], **change: Callable[..., None]) -> NoReturn:
    """listing and read get what follows <scheme>:// ; exit status 0 only when all of it was done. change, for the words in `caps` of the manifest:
    write(rest, file, replace), mkdir(rest), remove(rest, everything), rename(rest, new rest)"""
    args, prefix = sys.argv[1:], f"{scheme}://"
    verb, uris = args[0] if args else "", 2 if args[:1] == ["RENAME"] else 1
    rest = args[1 + uris:]
    fits = {"LIST": not rest, "READ": len(rest) == 1, "WRITE": len(rest) == 2 and rest[1] in ("new", "replace"), "MKDIR": not rest, "REMOVE": rest in ([], ["all"]), "RENAME": not rest}
    if not fits.get(verb) or len(args) < 1 + uris or not all(a.startswith(prefix) for a in args[1:1 + uris]) or not (verb in ("LIST", "READ") or verb.lower() in change):
        print(f"usage: LIST {prefix}... | READ {prefix}... <file>" + "".join(f" | {c.upper()} ..." for c in change), file=sys.stderr)
        sys.exit(2)
    at = [os.fsencode(a[len(prefix):]) for a in args[1:1 + uris]]
    try:
        if verb != "WRITE":
            start_clock(0 if JOB else LIST_SECONDS if verb == "LIST" else READ_SECONDS)
        if verb == "LIST":
            listing(at[0])
        elif verb == "READ":
            read(at[0], rest[0])
        elif verb == "WRITE":
            change["write"](at[0], rest[0], rest[1] == "replace")
        elif verb == "REMOVE":
            change["remove"](at[0], bool(rest))
        else:
            change[verb.lower()](*at)
        stop_clock()
    except (Fail, OSError, ValueError) as e:
        stop_clock()
        print(f"{scheme}: {encode(str(e).encode(errors='replace')).decode(errors='replace')}", file=sys.stderr)
        sys.exit(EXISTS if isinstance(e, Exists) else 1)
    sys.exit(0)
