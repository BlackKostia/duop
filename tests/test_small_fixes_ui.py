#!/usr/bin/env python3
"""Smaller faults of file work, end to end.

SF1 an undo or a delete that has to copy to another disk leaves no half of a tree when it is canceled, and works the next time
SF2 a link that is there already is asked about in a copy: skip, overwrite, rename; the rest of the folder is copied
SF3 a folder moved onto a folder of the same name on one disk is merged; what was skipped stays, Ctrl+Z brings the moved files back
SF4 verify_copy does not report a good copy over a file in a folder without write permission as bad
SF5 a tar that is changed keeps the owners of its other members, also those in extended headers
SF6 the hex editor takes the digit E
SF7 a bulk rename finds an order in which the names are free, and says how many files kept their name
SF8 F5 and a link with a name alone put the new file into the folder of the pane
SF9 two Duops keep each other's bookmarks
"""

import io
import os
import signal
import tarfile
import tempfile

from fs_reliability_support import KEY_DOWN, KEY_ESC, KEY_F5, KEY_F6, KEY_F8, find_exdev_base, wait_for_text
from test_bg_tasks import wait_for_gone, wait_until
from test_undo_ui import CTRL_U, UNDO, Duop, snap, workers, write

F3, CTRL_S, CTRL_D, HOME, BULK = b"\x1bOR", b"\x13", b"\x04", b"\x1b[H", b"\x1bb"


def names(path: str) -> list[str]:
    return sorted(os.listdir(path))


def text(path: str) -> str:
    with open(path) as f:
        return f.read()


def first(d: Duop, name: str) -> None:
    """the cursor on the first entry, which is name"""
    d.seen(name)
    d.s.send(HOME + KEY_DOWN, wait=0.1)


def cancel_half(d: Duop, half: str) -> None:
    """cancels the job once a part of its copy, the tree `half`, is there"""
    wait_until(lambda: os.path.isdir(half) and len(names(half)) >= 2, "the copy has begun", 10)
    kid = workers(d.s.pid)[0]
    os.kill(kid, signal.SIGSTOP)
    assert len(names(half)) < 8, "it is not over"
    wait_until(lambda: "Pause" in d.s.vt.full_text(), "the window of the job", 5, d.s)
    d.s.send(b"c", wait=0.1)
    os.kill(kid, signal.SIGCONT)
    wait_until(lambda: not workers(d.s.pid), "canceled", 10, d.s)
    d.s.drain(0.3)


def test_cancel(tmp: str, other: str) -> None:
    data = os.urandom(24 << 20)
    with Duop(f"{tmp}/undo", right=f"{other}/r") as d:
        for i in range(8):
            write(f"{d.l}/tree/f{i}", data)
        first(d, "tree")
        d.s.send(KEY_F6, wait=0.2)
        d.s.send(b"\r", wait=0.2)
        wait_until(lambda: not os.path.exists(f"{d.l}/tree") and not workers(d.s.pid), "the move", 20, d.s)
        d.s.drain(0.4)
        os.write(d.s.master, UNDO)
        cancel_half(d, f"{d.l}/tree")
        assert not names(d.l) and len(names(f"{d.r}/tree")) == 8, (names(d.l), names(f"{d.r}/tree"))
        d.s.send(UNDO, wait=0.1)
        wait_until(lambda: not os.path.exists(f"{d.r}/tree"), "the second Ctrl+Z", 20, d.s)
        assert len(names(f"{d.l}/tree")) == 8

    d = Duop(f"{tmp}/trash")
    d.l = f"{other}/l"
    with d:
        for i in range(8):
            write(f"{d.l}/tree/f{i}", data)
        first(d, "tree")
        os.write(d.s.master, b"\x1b[3~")                               # Delete: to the trash, without a question
        cancel_half(d, f"{d.trash}/files/tree")
        left = [names(f"{d.trash}/{n}") for n in ("files", "info")]
        assert len(names(f"{d.l}/tree")) == 8 and left == [[], []], (names(f"{d.l}/tree"), left)
    print("[PASS] SF1. a canceled undo or delete across disks leaves no half behind")


def test_links(tmp: str) -> None:
    for key, want in ((b"s", {"link": "old"}), (b"o", {"link": "new"}), (b"r", {"link": "old", "+": "new"})):
        with Duop(f"{tmp}/{key.decode()}") as d:
            for side, target in ((d.l, "new"), (d.r, "old")):
                os.makedirs(f"{side}/t")
                os.symlink(target, f"{side}/t/link")
            for i in range(6):
                write(f"{d.l}/t/f{i}", "data")
            first(d, "t")
            d.s.send(KEY_F5, wait=0.2)
            d.s.send(b"\r", wait=0.2)
            wait_for_text(d.s, "link", timeout=5)
            d.s.send(key, wait=0.3)
            wait_until(lambda: len(names(f"{d.r}/t")) >= 6 + len(want), f"the rest: {names(f'{d.r}/t')}", 5, d.s)
            d.s.drain(0.3)
            got = {n if n == "link" else "+": os.readlink(f"{d.r}/t/{n}") for n in names(f"{d.r}/t") if os.path.islink(f"{d.r}/t/{n}")}
            assert got == want and not [n for n in names(f"{d.r}/t") if n.startswith(".")], (key, got, names(f"{d.r}/t"))
    with Duop(f"{tmp}/dir") as d:                                      # a folder is not replaced by a link
        os.symlink("new", f"{d.l}/x")
        write(f"{d.r}/x/file", "data")
        first(d, "x")
        d.s.send(KEY_F5, wait=0.2)
        d.s.send(CTRL_U + d.r.encode() + b"/\r", wait=0.4)
        d.s.send(b"o", wait=0.5)
        assert text(f"{d.r}/x/file") == "data" and names(f"{d.r}") == ["x"], names(d.r)
    print("[PASS] SF2. a link that is there already is asked about")


