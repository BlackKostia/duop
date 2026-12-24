#!/usr/bin/env python3
"""The editor on F4 (src/ui/edit_*.c, src/fs/edit_file.c, src/app/app_edit.c) in a real terminal.

ED1 typing, Enter with the indentation, Tab as the file has it, Backspace, words, lines, undo, redo; nothing else in the file changes
ED2 finding (any case, back, over the end), going to a line, replacing one by one and all
ED3 selecting, copying, cutting, pasting; what the terminal pastes neither indents nor does anything
ED4 CR LF, no newline at the end, bytes that are no UTF-8, wide letters and accents stay as they were
ED5 rights, attributes, hard and symbolic links stay; a file without a name any more is made again
ED6 changed by another program: a question; read-only, a write that fails half way, a folder that may not be changed: nothing is lost
ED7 closing asks; a program that is ended leaves the text in <name>.save
ED8 `editor` of duoprc, $EDITOR, binary and too large files
ED9 a long line, many lines, the mouse, a small window
"""

import multiprocessing
import os
import signal
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_bg_tasks import wait_for_gone, wait_for_text, wait_until  # noqa: E402
from fs_reliability_support import BINARY, PtySession, clear_filter, focus_by_filter  # noqa: E402

F2, F3, SF3, F4, F10, ESC, ENTER = b"\x1b[12~", b"\x1b[13~", b"\x1b[1;2R", b"\x1b[14~", b"\x1b[21~", b"\x1b", b"\r"
UP, DOWN, RIGHT, LEFT, HOME, END = (b"\x1b[" + c for c in (b"A", b"B", b"C", b"D", b"H", b"F"))
SDOWN, SRIGHT, SEND, CHOME, CEND, CRIGHT, CLEFT = (b"\x1b[1;" + c for c in (b"2B", b"2C", b"2F", b"5H", b"5F", b"5C", b"5D"))
DEL, BS = b"\x1b[3~", b"\x7f"


def ctrl(c: str) -> bytes:
    return bytes([ord(c) & 31])


class Ed:
    def __init__(self, tmp: str, rc: str = "", cols: int = 100, rows: int = 30, lang: str = "en", **env):
        self.d, self.home, self.arg = f"{tmp}/d", f"{tmp}/home", ["--lang", lang]
        os.makedirs(self.d, exist_ok=True)
        os.makedirs(f"{self.home}/.config/duop", exist_ok=True)
        with open(f"{self.home}/.config/duop/duoprc", "w") as f:
            f.write(rc)
        self.env = {"HOME": self.home, "EDITOR": "", **env}
        self.ended = False
        self.size = {"cols": cols, "rows": rows}

    def __enter__(self):
        self.s = PtySession(BINARY, [*self.arg, self.d, self.d], extra_env=self.env, **self.size)
        self.s.drain(0.3)
        return self

    def __exit__(self, *exc):
        if not exc[0] and not self.ended:
            self.s.send(F10, wait=0.1)
            assert self.s.wait_exit(timeout=3) == 0

    def file(self, name: str, data, mode: int = 0o644) -> str:
        p = f"{self.d}/{name}"
        with open(p, "wb") as f:
            f.write(data if isinstance(data, bytes) else data.encode())
        os.chmod(p, mode)
        return p

    def open(self, name: str, expect: str = "^S ") -> None:
        self.s.send(b"\x12", wait=0.05)
        wait_until(lambda: name in self.s.vt.full_text(), name, sess=self.s)
        focus_by_filter(self.s, name)
        self.s.send(F4, wait=0.05)
        wait_for_text(self.s, expect)

    def keys(self, *keys: bytes) -> None:
        for k in keys:
            self.s.send(k, wait=0.03)

    def says(self, text: str) -> None:
        wait_for_text(self.s, text)

    def close(self) -> None:
        self.keys(F10)
        wait_for_gone(self.s, "^S ")
        clear_filter(self.s)

    def end(self) -> None:
        self.ended = True
        os.kill(self.s.pid, signal.SIGTERM)
        assert self.s.wait_exit(timeout=3) is not None

    def edit(self, name: str, *keys: bytes) -> bytes:
        self.open(name)
        self.keys(*keys, ctrl("s"))
        self.says("Saved")
        self.close()
        return read(f"{self.d}/{name}")


