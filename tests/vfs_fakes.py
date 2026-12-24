"""Stand-ins for the programs the VFS packages call. `fake_ssh` is an SFTP server (version 3, draft-ietf-secsh-filexfer-02) over stdio on the folder
$FAKE_ROOT: the host name picks how it behaves. `fake_docker` answers ps, exec and cp for containers that are folders of $FAKE_ROOT."""

import io
import os
import random
import select
import struct
import subprocess
import sys
import tarfile
import time


def s(b: bytes) -> bytes:
    return struct.pack(">I", len(b)) + b


def attrs(st: os.stat_result) -> bytes:
    return struct.pack(">IQIII", 0xD, st.st_size, st.st_mode, int(st.st_atime), int(st.st_mtime))


def spoil(rng: random.Random, data: bytes) -> bytes:
    """a damaged answer: bytes changed, cut, or a length that promises too much"""
    b = bytearray(data)
    kind = rng.randrange(8)
    if kind == 0:
        for _ in range(rng.randrange(1, 6)):
            b[rng.randrange(len(b))] = rng.choice([0, 1, 0x7F, 0x80, 0xFF, rng.randrange(256)])
    elif kind == 1:
        del b[rng.randrange(len(b)):]
    elif kind == 2:
        at = rng.randrange(max(1, len(b) - 4))
        b[at:at + 4] = rng.choice([b"\xff" * 4, b"\x7f\xff\xff\xff", b"\0\0\0\0", b"\0\x10\0\0"])
    return bytes(b)


class Server:
    def __init__(self, mode: str) -> None:
        self.mode, self.handles, self.root = mode, {}, os.fsencode(os.environ["FAKE_ROOT"])
        self.rng, self.held = random.Random(int(os.environ.get("FAKE_SEED", "0"))), []

    def reply(self, kind: int, number: int, body: bytes) -> None:
        data = s(struct.pack(">BI", kind, number) + body)
        if self.mode == "shuffle" and kind == 103:
            self.held.append(data)
            return
        sys.stdout.buffer.write(spoil(self.rng, data) if self.mode == "noise" else data)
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

    def read(self, n: int) -> bytes:
        """n bytes of the client; the answers held back go out in another order once it waits for them"""
        if self.mode != "shuffle":
            return sys.stdin.buffer.read(n)
        data = b""
        while len(data) < n:
            if self.held and (len(self.held) > 9 or not select.select([0], [], [], 0.01)[0]):
                self.rng.shuffle(self.held)
                sys.stdout.buffer.write(b"".join(self.held))
                sys.stdout.buffer.flush()
                self.held.clear()
            part = os.read(0, n - len(data))
            if not part:
                return b""
            data += part
        return data

    def run(self) -> None:
        read = self.read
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


def fake_login(host: str) -> None:
    """a server that wants a password or a yes to its key: only on the terminal, and once: then the shared connection serves everybody"""
    open_connection = os.path.join(os.environ["FAKE_ROOT"], "..", f"connected-{host}")
    if os.path.exists(open_connection):
        return
    words = {"pass": "me@pass: Permission denied (publickey,password).", "newkey": "Host key verification failed."}[host]
    if "BatchMode=yes" not in sys.argv:
        with open("/dev/tty", "r+b", buffering=0) as tty:
            tty.write({"pass": b"me@pass's password: ", "newkey": b"Are you sure you want to continue connecting (yes/no)? "}[host])
            if tty.readline() == {"pass": b"sesame\n", "newkey": b"yes\n"}[host]:
                open(open_connection, "w").close()
                return
    print("a line of the server's banner\n" + words, file=sys.stderr)
    sys.exit(255)


def fake_ssh() -> None:
    with open(os.environ["FAKE_LOG"], "a") as log:
        log.write(repr(sys.argv[1:]) + "\n")
    host = sys.argv[sys.argv.index("--") + 1]
    if host in ("pass", "newkey"):
        fake_login(host)
    if "-n" in sys.argv:                                               # as ssh does: the server sees the end of its input
        os.dup2(os.open(os.devnull, os.O_RDONLY), 0)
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
