#!/usr/bin/env python3
"""The archive index cache in a real pane (src/fs/arc_cache.c through archive_vfs.c / arc_open_bg.c / app_arc_open.c), on a pty.

CU1 entering a .tar.gz stores its index in $XDG_CACHE_HOME/duop/arcidx (0700 folder, 0600 file); leaving and entering again lists it from the
    cache; F3 on a member near the start reads it lazily (the viewer shows it)
CU2 a .tar.xz with arc_open_max_mb = 8 (a 2 MiB lazy budget): F3 on a member past it unpacks the archive in the worker and says so; the pane keeps
    its folder; F3 again opens the member; the cache survives a restart of the program
CU3 the archive changed on disk: the next Enter unpacks it again (the stale cache is not used) and stores the new index
CU4 a .tar.gz with the same budget: the first open left access points, so F3 on that far member decodes from the nearest one and opens at once;
    the same for a .tar.bz2 (its blocks are the points) and a .tar.zst of several frames
CU5 the streaming open: with arc_open_max_mb = 16 a .tar.gz unpacking to 68 MiB (too large for the temporary file before) opens, indexed while it
    decodes; its small member reads at once
"""

import atexit
import bz2
import gzip
import lzma
import os
import shutil
import stat
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from arccache_support import members, zstd_frames  # noqa: E402
from archive_fixtures import Expect, tar_bytes  # noqa: E402
from test_arc_open_ui import kill, wait_for  # noqa: E402
from test_pty import PtySession  # noqa: E402

BINARY = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "duop"))
DOWN, ENTER, BACKSPACE, F3, ESC, HOME = b"\x1b[B", b"\r", b"\x7f", b"\x1bOR", b"\x1b", b"\x1b[H"


class Session:
    def __init__(self, tmp: str):
        self.tmp = tmp
        self.left = os.path.join(tmp, "left")
        env = {"HOME": tmp, "XDG_CACHE_HOME": os.path.join(tmp, "cache")}
        self.sess = PtySession(BINARY, ["--lang", "en", self.left, os.path.join(tmp, "right")], cols=120, rows=35, extra_env=env)
        self.sess.drain(0.4)

    def keys(self, *ks: bytes, wait: float = 0.15) -> None:
        for k in ks:
            self.sess.send(k, wait=wait)

    def text(self) -> str:
        return self.sess.vt.full_text()

    def goto(self, *names: str) -> None:
        """the cursor on an entry of the pane by walking down from the top (names in order of appearance)"""
        for name in names:
            self.keys(HOME, wait=0.1)
            for _ in range(40):
                if self.cursor_on(name):
                    break
                self.keys(DOWN, wait=0.05)

    def cursor_on(self, name: str) -> bool:
        st = self.text().splitlines()[-2]                               # the status bar shows the entry under the cursor first
        return st.strip().startswith(name)

    def close(self) -> None:
        kill(self.sess)


def setup(config: str = "", kind: str = "gz") -> str:
    tmp = tempfile.mkdtemp(prefix="acu_")
    atexit.register(shutil.rmtree, tmp, True)
    for d in ("left", "right"):
        os.makedirs(os.path.join(tmp, d))
    tar = tar_bytes(members())
    packed = gzip.compress(tar, 6, mtime=0) if kind == "gz" else bz2.compress(tar, 9) if kind == "bz2" else zstd_frames(tar, 1 << 20) if kind == "zst" else lzma.compress(tar, preset=1)
    Path(tmp, "left", f"a.tar.{kind}").write_bytes(packed)
    if config:
        cfg = Path(tmp, ".config", "duop")
        cfg.mkdir(parents=True)
        (cfg / "duoprc").write_text(config)
    return tmp


def cache_files(tmp: str) -> list[Path]:
    return sorted(Path(tmp, "cache", "duop", "arcidx").glob("*.idx"))


def enter(s: Session, name: str = "a.tar.gz") -> None:
    s.goto(name)
    s.keys(ENTER, wait=0.4)
    wait_for(s.sess, "late.bin", timeout=10)


def leave(s: Session, name: str = "a.tar.gz") -> None:
    s.keys(HOME, ENTER, wait=0.4)                                       # ".." at the root: back to the real folder
    wait_for(s.sess, name)