def read(p: str) -> bytes:
    with open(p, "rb") as f:
        return f.read()


def test_typing(tmp: str) -> None:
    with Ed(tmp) as e:
        e.file("a.py", "def f():\n    return 1\n")
        assert e.edit("a.py", DOWN, END, ENTER, b"x", b"\t", b"y") == b"def f():\n    return 1\n    x   y\n"
        assert e.edit("a.py", DOWN, DOWN, END, BS, BS, BS, BS, BS, BS, BS, BS, BS, BS) == b"def f():\n    return 1\n"
        e.file("Makefile", "all:\n\techo\n")
        assert e.edit("Makefile", DOWN, END, ENTER, b"ls", CEND, b"\t", b"q") == b"all:\n\techo\n\tls\n\tq"
        e.file("empty", "")
        assert e.edit("empty", "Привіт, світе".encode(), LEFT, BS, "а".encode()) == "Привіт, свіае".encode()
        e.file("w", "one two  three\nfour")
        assert e.edit("w", CRIGHT, b"A", CRIGHT, b"B", CRIGHT, CRIGHT, b"C", CLEFT, CLEFT, b"D", HOME, b"E", HOME, HOME, DEL) == b"one Atwo  BthreeD\nCfour"
        e.open("w")
        e.keys(b"one", b" ", b"two", CEND, BS, BS, BS, b"\x1a", b"\x1a")
        e.says("w")
        e.keys(b"\x19", b"\x1a", ctrl("s"))
        e.says("Saved")
        assert read(f"{e.d}/w") == b"one Atwo  BthreeD\nCfour"
        e.keys(b"\x1a")
        e.says("Nothing to undo")
        e.keys(b"\x19", b"\x19", b"\x19")
        e.says("Nothing to redo")
        e.keys(ctrl("s"))
        e.says("Saved")
        assert read(f"{e.d}/w") == b"one twoone Atwo  BthreeD\nCf"
        e.close()
    print("[PASS] ED1. typing, indentation, words, undo and redo")


def test_find(tmp: str) -> None:
    with Ed(tmp) as e:
        e.file("f.txt", "alpha\nBeta beta\ngamma\nЖук жук\nbeta end\n" + "x\n" * 200)
        e.open("f.txt")
        e.keys(ctrl("f"), b"beta", ENTER, b"1", F3, b"2", F3, b"3", F3)
        e.says("Not found")
        e.keys(ctrl("f"), ctrl("u"), "жук".encode(), ENTER, SF3)
        e.says("Passed the end")
        e.keys(b"4", ctrl("g"), b"6", ENTER, b"5", ctrl("g"), b"9999", ENTER, b"6", ctrl("s"))
        e.says("Saved")
        assert read(f"{e.d}/f.txt") == ("alpha\n1 2\ngamma\nЖук 4\n3 end\n5x\n" + "x\n" * 199 + "6").encode()
        e.close()
        e.file("r.txt", "cat cat Cat dog cat\ncat\n")
        e.open("r.txt")
        e.keys(ctrl("r"), b"cat", ENTER, b"bird", ENTER)
        e.says("Replace?")
        e.keys(b"y", b"n", b"a")
        e.says("Replaced: 3")
        e.keys(ctrl("s"))
        e.says("Saved")
        assert read(f"{e.d}/r.txt") == b"bird cat bird dog bird\nbird\n"
        e.keys(b"\x1a", b"\x1a", ctrl("s"))
        e.says("Saved")
        assert read(f"{e.d}/r.txt") == b"cat cat Cat dog cat\ncat\n"
        e.keys(CHOME, ctrl("r"), ctrl("u"), b"cat", ENTER, ctrl("u"), b"catcat", ENTER, ENTER, ENTER, ENTER, ENTER, ENTER)
        wait_for_gone(e.s, "Replace?")
        e.keys(ctrl("s"))
        e.says("Saved")
        assert read(f"{e.d}/r.txt") == b"catcat catcat catcat dog catcat\ncatcat\n"
        e.close()
    print("[PASS] ED2. finding, lines, replacing")


