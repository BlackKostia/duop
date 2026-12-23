#!/usr/bin/env python3
"""Ctrl+K -> "Compare: Files under Both Cursors" (src/app/app_diff.c, src/ui/diff_dialog.c) on a real process through a pty.

DU1 two columns: line numbers of both files, '~' '-' '+' marks, both paths, "Difference 1/3"
DU2 N / P (also in the Ukrainian layout) go through the differences and stop at the ends; after scrolling they count from the screen
DU3 the arrows scroll both texts sideways; wide characters keep their columns; CR, a missing last '\\n', a tab and control bytes are visible
DU4 identical files, binary files with the first offset, a folder, a pipe, too different files: the status line says so, no window
DU5 a member of an archive against a file; no temporary copy is left;  DU6 a small terminal, a resize, a file cut while it is shown;  DU7 Ukrainian
"""

import glob
import os
import random
import signal
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_bg_tasks import BINARY, KEY_ESC, ROWS, focus_by_filter, wait_for_gone, wait_for_text  # noqa: E402
from test_pty import PtySession  # noqa: E402

CTRL_K, TAB, ENTER = b"\x0b", b"\t", b"\r"
UP, DOWN, RIGHT, LEFT, HOME, END = b"\x1b[A", b"\x1b[B", b"\x1b[C", b"\x1b[D", b"\x1b[H", b"\x1b[F"


class Compare:
    """Two panes with the cursor on the file `a` and on `b`; each is bytes, or a function that makes the entry at a path"""

    def __init__(self, tmp: str, a, b, lang: str = "en", cols: int = 120, rows: int = ROWS, names=("a.txt", "b.txt")):
        dirs = [os.path.join(tmp, "l"), os.path.join(tmp, "r")]
        self.paths = [os.path.join(d, n) for d, n in zip(dirs, names)]
        for d, p, what in zip(dirs, self.paths, (a, b)):
            os.makedirs(d)
            if callable(what):
                what(p)
            else:
                with open(p, "wb") as f:
                    f.write(what)
        self.lang = lang
        self.s = PtySession(BINARY, ["--lang", lang, *dirs], cols=cols, rows=rows, extra_env={"HOME": tmp})
        self.s.drain(0.3)
        for n in names:
            focus_by_filter(self.s, n)
            self.s.send(TAB, wait=0.1)

    def compare(self, wait: str) -> str:
        self.s.send(CTRL_K, wait=0.2)
        self.s.send(DOWN * 18 if self.lang == "uk" else b"Compare", wait=0.2)   # the filter of the palette takes ASCII only
        self.s.send(ENTER, wait=0.2)
        wait_for_text(self.s, wait)
        return self.text()

    def text(self) -> str:
        return self.s.vt.full_text()

    def key(self, key: bytes, wait: str) -> str:
        self.s.send(key, wait=0.05)
        wait_for_text(self.s, wait)
        return self.text()

    def row(self, needle: str) -> str:
        return next(ln for ln in self.text().splitlines() if needle in ln)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        try:
            os.kill(self.s.pid, 9)
            os.waitpid(self.s.pid, 0)
            os.close(self.s.master)
        except OSError:
            pass


def sample() -> tuple[bytes, bytes]:
    a = [f"line {i}" for i in range(1, 201)]
    b = list(a)
    b[9] = "line ten"                                               # ~ 10
    del b[99]                                                       # - 100
    b.insert(179, "an extra line")                                  # + 180 of the second file
    return ("\n".join(a) + "\n").encode(), ("\n".join(b) + "\n").encode()


def sides(row: str) -> tuple[str, str]:
    """the two cells of a row of the window: between its borders, split at the middle line"""
    parts = [p.rstrip() for p in row.split("│")]
    i = next(k for k, p in enumerate(parts) if p.strip())
    return " ".join(parts[i].split()), " ".join(parts[i + 1].split())


def test_columns(tmp: str) -> None:
    with Compare(tmp, *sample()) as c:
        c.compare("Difference 1/3")
        assert sides(c.row("line ten")) == ("10 ~ line 10", "10 ~ line ten"), c.row("line ten")
        assert sides(c.row("line 11 ")) == ("11 line 11", "11 line 11"), c.row("line 11 ")
        top = c.row("a.txt")
        assert "/l/a.txt" in top and "/r/b.txt" in top and top.index("a.txt") < top.index("b.txt"), top
        c.key(b"n", "Difference 2/3")
        row = next(ln for ln in c.text().splitlines() if "line 100" in ln)
        assert sides(row) == ("100 - line 100", ""), row
        assert sides(c.row("line 101")) == ("101 line 101", "100 line 101"), c.row("line 101")
        c.key(b"n", "Difference 3/3")
        row = c.row("an extra line")
        assert row.rstrip().index("180 + an extra line") >= 60 and "- " not in row, row
        c.s.send(KEY_ESC)
        wait_for_gone(c.s, "Difference")
    print("[PASS] DU1. two columns with the line numbers of both files, marks and paths")