def test_lazy_view() -> None:
    tmp = setup()
    s = Session(tmp)
    try:
        enter(s)
        files = cache_files(tmp)
        assert len(files) == 1, files
        assert stat.S_IMODE(files[0].stat().st_mode) == 0o600 and stat.S_IMODE(files[0].parent.stat().st_mode) == 0o700
        leave(s)
        before = files[0].stat().st_mtime_ns
        enter(s)                                                        # from the cache: nothing stored again
        assert cache_files(tmp)[0].stat().st_mtime_ns == before
        s.goto("d")
        s.keys(ENTER, wait=0.3)
        s.goto("small.txt")
        s.keys(F3, wait=0.5)
        wait_for(s.sess, "File Viewer")
        assert "arc_view_" in s.text() and " small " in s.text(), s.text()
        s.keys(ESC, wait=0.3)
        print("[PASS] CU1. the index is stored (0700 / 0600) on the first Enter, the second Enter lists from the cache, F3 reads a member lazily")
    finally:
        s.close()


def test_materialize() -> None:
    tmp = setup("arc_open_max_mb = 8\n", "xz")
    s = Session(tmp)
    try:
        enter(s, "a.tar.xz")
        s.close()
        s = Session(tmp)                                                # a new process: only the cache file remembers the archive
        enter(s, "a.tar.xz")
        s.goto("late.bin")
        s.keys(F3, wait=0.5)
        wait_for(s.sess, "unpacked for reading", timeout=10)
        assert "late.bin" in s.text() and "a.tar.xz" in s.text()
        s.keys(F3, wait=0.6)
        wait_for(s.sess, "File Viewer", timeout=8)
        s.keys(ESC, wait=0.3)
        print("[PASS] CU2. a member past the lazy budget: the worker unpacks the archive ('unpacked for reading'), the pane keeps its folder, "
              "F3 again opens it; the cache outlives the process")
    finally:
        s.close()


def test_changed() -> None:
    tmp = setup()
    s = Session(tmp)
    try:
        enter(s)
        leave(s)
        old = cache_files(tmp)[0].read_bytes()
        arc = Path(tmp, "left", "a.tar.gz")
        arc.write_bytes(gzip.compress(tar_bytes(members() + [Expect("new.txt", data=b"new\n")]), 6, mtime=0))
        s.keys(b"\x12", wait=0.4)                                       # Ctrl+R
        enter(s)
        wait_for(s.sess, "new.txt")
        assert cache_files(tmp)[0].read_bytes() != old, "the new index replaced the stale one"
        print("[PASS] CU3. the archive changed on disk: Enter unpacks it again, lists the new member and stores the new index")
    finally:
        s.close()


def test_points() -> None:
    for kind in ("gz", "bz2", *(["zst"] if shutil.which("zstd") else [])):
        tmp = setup("arc_open_max_mb = 8\n", kind)
        s = Session(tmp)
        try:
            enter(s, f"a.tar.{kind}")
            assert len(list(Path(tmp, "cache", "duop", "arcidx").glob("*.cpt"))) == 1, (kind, "the background open stored the access points")
            s.close()
            s = Session(tmp)
            enter(s, f"a.tar.{kind}")
            s.goto("late.bin")
            s.keys(F3, wait=0.6)
            wait_for(s.sess, "File Viewer", timeout=8)
            assert "unpacked for reading" not in s.text(), kind
            s.keys(ESC, wait=0.3)
        finally:
            s.close()
    print("[PASS] CU4. a .tar.gz, a .tar.bz2 and a .tar.zst of several frames: the first open stored access points; F3 on a member past the lazy budget opens at once from the nearest one")


def test_streaming() -> None:
    tmp = setup("arc_open_max_mb = 16\n")
    big = tar_bytes([Expect("noise.bin", data=os.urandom(4 << 20)), Expect("zeros.bin", data=bytes(64 << 20)), Expect("tail.txt", data=b"the end\n")])
    Path(tmp, "left", "a.tar.gz").write_bytes(gzip.compress(big, 1, mtime=0))
    s = Session(tmp)
    try:
        s.goto("a.tar.gz")
        s.keys(ENTER, wait=0.4)
        wait_for(s.sess, "tail.txt", timeout=20)
        assert "too large" not in s.text()
        s.goto("tail.txt")
        s.keys(F3, wait=0.6)
        wait_for(s.sess, "File Viewer", timeout=8)
        assert "the end" in s.text()
        s.keys(ESC, wait=0.3)
        print("[PASS] CU5. arc_open_max_mb = 16: a .tar.gz unpacking to 68 MiB opens through the streaming index (no temporary file); its last member reads")
    finally:
        s.close()


def main() -> None:
    test_lazy_view()
    test_materialize()
    test_changed()
    test_points()
    test_streaming()
    print("ALL ARCHIVE CACHE UI TESTS PASSED.")


if __name__ == "__main__":
    main()