def test_clip(tmp: str) -> None:
    with Ed(tmp) as e:
        e.file("c1", "one\ntwo\nthree\n")
        assert e.edit("c1", SRIGHT, SRIGHT, ctrl("c"), DOWN, HOME, ctrl("v"), DOWN, ctrl("k"), ctrl("v"), ctrl("v")) == b"one\nontwo\nthree\nthree\n"
        e.file("c2", "    a\n")
        assert e.edit("c2", ctrl("v"), SDOWN, ctrl("x"), CEND, ctrl("v")) == b"three\n    a\n"
        assert e.edit("c2", ctrl("a"), b"z") == b"z"
        e.open("c2")
        pasted = b"def x():\r    if y:\r\t\tz\x13\x1a\x18\r" + "жук ".encode() * 3000
        e.s.send(END + ENTER + b"\x1b[200~" + pasted + b"\x1b[201~", wait=0.3)
        e.keys(b"!", ctrl("s"))
        e.says("Saved")
        assert read(f"{e.d}/c2") == b"z\ndef x():\n    if y:\n\t\tz\n" + "жук ".encode() * 3000 + b"!"
        e.keys(ctrl("f"))
        e.s.send(b"\x1b[200~if\r\x1b[201~", wait=0.1)
        e.keys(ENTER, b"IF", ctrl("s"))
        e.says("Saved")
        assert b"    IF y:" in read(f"{e.d}/c2")
        e.close()
        assert b"\x1b[?2004l" in e.s.raw[-20000:] if hasattr(e.s, "raw") else True
    print("[PASS] ED3. selecting, the clipboard, pasting")


def test_bytes(tmp: str) -> None:
    with Ed(tmp) as e:
        e.file("crlf.txt", "a\r\n  b\r\nc")
        assert e.edit("crlf.txt", END, b"1", DOWN, END, ENTER, b"2", CEND, b"3", UP, END, DEL, b"4") == b"a1\r\n  b\r\n  24c3"
        e.file("odd", b"\xff\xfe-\xd0-\xe2\x82\n\x01\x1b[31m\r-\x7f\xc2\x85\n")
        assert e.edit("odd", RIGHT, RIGHT, b"1", END, b"2", DOWN, END, b"3") == b"\xff\xfe1-\xd0-\xe2\x822\n\x01\x1b[31m\r-\x7f\xc2\x853\n"
        e.file("wide", "漢字e\u0301\u0308x🙂y\n")
        assert e.edit("wide", RIGHT, b"1", RIGHT, RIGHT, b"2", RIGHT, RIGHT, b"3", LEFT, BS, BS, BS) == "漢1字e\u0301\u03083y\n".encode()
        e.file("last", "no end")
        assert e.edit("last", b"_") == b"_no end"
    print("[PASS] ED4. other bytes than those typed stay as they were")


def test_file(tmp: str) -> None:
    with Ed(tmp) as e:
        p = e.file("x.sh", "echo\n", 0o751)
        os.setxattr(p, "user.note", b"kept")
        os.utime(p, (1, 1))
        ino = os.stat(p).st_ino
        assert e.edit("x.sh", b"#") == b"#echo\n"
        st = os.stat(p)
        assert st.st_mode & 0o7777 == 0o751 and os.getxattr(p, "user.note") == b"kept" and st.st_mtime > 1000 and st.st_ino != ino
        os.link(e.file("h1", "long enough\n"), f"{e.d}/h2")
        assert e.edit("h1", SEND, b"H") == b"H\n" == read(f"{e.d}/h2") and os.stat(f"{e.d}/h2").st_nlink == 2
        os.makedirs(f"{tmp}/other")
        os.symlink("../other/real", f"{e.d}/s1")
        os.symlink("s1", f"{e.d}/s2")
        with open(f"{tmp}/other/real", "w") as f:
            f.write("t")
        assert e.edit("s2", b"S") == b"St" and os.readlink(f"{e.d}/s2") == "s1" and os.readlink(f"{e.d}/s1") == "../other/real"
        assert not os.path.islink(f"{tmp}/other/real") and os.listdir(f"{tmp}/other") == ["real"]
        gone = e.file("gone", "was\n", 0o600)
        e.open("gone")
        os.unlink(gone)
        e.keys(b"is ", ctrl("s"))
        e.says("Saved")
        assert read(gone) == b"is was\n" and os.stat(gone).st_mode & 0o777 == 0o600
        e.close()
        assert not [n for n in os.listdir(e.d) if n.startswith(".")], os.listdir(e.d)
    print("[PASS] ED5. rights, attributes and links stay")


