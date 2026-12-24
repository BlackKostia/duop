#!/usr/bin/env python3
"""Enter on a compressed archive in a real pane (docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 3): the TaskWorker unpacks it while the UI keeps running -
the "Opening archive" dialog with Background / Cancel, Esc-free cancel that leaves nothing behind - and duoprc sets the limits.

AO1 small .tar.gz / .tar.xz / .tar.bz2 / .gz open as folders at once; no temporary file is ever visible
AO2 a big .tar.gz: the progress dialog "Opening archive" appears, Cancel gives "Operation canceled" and the pane stays in its folder, no worker is left,
    and Enter again opens it
AO3 arc_open_max_mb in duoprc: a smaller limit says "too large to browse here", a small archive still opens
AO4 a worker busy with something else: Enter on another archive opens it synchronously (no second worker, no "busy")
"""

import atexit
import shutil
import bz2
import gzip
import io
import os
import random
import sys
import tarfile
import tempfile
import time
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from archive_fixtures import Expect, tar_bytes  # noqa: E402
from test_pty import PtySession  # noqa: E402
from xz_support import xz  # noqa: E402

BINARY = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "duop"))
DOWN, UP, ENTER, BACKSPACE = b"\x1b[B", b"\x1b[A", b"\r", b"\x7f"
ALT_SHIFT_F9 = b"\x1b[20;4~"
SMALL = [Expect("readme.txt", data=b"hello archive\n"), Expect("docs/", "dir"), Expect("docs/guide.md", data=b"# guide\n" * 50)]
BIG_MIB = 768


def big_tar_gz(path: Path, mib: int) -> None:
    """A tar of one member of `mib` MiB (and a small one after it), as joined gzip members: random 8-byte words, about a second to unpack
    (zeros would be over before the dialog comes up). Below 100 MiB it is zeros: packed under the 512 KiB from which an open streams, so the limit counts."""
    rnd = random.Random(1)
    words = [rnd.randbytes(8) for _ in range(16)]
    info = tarfile.TarInfo("words.bin")
    info.size = mib << 20
    tail = tarfile.TarInfo("after.txt")
    tail.size = 5
    with open(path, "wb") as f:
        f.write(gzip.compress(info.tobuf(tarfile.GNU_FORMAT), 1, mtime=0))
        chunk = gzip.compress(b"".join(rnd.choices(words, k=1 << 17)) if mib >= 100 else bytes(1 << 20), 6, mtime=0)
        for _ in range(mib):
            f.write(chunk)
        f.write(gzip.compress(tail.tobuf(tarfile.GNU_FORMAT) + b"after" + bytes(512 - 5) + bytes(1024), 1, mtime=0))