def test_merge(tmp: str) -> None:
    with Duop(f"{tmp}/plain") as d:
        for n in ("a", "sub/b", "sub/deep/c", "only/d"):
            write(f"{d.l}/t/{n}", f"new {n}")
        os.symlink("a", f"{d.l}/t/link")
        for n in ("old", "sub/old", "sub/deep/old"):
            write(f"{d.r}/t/{n}", "old")
        left, right = snap(d.l), snap(d.r)
        first(d, "t")
        d.s.send(KEY_F6, wait=0.2)
        d.s.send(b"\r", wait=0.4)
        d.s.send(b"o", wait=0.2)
        wait_until(lambda: not os.path.exists(f"{d.l}/t"), "one question for the folder, none for those in it", 5, d.s)
        got = snap(d.r)
        assert got == {**right, **left, **{k: right[k] for k in ("t", "t/sub", "t/sub/deep")}}, got
        d.s.send(UNDO, wait=0.5)
        wait_until(lambda: snap(d.r) == right, "Ctrl+Z", 5, d.s)
        assert snap(d.l) == left, snap(d.l)

    with Duop(f"{tmp}/both") as d:
        for side, word in ((d.l, "new"), (d.r, "old")):
            write(f"{side}/t/sub/f", word)
        write(f"{d.l}/t/sub/g", "new")
        first(d, "t")
        for key, there, here in ((b"s", "old", ["f"]), (b"o", "new", None)):
            d.s.send(KEY_F6, wait=0.2)
            d.s.send(b"\r", wait=0.4)
            d.s.send(b"o", wait=0.4)                                   # the folder t; then the file f
            d.s.send(key, wait=0.5)
            assert text(f"{d.r}/t/sub/f") == there and text(f"{d.r}/t/sub/g") == "new", key
            assert (names(f"{d.l}/t/sub") if os.path.exists(f"{d.l}/t") else None) == here, key
            d.s.send(HOME + KEY_DOWN, wait=0.1)
    with Duop(f"{tmp}/up") as d:                                       # onto the folder it is in: refused, nothing moves
        write(f"{d.l}/t/t/f", "in")
        write(f"{d.l}/t/f", "out")
        before = snap(d.l)
        first(d, "t")
        d.s.send(b"\r", wait=0.3)
        first(d, "t")
        d.s.send(KEY_F6, wait=0.2)
        d.s.send(CTRL_U + d.l.encode() + b"\r", wait=0.4)
        d.s.send(b"o", wait=0.5)
        assert snap(d.l) == before, snap(d.l)
    print("[PASS] SF3. a folder moved onto one of the same name is merged")


def test_verify(tmp: str) -> None:
    write(f"{tmp}/home/.config/duop/duoprc", "verify_copy = 1\n")
    with Duop(tmp) as d:
        write(f"{d.l}/f", "new")
        write(f"{d.r}/f", "old")
        first(d, "f")
        os.chmod(d.r, 0o555)
        d.s.send(KEY_F5, wait=0.2)
        d.s.send(b"\r", wait=0.4)
        d.s.send(b"o", wait=0.1)
        wait_for_text(d.s, "successfully", timeout=5)
        assert text(f"{d.r}/f") == "new"
    print("[PASS] SF4. verify_copy in a folder without write permission")


def test_owners(tmp: str) -> None:
    long = "a-name-that-is-longer-than-thirty-two-bytes"
    who = {"keep": (1234, 5678, "kostia", "users"), "big": (3000000, 4000000, long, long + "-group"), "none": (7, 8, "", "")}
    for kind in (tarfile.PAX_FORMAT, tarfile.GNU_FORMAT):
        with Duop(f"{tmp}/{kind}") as d:
            path = f"{d.l}/b.tar"
            with tarfile.open(path, "w", format=kind) as t:
                for n, (uid, gid, u, g) in {"a-drop": (1, 2, "x", "y"), **who}.items():
                    i = tarfile.TarInfo(n)
                    i.size, i.uid, i.gid, i.uname, i.gname, i.mtime = 3, uid, gid, u, g, 1700000000.5 if kind == tarfile.PAX_FORMAT else 1700000000
                    t.addfile(i, io.BytesIO(b"abc"))
            with tarfile.open(path) as t:
                want = {m.name: (m.uid, m.gid, m.uname, m.gname) for m in t if m.name != "a-drop"}
            first(d, "b.tar")
            d.s.send(b"\r", wait=0.4)
            first(d, "a-drop")
            d.s.send(KEY_F8, wait=0.3)
            d.s.send(b"\r", wait=0.2)
            wait_for_gone(d.s, " a-drop ")

            def owners() -> dict:
                with tarfile.open(path) as t:
                    return {m.name: (m.uid, m.gid, m.uname, m.gname) for m in t}

            wait_until(lambda: "a-drop" not in owners(), "the member is out", 5, d.s)
            assert owners() == want, (owners(), want)
    print("[PASS] SF5. a changed tar keeps the owners")


