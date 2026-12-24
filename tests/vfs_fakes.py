"""Stand-ins for the programs the VFS packages call. `fake_ssh` is an SFTP server (version 3, draft-ietf-secsh-filexfer-02) over stdio on the folder
$FAKE_ROOT: the host name picks how it behaves. `fake_docker` answers ps, exec and cp for containers that are folders of $FAKE_ROOT."""

import io
import os
import struct
import subprocess
import sys
import tarfile
import time


def s(b: bytes) -> bytes:
    return struct.pack(">I", len(b)) + b


def attrs(st: os.stat_result) -> bytes:
    return struct.pack(">IQIII", 0xD, st.st_size, st.st_mode, int(st.st_atime), int(st.st_mtime))


class Server:
    def __init__(self, mode: str) -> None:
        self.mode, self.handles, self.root = mode, {}, os.fsencode(os.environ["FAKE_ROOT"])

    def reply(self, kind: int, number: int, body: bytes) -> None:
        sys.stdout.buffer.write(s(struct.pack(">BI", kind, number) + body))
        sys.stdout.buffer.flush()

    def status(self, number: int, code: int) -> None:
        self.reply(101, number, struct.pack(">I", code) + s(b"text \x1b[31m") + s(b""))

    def path(self, p: bytes) -> bytes:
        return self.root + b"/" + (p if p.startswith(b"/") else b"/home/me/" + p)

    def names(self, handle: dict) -> bytes | None:
        entries = handle.pop("names", None)
        if entries is None:
            return None
        if self.mode == "evil":
            entries = [b"../up", b"a/b", b"/etc", b"", b"tab\there", b"esc\x1b[2J", b"line\nfeed\t9\t9", b"50%", b"a%41", b"N" * 300, b"ok"]
            return struct.pack(">I", len(entries)) + b"".join(s(n) + s(n) + struct.pack(">IQ", 1, 7) for n in entries)
        body = b"".join(s(n) + s(b"long") + attrs(os.lstat(os.path.join(handle["path"], n))) for n in entries)
        return struct.pack(">I", len(entries)) + body

    def request(self, kind: int, number: int, data: bytes) -> None:
        n = int.from_bytes(data[:4], "big")
        first, rest = data[4:4 + n], data[4 + n:]
        if kind == 11:
            h = {"path": self.path(first), "names": [b".", b"..", *os.listdir(self.path(first))]}
            self.handles[b"h%d" % number] = h
            self.reply(102, number, s(b"h%d" % number))
        elif kind == 12:
            body = self.names(self.handles[first])
            self.status(number, 1) if body is None else self.reply(104, number, body)
        elif kind == 17:
            self.reply(105, number, attrs(os.stat(self.path(first))))
        elif kind == 3:
            self.handles[b"h%d" % number] = {"fd": os.open(self.path(first), os.O_RDONLY)}
            self.reply(102, number, s(b"h%d" % number))
        elif kind == 5:
            offset, size = struct.unpack(">QI", rest)
            if self.mode == "short":
                size = min(size, 1000 + number % 7000)
            got = os.pread(self.handles[first]["fd"], size, offset)
            self.reply(103, number, s(got)) if got else self.status(number, 1)
        else:
            self.status(number, 8)

    def run(self) -> None:
        read = sys.stdin.buffer.read
        while head := read(4):
            data = read(int.from_bytes(head, "big"))
            number = int.from_bytes(data[1:5], "big")
            if data[0] == 1:
                sys.stdout.buffer.write(s(struct.pack(">BI", 2, 3)))
                sys.stdout.buffer.flush()
                continue
            if self.mode == "drops" and data[0] == 5 and number > 5:
                return
            if self.mode == "slowly":
                time.sleep(1.8)
            if self.mode == "wrong":
                number += 1000
            try:
                self.request(data[0], number, data[5:])
            except FileNotFoundError:
                self.status(number, 2)
            except PermissionError:
                self.status(number, 3)
            except OSError:
                self.status(number, 4)


def fake_ssh() -> None:
    with open(os.environ["FAKE_LOG"], "a") as log:
        log.write(repr(sys.argv[1:]) + "\n")
    host = sys.argv[sys.argv.index("--") + 1]
    if host == "unknown":
        print("Host key verification failed.\x1b[31m", file=sys.stderr)
        sys.exit(255)
    if host == "hangs":
        time.sleep(60)
    if host == "banner":
        print("Welcome to the server, dear user!", flush=True)
    if host == "floods":
        while True:
            sys.stdout.buffer.write(b"\0\0\0\x05\x68\0\0\0\x01")
    Server(host).run()


def cp(path: bytes, follow: bool) -> None:
    out = tarfile.open(fileobj=sys.stdout.buffer, mode="w|", format=tarfile.GNU_FORMAT, dereference=follow)
    if path.endswith(b"/."):
        os.scandir(path).close()
        out.add(os.fsdecode(path[:-2]), ".")
    else:
        out.add(os.fsdecode(path), os.path.basename(os.fsdecode(path)))
    out.close()


def fake_docker() -> None:
    root, args = os.fsencode(os.environ["FAKE_ROOT"]), [os.fsencode(a) for a in sys.argv[1:]]
    with open(os.environ["FAKE_LOG"], "a") as log:
        log.write(repr(sys.argv[1:]) + "\n")
    if args[0] == b"ps":
        print("web\nbare,web/alias\nstopped\n\x1b[31mbad\nhalf")
    elif args[0] == b"exec":
        name = args[1]
        if name in (b"bare", b"stopped") or not os.path.isdir(root + b"/" + name):
            sys.exit(126)
        call = [a if not a.startswith(b"/") else root + b"/" + name + a for a in args[2:]]
        res = subprocess.run(call, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        sys.stdout.buffer.write(res.stdout.replace(root + b"/" + name, b""))
        sys.exit(1 if name == b"half" else res.returncode)
    elif args[0] == b"cp":
        name, _, path = args[-2].partition(b":")
        try:
            if b"cut" in path:
                raw = io.BytesIO()
                with tarfile.open(fileobj=raw, mode="w") as t:
                    t.add(os.fsdecode(root + b"/" + name + path), "x")
                sys.stdout.buffer.write(raw.getvalue()[:3000])
                sys.exit(1)
            cp(root + b"/" + name + path, b"-L" in args)
        except OSError as e:
            print(e, file=sys.stderr)
            sys.exit(1)


if __name__ == "__main__":
    fake_ssh() if os.path.basename(sys.argv[0]) == "ssh" else fake_docker()