def test_disk(tmp: str) -> None:
    """faultlab: ftruncate fails once while the text goes into a file of two names"""
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools", "faultlab"))
    import flab
    flab.ensure_faultlab()
    d = f"{tmp}/d"
    os.mkdir(d)
    with open(f"{d}/f", "w") as f:
        f.write("old and long\n")
    os.link(f"{d}/f", f"{d}/g")
    s = flab.Session([flab.FAULTLAB, "-o", f"{tmp}/rep", "-r", "e:u:77:1:1:28:any", "--", BINARY, "--lang", "en", d, d], d, {"HOME": tmp, "EDITOR": ""})
    try:
        assert s.wait_for(lambda: s.on_screen(" g "), 5)
        s.send(DOWN, 0.05)
        s.send(F4, 0.1)
        assert s.wait_for(lambda: s.on_screen("^S "), 5)
        s.send(SEND + b"N" + ctrl("s"), 0.1)
        assert s.wait_for(lambda: s.on_screen("Your text is in: "), 5), s.vt.full_text()
        kept = [n for n in os.listdir(d) if n not in "fg"]
        assert len(kept) == 1 and read(f"{d}/{kept[0]}") == b"N\n"
        s.send(ctrl("s"), 0.1)
        assert s.wait_for(lambda: s.on_screen(" Saved"), 5), s.vt.full_text()
        assert sorted(os.listdir(d)) == ["f", "g"] and read(f"{d}/g") == b"N\n"
    finally:
        s.close()
    print("[PASS] ED6b. half a file: the whole text lies beside it until it is saved")


def test_trouble(tmp: str) -> None:
    with Ed(tmp) as e:
        p = e.file("both", "mine\n")
        e.open("both")
        e.keys(b"1")
        with open(p, "w") as f:
            f.write("theirs\n")
        e.keys(ctrl("s"))
        e.says("changed by another program")
        e.keys(ESC)
        wait_for_gone(e.s, "changed by another")
        assert read(p) == b"theirs\n"
        e.keys(F10)
        e.says("Save the changes?")
        e.keys(ENTER)
        e.says("changed by another program")
        e.keys(ENTER)
        wait_for_gone(e.s, "^S ")
        clear_filter(e.s)
        assert read(p) == b"1mine\n"
        if os.getuid():
            ro = e.file("ro", "old\n", 0o444)
            e.open("ro", "READ-ONLY")
            e.keys(b"x", ctrl("s"))
            e.says("Not saved: Permission denied")
            assert read(ro) == b"old\n"
            os.chmod(ro, 0o644)
            e.keys(ctrl("s"))
            e.says("Saved")
            e.close()
            assert read(ro) == b"xold\n"
            e.file("shut", "a long line\n")
            os.chmod(e.d, 0o555)
            try:
                assert e.edit("shut", SEND, b"S") == b"S\n"
            finally:
                os.chmod(e.d, 0o755)
    print("[PASS] ED6. other programs, no permission")


def test_close(tmp: str) -> None:
    with Ed(tmp) as e:
        p = e.file("q", "old\n")
        e.open("q")
        e.keys(b"1", ESC)
        e.says("Save the changes?")
        e.keys(ESC, b"2", F10, b"n")
        wait_for_gone(e.s, "^S ")
        clear_filter(e.s)
        assert read(p) == b"old\n"
        e.open("q")
        e.keys(b"3", SEND, ESC)
        assert "Save the changes?" not in e.s.vt.full_text()
        e.keys(ESC, "н".encode())                                       # Y of a Ukrainian keyboard
        wait_for_gone(e.s, "^S ")
        clear_filter(e.s)
        assert read(p) == b"3old\n"
        e.open("q")
        e.keys(b"4")
        e.end()
        assert read(p) == b"3old\n" and read(f"{e.d}/q.save") == b"43old\n" and os.stat(f"{e.d}/q.save").st_mode & 0o777 == 0o600
    with Ed(tmp) as e:
        e.open("q")
        e.end()
        assert sorted(os.listdir(e.d)) == ["q", "q.save"]
    print("[PASS] ED7. closing asks, an ended program keeps the text")


