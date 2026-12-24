"""A provider package that can change things, for tests/test_vfs_write.py and test_vfs_write_ui.py: box://<mood>/<path> is a file below $FAKE_ROOT/home/me.
It follows docs/EXTENSIONS_GUIDE.md word by word and shares no code with the packages of Duop. The mood picks what goes wrong."""

import os
import shutil
import signal
import stat
import sys
import time
from pathlib import Path

MANIFEST = "name = box\nversion = 1.0.0\nkind = vfs\nvfs_scheme = box\nexec = run\n"
CAPS = "caps = write, mkdir, remove, rename\n"


def install(pk: Path, scheme: str = "box", caps: str = CAPS) -> None:
    d = pk / f"duop-vfs-{scheme}"
    d.mkdir(parents=True, exist_ok=True)
    (d / "manifest.ini").write_text(MANIFEST.replace("box", scheme) + caps)
    (d / "run").write_text(f"#!{sys.executable}\nimport sys\nsys.path.insert(0, {str(Path(__file__).parent)!r})\nimport vfs_box\nvfs_box.main()\n")
    (d / "run").chmod(0o755)


def fail(words: str, status: int = 1) -> None:
    print(words, file=sys.stderr)
    sys.exit(status)


def quote(name: bytes) -> bytes:
    return b"".join(b"%%%02X" % c if c < 32 or c in (37, 127) else bytes([c]) for c in name)


def plain(name: bytes) -> bytes:
    out, i = b"", 0
    while i < len(name):
        if name[i] == 37 and len(name) > i + 2 and all(c in b"0123456789ABCDEFabcdef" for c in name[i + 1:i + 3]):
            out += bytes([int(name[i + 1:i + 3], 16)])
            i += 3
        else:
            out += name[i:i + 1]
            i += 1
    return out


class Provider:
    def __init__(self, args: list[bytes]) -> None:
        self.verb, self.mood, self.path = args[0].decode(), *self.place(args[1])
        self.args = args[2:]

    def place(self, uri: bytes) -> tuple[str, bytes]:
        mood, _, path = uri.split(b"://", 1)[1].partition(b"/")
        parts = [plain(p) for p in path.split(b"/") if p]
        assert not any(p in (b".", b"..") for p in parts), uri
        return mood.decode(), b"/".join([os.fsencode(os.environ["FAKE_ROOT"]) + b"/home/me", *parts])

    def list(self) -> None:
        if self.mood == "evil" and self.path.endswith(b"/e"):
            sys.stdout.write("../up\t1\t1\n..\t0\t0\td\na/b\t1\t1\n%2e%2e\t1\t1\na%2Fb\t1\t1\n%00\t1\t1\n\t1\t1\nok\t2\t5\n")
            return
        if self.mood == "found":                                       # results of a search: paths for names
            for p in sorted(Path(os.fsdecode(self.path)).rglob("*.txt")):
                print(f"{p.relative_to(os.fsdecode(self.path))}\t{p.stat().st_size}\t{int(p.stat().st_mtime)}")
            return
        for name in sorted(os.listdir(self.path)):
            p = self.path + b"/" + name
            st, link = os.lstat(p), os.path.islink(p)
            st = os.stat(p) if link and os.path.exists(p) else st
            d = stat.S_ISDIR(st.st_mode)
            sys.stdout.buffer.write(b"%s\t%d\t%d\t%s\t%d%s\n" % (quote(name), 0 if d else st.st_size, st.st_mtime, b"d" if d else b"f", st.st_mode & 0o7777, b"\tl" if link else b""))
        if self.mood == "partial" and self.path.endswith(b"/sub"):
            print("2 not shown", file=sys.stderr)

    def read(self) -> None:
        data = Path(os.fsdecode(self.path)).read_bytes()
        if self.mood == "shortens":
            data = data[:-1]
        if self.mood == "misreads":
            data = b"?" + data[1:]
        if self.mood == "renames":
            Path(os.fsdecode(self.args[0] + b".new")).write_bytes(data)
            os.rename(self.args[0] + b".new", self.args[0])
            return
        with open(self.args[0], "r+b") as f:
            for at in range(0, len(data), 65536):
                f.write(data[at:at + 65536])
                f.flush()
                if self.mood == "crawls":
                    time.sleep(0.05)

    def write(self) -> None:
        file, how = self.args
        if self.mood == "raced" or how == b"new" and os.path.lexists(self.path):
            fail("there is something", 17)
        if self.mood == "liar":
            return
        if self.mood == "dies":
            os.kill(os.getpid(), signal.SIGKILL)
        part = self.path + b".part"
        if self.mood == "flat":
            os.makedirs(os.path.dirname(self.path), exist_ok=True)
        data = Path(os.fsdecode(file)).read_bytes()
        if self.mood == "damages":
            data = data[:-1] + b"!"
        for at in range(0, len(data), 65536):
            with open(part, "ab") as f:
                f.write(data[at:at + 65536])
            if self.mood == "crawls":
                print(at + 65536, flush=True)
                time.sleep(0.05)
        open(part, "ab").close()
        shutil.copystat(file, part)
        os.rename(part, self.path)

    def mkdir(self) -> None:
        if os.path.lexists(self.path):
            fail("there is something", 17)
        if self.mood == "flat":
            print("no empty folders here", file=sys.stderr)
            return
        os.mkdir(self.path)

    def remove(self) -> None:
        if self.mood == "keeps":
            fail("box: the lid is closed")
        if not os.path.isdir(self.path) or os.path.islink(self.path):
            os.unlink(self.path)
            up = os.path.dirname(self.path)
            while self.mood == "flat" and not os.listdir(up):
                os.rmdir(up)
                up = os.path.dirname(up)
        elif self.args == [b"all"]:
            shutil.rmtree(self.path)
        else:
            os.rmdir(self.path)

    def rename(self) -> None:
        _, new = self.place(self.args[0])
        if os.path.lexists(new):
            fail("there is something", 17)
        os.rename(self.path, new)


def main() -> None:
    args = [os.fsencode(a) for a in sys.argv[1:]]
    with open(os.environ["FAKE_LOG"], "a") as log:
        log.write(repr(sys.argv[1:]) + "\n")
    p = Provider(args)
    if p.mood == "hangs":
        time.sleep(60)
    if p.mood == "readonly" and p.verb not in ("LIST", "READ"):
        fail("noise\nbox: \x1b[31mread-only")
    try:
        getattr(p, p.verb.lower())()
    except OSError as e:
        fail(f"box: {e.strerror}")