def test_hex(tmp: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/f.bin", b"AAAA")
        first(d, "f.bin")
        d.s.send(F3, wait=0.3)
        d.s.send(b"h", wait=0.1)
        d.s.send(b"E", wait=0.1)
        d.s.send(b"fEe1", wait=0.1)
        d.s.send(CTRL_S, wait=0.3)
        with open(f"{d.l}/f.bin", "rb") as f:
            assert f.read() == b"\xfe\xe1AA"
        d.s.send(KEY_ESC, wait=0.1)
        wait_for_text(d.s, "Modified")                                 # the panes again: a key read together with the Esc would be Alt + that key
    print("[PASS] SF6. the hex digit E")


def test_bulk(tmp: str) -> None:
    def rename(d: Duop, start: str, count: int, mask: bytes) -> None:
        first(d, start)
        for _ in range(count):
            d.s.send(b" ", wait=0.05)
        d.s.send(BULK, wait=0.2)
        d.s.send(mask, wait=0.1)
        d.s.send(b"\r", wait=0.4)

    with Duop(f"{tmp}/order") as d:                                    # the counter begins with 1: a0 -> a1 -> a2 -> a3
        for n in ("a0", "a1", "a2"):
            write(f"{d.l}/{n}.txt", n)
        rename(d, "a0.txt", 3, b"a{n}.txt")
        assert {n: text(f"{d.l}/{n}") for n in names(d.l)} == {"a1.txt": "a0", "a2.txt": "a1", "a3.txt": "a2"}, names(d.l)
        d.s.send(UNDO, wait=0.5)
        wait_until(lambda: names(d.l) == ["a0.txt", "a1.txt", "a2.txt"], f"Ctrl+Z: {names(d.l)}", 5, d.s)
        assert {n: text(f"{d.l}/{n}") for n in names(d.l)} == {f"{n}.txt": n for n in ("a0", "a1", "a2")}
    with Duop(f"{tmp}/taken") as d:
        for n in ("a1.txt", "a2.txt", "b2.txt"):
            write(f"{d.l}/{n}", n)
        rename(d, "a1.txt", 2, b"b{n}.txt")
        wait_for_text(d.s, "Not renamed, the new name is taken or not possible: 1", timeout=3)
        assert {n: text(f"{d.l}/{n}") for n in names(d.l)} == {"b1.txt": "a1.txt", "a2.txt": "a2.txt", "b2.txt": "b2.txt"}, names(d.l)
    print("[PASS] SF7. a bulk rename says what it left")


def test_name(tmp: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/f", "data")
        first(d, "f")
        name = f"duop-sf8-{os.getpid()}"
        d.s.send(KEY_F5, wait=0.2)
        d.s.send(CTRL_U + name.encode() + b"\r", wait=0.4)
        stray = os.path.exists(name)
        if stray:
            os.unlink(name)
        assert not stray and names(d.l) == [name, "f"], (stray, names(d.l))
    print("[PASS] SF8. a name alone means the folder of the pane")


def test_bookmarks(tmp: str) -> None:
    def close(d: Duop) -> None:
        d.s.send(KEY_ESC, wait=0.1)
        wait_for_gone(d.s, "Enter: Jump")

    def add(d: Duop) -> None:
        d.s.send(CTRL_D, wait=0.2)
        d.s.send(b"a", wait=0.2)
        close(d)

    with Duop(tmp) as a, Duop(tmp) as b:
        path = f"{a.home}/.local/share/duop/bookmarks"
        add(a)
        b.s.send(b"\t", wait=0.1)
        add(b)
        assert text(path).split() == [a.l, a.r], text(path)
        a.s.send(CTRL_D, wait=0.2)
        close(a)
        a.s.send(b"\t", wait=0.1)
        add(a)                                                         # is there already
        assert text(path).split() == [a.l, a.r], text(path)
    print("[PASS] SF9. two Duops, one list of bookmarks")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="duop_sf_") as tmp:
        base = find_exdev_base(os.stat(tmp).st_dev)
        if base:
            with tempfile.TemporaryDirectory(prefix="duop_sf_", dir=base) as other:
                test_cancel(f"{tmp}/sf1", other)
        else:
            print("[SKIP] SF1. no second file system")
        for i, test in enumerate((test_links, test_merge, test_verify, test_owners, test_hex, test_bulk, test_name, test_bookmarks), 2):
            test(f"{tmp}/sf{i}")
    print("SUCCESS: the smaller faults are gone")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