def test_which(tmp: str) -> None:
    own = f"{tmp}/own"
    with open(own, "w") as f:
        f.write('#!/bin/sh\necho own >> "$1"\n')
    os.chmod(own, 0o755)
    for rc, var, inside in (("", "", True), ("", own, False), ("editor = internal\n", own, True), ("editor = external\n", own, False)):
        with Ed(tmp, rc, EDITOR=var) as e:
            p = e.file("w", "x\n")
            if inside:
                assert e.edit("w", b"i") == b"ix\n", rc
            else:
                e.keys(b"\x12")
                focus_by_filter(e.s, "w")
                e.keys(F4)
                wait_until(lambda: read(p) == b"x\nown\n", "the other editor", sess=e.s)
                e.s.drain(0.3)
                clear_filter(e.s)
    with Ed(tmp) as e:
        e.file("bin", b"a\0b")
        e.open("bin", "not a text file")
        clear_filter(e.s)
        with open(e.file("huge", ""), "r+b") as f:
            f.truncate((256 << 20) + 1)
        e.open("huge", "Too large")
        clear_filter(e.s)
    print("[PASS] ED8. the editor that was chosen, files that are no text")


def test_view(tmp: str) -> None:
    with Ed(tmp, cols=60, rows=16) as e:
        e.file("long.c", "int a; /* " + "y" * 300 + " */ return 7;\nshort\n" + "".join(f"n{i}\n" for i in range(3000)))
        e.open("long.c")
        e.says("1:1")
        e.keys(END)
        e.says("return 7;")
        e.keys(HOME)
        e.says("int a;")
        e.keys(ctrl("g"), b"2500", ENTER)
        e.says("n2497")
        row = next(y for y in range(16) if "n2499" in e.s.vt.row_text(y))
        col = e.s.vt.row_text(row).index("n2499")
        e.s.send(f"\x1b[<0;{col + 3};{row + 1}M\x1b[<0;{col + 3};{row + 1}m".encode(), wait=0.1)
        e.says("2502:3")
        e.s.send(f"\x1b[<0;{col + 1};{row + 1}M\x1b[<32;{col + 3};{row + 2}M\x1b[<0;{col + 3};{row + 2}m".encode() + b"Z", wait=0.1)
        e.keys(ctrl("s"))
        e.says("Saved")
        lines = read(f"{e.d}/long.c").split(b"\n")
        assert lines[2500:2503] == [b"n2498", b"Z500", b"n2501"], lines[2500:2503]
        e.close()
        e.file("one", b"z" * 3_000_000)
        e.open("one")
        t = time.monotonic()
        e.keys(END, b"!", LEFT, BS, HOME, b"?", ctrl("s"))
        e.says("Saved")
        assert read(f"{e.d}/one") == b"?" + b"z" * 2_999_999 + b"!" and time.monotonic() - t < 8, time.monotonic() - t
        e.close()
    print("[PASS] ED9. long lines, many lines, the mouse, a small window")


TESTS = [test_typing, test_find, test_clip, test_bytes, test_file, test_disk, test_trouble, test_close, test_which, test_view]


def one(test) -> None:
    with tempfile.TemporaryDirectory(prefix="duop_ed_") as tmp:
        test(tmp)


def main() -> None:
    todo = [t for t in TESTS if len(sys.argv) < 2 or t.__name__ in sys.argv[1:]]
    ps = [multiprocessing.get_context("fork").Process(target=one, args=(t,)) for t in todo]
    for p in ps:
        p.start()
    for p in ps:
        p.join()
    assert not any(p.exitcode for p in ps), [t.__name__ for t, p in zip(todo, ps) if p.exitcode]
    print("ALL EDITOR TESTS PASSED.")


if __name__ == "__main__":
    main()