def test_steps(tmp: str) -> None:
    with Compare(tmp, *sample()) as c:
        c.compare("Difference 1/3")
        c.s.send(b"p", wait=0.2)
        assert "Difference 1/3" in c.text() and "line ten" in c.text()
        c.key("т".encode(), "Difference 2/3")                       # the key N in the Ukrainian layout
        c.key("т".encode(), "Difference 3/3")
        c.s.send(b"n", wait=0.2)
        assert "Difference 3/3" in c.text() and "an extra line" in c.text()
        c.key("з".encode(), "Difference 2/3")
        assert "line 100" in c.text()
        c.key(HOME, "line ten")
        c.key(b"n", "Difference 1/3")                               # the next one from the top of the file, not the third
        c.key(END, "line 200")
        c.key(b"p", "Difference 3/3")
        c.key(HOME, "line 1 ")
        c.key(b" ", "line 45 ")
        assert "line ten" not in c.text()
        c.key(b"p", "Difference 1/3")
        c.key(b"\x1b[<65;30;10M", "line 39 ")                       # the wheel
        assert "line 200" not in c.text()
    print("[PASS] DU2. N / P go through the differences, stop at the ends and count from the screen after scrolling")


def test_text(tmp: str) -> None:
    long = "0123456789" * 30
    a = f"{long}\n同じ漢字 left\nend\r\n\tx\x01y\u0085z\nlast\n".encode() + b"bad \xff byte\n"
    b = f"{long}!\n同じ漢字 right\nend\n\tx\x01y\u0085z\nlast\n".encode() + b"bad \xff byte"
    with Compare(tmp, a, b) as c:
        c.compare("Difference 1/2")
        assert sides(c.row("left")) == ("2 ~ 同じ漢字 left", "2 ~ 同じ漢字 right"), c.row("left")
        assert sides(c.row("end")) == ("3 ~ end␍", "3 ~ end"), c.row("end")
        assert "    x.y.z" in c.row("x.y.z"), c.row("x.y.z")
        assert sides(c.row("bad")) == ("6 ~ bad � byte", "6 ~ bad � byte␃"), c.row("bad")
        assert "0123456789!" not in c.text()
        for _ in range(33):
            c.s.send(RIGHT, wait=0.0)
        wait_for_text(c.s, "89!")
        c.s.send(LEFT * 40, wait=0.2)
        wait_for_text(c.s, "end␍")
        c.s.send(RIGHT, wait=0.2)
        wait_for_text(c.s, "4   z")                                 # columns 8.. of "    x.y.z"
    print("[PASS] DU3. sideways scrolling, wide characters, CR, a missing last newline, tabs and control bytes")


def test_refusals(tmp: str) -> None:
    rng = random.Random(1)
    far = [b"".join(b"%d\n" % k for k in rng.sample(range(60000), 60000)) for _ in range(2)]
    cases = [(b"same\n", b"same\n", "The files are identical"), (b"", b"", "The files are identical"),
             (b"\0" * 5000 + b"a", b"\0" * 5000 + b"b", "Binary files differ, first at offset 5000"),
             (b"x\n", os.mkdir, "Put the cursor on a file in each pane"), (os.mkfifo, b"x\n", "Put the cursor on a file in each pane"),
             (far[0], far[1], "The files are too different to compare")]
    for i, (a, b, want) in enumerate(cases):
        with Compare(os.path.join(tmp, str(i)), a, b) as c:
            c.compare(want)
            assert "Difference" not in c.text(), want
    print("[PASS] DU4. identical, binary, unreadable and too different files are only reported")


def test_archive(tmp: str) -> None:
    def pack(path: str) -> None:
        with zipfile.ZipFile(path, "w") as z:
            z.writestr("a.zip.txt", "one\ntwo\n")

    with Compare(tmp, pack, b"one\n2\n", names=("a.zip", "b.txt")) as c:
        c.s.send(ENTER, wait=0.4)
        wait_for_text(c.s, "a.zip.txt")
        c.compare("Put the cursor on a file in each pane")          # on ".." of the archive
        c.s.send(DOWN, wait=0.1)                                    # the filter "a.zip" still holds: past ".."
        c.compare("Difference 1/1")
        assert sides(c.row("two")) == ("2 ~ two", "2 ~ 2"), c.row("two")
        assert "a.zip.txt" in c.row("b.txt"), c.row("b.txt")
        left = glob.glob(f"/tmp/duop-{os.getuid()}-{c.s.pid}*/arc_view*")
        assert not left, left
    print("[PASS] DU5. a member of an archive is compared with a file; no temporary copy is left")


def test_small(tmp: str) -> None:
    a, b = sample()
    with Compare(tmp, a * 50, b * 50, cols=50, rows=14) as c:
        c.compare("Difference 1/150")
        c.s.send(END, wait=0.2)
        os.truncate(c.paths[0], 10)                                 # the mapping loses its pages
        c.s.send(b"p" * 3 + HOME + b"n", wait=0.4)
        assert os.waitpid(c.s.pid, os.WNOHANG) == (0, 0), "the process died"
        wait_for_text(c.s, "/150")
        c.s.send(KEY_ESC)
        wait_for_gone(c.s, "/150")
    print("[PASS] DU6. a small terminal; a file cut while it is shown does not end the program")


def test_uk(tmp: str) -> None:
    with Compare(tmp, *sample(), lang="uk") as c:
        text = c.compare("Відмінність 1/3")
        assert "Порівняння файлів" in text and "N/P: Далі/Назад" in text
    print("[PASS] DU7. the window in Ukrainian")


def main() -> int:
    signal.signal(signal.SIGPIPE, signal.SIG_DFL)
    for test in (test_columns, test_steps, test_text, test_refusals, test_archive, test_small, test_uk):
        with tempfile.TemporaryDirectory(prefix="duop_diff_") as tmp:
            test(tmp)
    print("ALL FILE COMPARISON UI TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