def wait_for(sess, text, timeout=6.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        sess.drain(0.08)
        if text in sess.vt.full_text():
            return
    raise AssertionError(f"timed out waiting for {text!r}:\n{sess.vt.full_text()}")


def kill(sess):
    for step in (lambda: os.kill(sess.pid, 9), lambda: os.waitpid(sess.pid, 0), lambda: os.close(sess.master)):
        try:
            step()
        except OSError:
            pass


def children(pid: int) -> list[int]:
    out = []
    for p in os.listdir("/proc"):
        if p.isdigit():
            try:
                stat = Path(f"/proc/{p}/stat").read_text()
                if int(stat.rsplit(")", 1)[1].split()[1]) == pid and stat.rsplit(")", 1)[1].split()[0] != "Z":
                    out.append(int(p))
            except (OSError, ValueError, IndexError):
                pass
    return out


def temp_leftovers() -> list[str]:
    return [str(p) for p in Path("/tmp").glob(f"duop-{os.getuid()}-*/arc_tar_*")]


class Case:
    def __init__(self, files: dict[str, bytes], config: str = "", big: tuple[str, int] | None = None):
        self.tmp = tempfile.mkdtemp(prefix="aou_")
        atexit.register(shutil.rmtree, self.tmp, True)
        self.left, self.right = os.path.join(self.tmp, "left"), os.path.join(self.tmp, "right")
        os.makedirs(self.left)
        os.makedirs(self.right)
        for n, d in files.items():
            Path(self.left, n).write_bytes(d)
        if big:
            big_tar_gz(Path(self.left, big[0]), big[1])
        if config:
            cfg = Path(self.tmp, ".config", "duop")
            cfg.mkdir(parents=True)
            (cfg / "duoprc").write_text(config)
        self.sess = PtySession(BINARY, ["--lang", "en", self.left, self.right], cols=120, rows=35, extra_env={"HOME": self.tmp})
        self.sess.drain(0.4)

    def keys(self, *ks, wait=0.15):
        for k in ks:
            self.sess.send(k, wait=wait)

    def text(self) -> str:
        return self.sess.vt.full_text()

    def close(self):
        kill(self.sess)


def test_small():
    tar = tar_bytes(SMALL)
    c = Case({"a.tar.gz": gzip.compress(tar, 6, mtime=0), "b.tar.xz": xz(tar), "c.tar.bz2": bz2.compress(tar, 1), "d.gz": gzip.compress(b"plain\n" * 99, 6, mtime=0)})
    try:
        for i, member in enumerate(("readme.txt", "readme.txt", "readme.txt", "d")):
            c.keys(*([DOWN] * (1 if i == 0 else 1)), ENTER, wait=0.2)
            wait_for(c.sess, member)
            assert not temp_leftovers(), temp_leftovers()
            c.keys(BACKSPACE, wait=0.3)
            assert "Name" in c.text()
    finally:
        c.close()
    print("[PASS] AO1. small .tar.gz / .tar.xz / .tar.bz2 / .gz open as folders; no temporary file is visible")


def test_big_cancel():
    c = Case({}, big=("big.tar.gz", BIG_MIB))
    try:
        c.keys(DOWN, ENTER, wait=0.1)
        wait_for(c.sess, "Background", timeout=8)                        # the dialog (the status bar names the task earlier)
        assert "Opening archive" in c.text() and "Cancel" in c.text() and "/s" in c.text()
        assert children(c.sess.pid), "the worker must be running"
        c.keys(b"c", wait=0.2)
        wait_for(c.sess, "Operation canceled", timeout=8)
        time.sleep(0.3)
        assert "big.tar.gz" in c.text() and "words.bin" not in c.text(), "the pane must stay in its folder"
        assert not children(c.sess.pid), f"a worker is left: {children(c.sess.pid)}"
        assert not temp_leftovers(), temp_leftovers()
        c.keys(ENTER, wait=0.2)                                           # and again, to the end
        wait_for(c.sess, "words.bin", timeout=40)
        assert "after.txt" in c.text()
    finally:
        c.close()
    print("[PASS] AO2. a big .tar.gz: 'Opening archive' with Background / Cancel, Cancel leaves the pane, no worker and no file, Enter opens it")


def test_limit_from_config():
    tar = tar_bytes(SMALL)
    c = Case({"small.tar.gz": gzip.compress(tar, 6, mtime=0)}, config="arc_open_max_mb = 16\n", big=("big.tar.gz", 64))
    try:
        c.keys(DOWN, ENTER, wait=0.2)                                     # big.tar.gz (name order): 64 MiB > 16 MiB
        wait_for(c.sess, "too large to browse here", timeout=20)
        assert "arc_open_max_mb" in c.text()
        c.keys(DOWN, ENTER, wait=0.2)                                     # small.tar.gz
        wait_for(c.sess, "readme.txt")
    finally:
        c.close()
    print("[PASS] AO3. arc_open_max_mb = 16 in duoprc: a 64 MiB unpack is 'too large to browse here', a small archive still opens")


def test_busy_worker():
    tar = tar_bytes(SMALL)
    c = Case({"small.tar.gz": gzip.compress(tar, 6, mtime=0)}, big=("big.tar.gz", BIG_MIB))
    try:
        c.keys(DOWN, ALT_SHIFT_F9, wait=0.1)                              # Test Archive on the big one: a worker runs for seconds
        wait_for(c.sess, "Background", timeout=8)
        c.keys(ENTER, wait=0.2)                                           # Background: the dialog goes away, the task goes on
        c.keys(DOWN, ENTER, wait=0.3)                                     # small.tar.gz: opened here, in the UI
        wait_for(c.sess, "readme.txt")
        assert "busy" not in c.text().lower()
    finally:
        c.close()
    print("[PASS] AO4. while a worker is busy, Enter on another archive opens it synchronously")


def main() -> None:
    test_small()
    test_big_cancel()
    test_limit_from_config()
    test_busy_worker()
    print("ALL ARC OPEN UI TESTS PASSED.")


if __name__ == "__main__":
    main()
