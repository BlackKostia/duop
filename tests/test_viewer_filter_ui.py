#!/usr/bin/env python3
"""The line filter and the levels of the F3 viewer (src/ui/viewer_filter.c) on a real process through a pty.

VL1 '/' shows only the lines that match while it is typed, with their own numbers and the count; '!' the others; Enter keeps, Esc drops it
VL2 what is no expression is plain text; capitals matter once there are some; Cyrillic; no such lines
VL3 L: warnings and errors, errors, all; a stack trace goes with its line; together with an expression
VL4 leaving the filter shows the whole text around the line that was on top; Hex and back keeps it
VL5 a followed file: new lines that match appear by themselves, an unfinished one is judged again, a cut file starts anew
VL6 150 MB: keys are answered while it is read, the count is right; at rest the process does not wake up
VL7 the Ukrainian layout and texts, a narrow window
VL9 a window too narrow for the expression: it is not drawn, and the viewer goes on
VL8 the colour of a line is that of its level; app.log.1 is a log too
"""

import os
import re
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_bg_tasks import BINARY, KEY_ESC, ROWS, focus_by_filter, wait_for_gone, wait_for_text, wait_until  # noqa: E402
from test_pty import PtySession  # noqa: E402

F3, UP, DOWN, HOME, END, PGDN = b"\x1bOR", b"\x1b[A", b"\x1b[B", b"\x1b[H", b"\x1b[F", b"\x1b[6~"
BACK = b"\x7f"


class View:
    def __init__(self, tmp: str, text: str | bytes, name: str = "app.log", lang: str = "en", cols: int = 120):
        self.dir = os.path.join(tmp, "l")
        os.makedirs(self.dir)
        os.makedirs(os.path.join(tmp, "r"))
        self.log = os.path.join(self.dir, name)
        with open(self.log, "wb") as f:
            f.write(text.encode() if isinstance(text, str) else text)
        self.s = PtySession(BINARY, ["--lang", lang, self.dir, os.path.join(tmp, "r")], cols=cols, rows=ROWS, extra_env={"HOME": tmp})
        self.s.drain(0.3)
        focus_by_filter(self.s, name)
        self.s.send(F3, wait=0.3)

    def rows(self) -> list[tuple[int, str]]:
        """(number, text) of the lines on the screen"""
        out = []
        for r in range(3, ROWS - 4):
            m = re.match(r"\s*\S?\s*(\d+)\s{2,}(.*)$", self.s.vt.row_text(r)[2:])
            if m:
                out.append((int(m[1]), m[2].rstrip(" │█░─┤")))
        return out

    def numbers(self) -> list[int]:
        return [n for n, _ in self.rows()]

    def keys(self, *keys: bytes) -> None:
        for k in keys:
            self.s.send(k, wait=0.05)
        self.s.drain(0.15)

    def wait_numbers(self, want: list[int]) -> None:
        try:
            wait_until(lambda: self.numbers() == want, "", sess=self.s)
        except AssertionError as e:
            raise AssertionError(f"want {want}, got {self.numbers()}\n{self.s.vt.full_text()}") from e

    def __enter__(self):
        return self

    def __exit__(self, *_):
        try:
            os.kill(self.s.pid, 9)
            os.waitpid(self.s.pid, 0)
            os.close(self.s.master)
        except OSError:
            pass


def sample(n: int = 200) -> str:
    return "".join(f"10:00:{i % 60:02} host app[{i}]: request {i} took {i * 7 % 100} ms\n" for i in range(1, n + 1))


def test_typing(tmp: str) -> None:
    with View(tmp, sample()) as v:
        assert v.numbers()[:3] == [1, 2, 3]
        v.keys(b"/", b"r", b"equest 1", b"2")
        v.wait_numbers([12, *range(120, 130)])
        wait_for_text(v.s, "Filter: request 12_")
        assert "11" in v.s.vt.row_text(ROWS - 3), v.s.vt.row_text(ROWS - 3)
        v.keys(BACK, BACK, b"[37]$|q", BACK, BACK, b"| 1\\d5 took")
        wait_for_text(v.s, "[37]$| 1\\d5 took")
        v.wait_numbers([105, 115, 125, 135, 145, 155, 165, 175, 185, 195])
        v.keys(b"\r")
        wait_for_gone(v.s, "took_")
        v.keys(b"q", F3)                                              # q is a key again: it closes
        assert v.numbers()[:3] == [1, 2, 3] and "Filter:" not in v.s.vt.full_text()
        v.keys(b"/", b"!request (.|..)( |$)", b"\r")
        v.wait_numbers(list(range(100, 100 + len(v.numbers()))))
        v.keys(KEY_ESC)
        time.sleep(0.1)
        v.keys(b"")
        assert "/: Filter" in v.s.vt.full_text() and v.numbers()[0] == 100, v.s.vt.full_text()
    print("[PASS] VL1. lines are chosen while the expression is typed, '!' the others; Enter keeps it, Esc shows all")


def test_plain(tmp: str) -> None:
    text = "alpha (x\nBeta\nbeta\nПомилка один\nпомилка два\n[error] x\nplain\r\n"
    with View(tmp, text) as v:
        v.keys(b"/", b"(x")
        v.wait_numbers([1])
        wait_for_text(v.s, "(plain text)")
        for typed, want in (("beta", [2, 3]), ("Beta", [2]), ("помилка", [4, 5]), ("Помилка", [4]), ("plain$", [7]), ("\\[error\\]", [6]), ("!e|и", [1, 7]), ("!", list(range(1, 8)))):
            v.keys(b"\x15", typed.encode())
            v.wait_numbers(want)
        v.keys(b"\x15", b"zzz")
        wait_for_text(v.s, "No such lines")
        v.keys(DOWN, UP, END, HOME, PGDN, b"\r", DOWN, KEY_ESC)
        wait_for_text(v.s, "alpha (x")
    print("[PASS] VL2. plain text when it is no expression, capitals, Cyrillic, CR at the end, nothing found")


LEVELS = """10:01 INFO start
10:02 WARN low space
10:03 ERROR it broke
  at Main.java:5
\tat Other.java:7
10:04 INFO no error here
10:05 DEBUG x
plain words
10:06 ERROR again
"""


def test_levels(tmp: str) -> None:
    with View(tmp, LEVELS) as v:
        v.keys(b"l")
        v.wait_numbers([2, 3, 4, 5, 9])
        wait_for_text(v.s, "Warnings and errors")
        v.keys(b"L")
        v.wait_numbers([3, 4, 5, 9])
        v.keys(b"/", b"java|again", b"\r")
        v.wait_numbers([4, 5, 9])
        v.keys(b"l")
        v.wait_numbers([4, 5, 9])
        v.keys(KEY_ESC)
        time.sleep(0.1)
        v.keys(b"")
        assert v.numbers()[0] == 4
    print("[PASS] VL3. L goes through warnings, errors and all; a stack trace stays with its line; an expression on top of it")


def test_place(tmp: str) -> None:
    with View(tmp, sample(5000)) as v:
        v.keys(b"/", b" 4000 took", b"\r")
        v.wait_numbers([4000])
        v.keys(KEY_ESC)
        time.sleep(0.1)
        v.wait_numbers(list(range(4000, 4000 + len(v.numbers()))))
        v.keys(b"/", b"00 took", b"\r")
        wait_until(lambda: 4000 in v.numbers() and v.numbers()[-1] == 5000, "the place is kept", sess=v.s)
        v.keys(HOME, DOWN)
        assert v.numbers()[:2] == [200, 300], v.numbers()
        v.keys(b"h")
        wait_for_text(v.s, "200]: request 20")
        v.keys(b"h")
        wait_until(lambda: v.numbers()[:2] == [100, 200], "the filter is back", sess=v.s)
        v.keys(END, KEY_ESC)
        time.sleep(0.1)
        v.keys(b"")
        n = v.numbers()
        assert len(n) > 5 and n == list(range(n[0], n[0] + len(n))) and n[0] % 100 == 0, n
        os.kill(v.s.pid, 0)
    print("[PASS] VL4. the whole text comes back around the line that was on top; Hex and back")


def test_follow(tmp: str) -> None:
    def append(v: View, text: str) -> None:
        with open(v.log, "a") as f:
            f.write(text)
    with View(tmp, sample(100)) as v:
        v.keys(b"/", b"error", b"\r")
        wait_for_text(v.s, "No such lines")
        v.keys(b"f")
        wait_for_text(v.s, "[FOLLOW]")
        append(v, "fine\nerror one\nfine\n")
        v.wait_numbers([102])
        append(v, "an err")
        v.s.drain(0.3)
        assert v.numbers() == [102]
        append(v, "or two\nerr")
        v.wait_numbers([102, 104])
        append(v, "or three")
        v.wait_numbers([102, 104, 105])
        append(v, " and more\n" + "error x\n" * 100)
        wait_until(lambda: v.numbers()[-1:] == [205], "the newest is shown", sess=v.s)
        assert ("error three and more" not in v.s.vt.full_text())
        v.keys(UP)
        wait_for_text(v.s, "[PAUSED]")
        with open(v.log, "w") as f:
            f.write("fine\nerror anew\n")
        v.wait_numbers([2])
    print("[PASS] VL5. following shows new lines that match, an unfinished line is judged again, a cut file starts anew")


def test_big(tmp: str) -> None:
    block = (sample(1000) * 40).encode()
    n = 150_000_000 // len(block)
    with View(tmp, block * n + b"the needle\n", cols=120) as v:
        lines = 40_000 * n
        t0 = time.monotonic()
        v.s.send(b"/needle", wait=0.02)
        wait_for_text(v.s, "needle_", timeout=1)
        first = time.monotonic() - t0
        assert first < 0.6, first
        wait_until(lambda: v.numbers() == [lines + 1], "the last line is found", timeout=20, sess=v.s)
        took = time.monotonic() - t0
        v.s.send(b"\x15request 7 took", wait=0.02)
        wait_for_text(v.s, f"{40 * n}", timeout=20)
        wait_until(lambda: "%" not in v.s.vt.row_text(ROWS - 3), "read to the end", timeout=20, sess=v.s)

        def switches() -> int:
            with open(f"/proc/{v.s.pid}/status") as f:
                return sum(int(ln.split()[1]) for ln in f if "ctxt_switches" in ln)
        v.s.drain(0.3)
        was = switches()
        time.sleep(0.6)
        assert switches() - was <= 2, "a finished filter does not wake the program"
    print(f"[PASS] VL6. {len(block) * n >> 20} MiB: typed text is on the screen in {first * 1000:.0f} ms, all read in {took:.1f} s; quiet afterwards")


def test_ukrainian(tmp: str) -> None:
    with View(os.path.join(tmp, "u"), LEVELS, lang="uk") as v:
        v.keys("д".encode())                                           # the L key
        v.wait_numbers([2, 3, 4, 5, 9])
        wait_for_text(v.s, "Попередження й помилки")
    with View(os.path.join(tmp, "n"), "довгий рядок\n" * 5, lang="uk", cols=60) as v:
        v.keys(b"/", ("дуже довгий вираз " * 5 + "кінець").encode())
        wait_for_text(v.s, "кінець_")
        v.keys(BACK * 3)
        wait_for_text(v.s, "кін_")
        v.keys(("я" * 250).encode())
        wait_for_text(v.s, "яяя_")
        assert os.waitpid(v.s.pid, os.WNOHANG) == (0, 0)
    print("[PASS] VL7. Ukrainian keys and texts; a long expression in a narrow window shows its end")


def test_colour(tmp: str) -> None:
    for i, name in enumerate(("app.log", "app.log.1", "syslog-20261224", "notes.txt")):
        with View(os.path.join(tmp, str(i)), "10:01 calm words\n10:02 ERROR some words\n", name=name) as v:
            fg = [colour_at(v, "calm"), colour_at(v, "some")]
            assert (fg[0] != fg[1]) == (name != "notes.txt"), (name, fg)
    print("[PASS] VL8. a line has the colour of its level, in app.log.1 and syslog-20261224 too, not in notes.txt")


def colour_at(v: View, word: str) -> tuple[int, int, int]:
    pos = v.s.vt.find_text(word)
    assert pos, word
    return v.s.vt.fg[pos[1]][pos[0]]



def test_narrow(tmp: str) -> None:
    with View(tmp, LEVELS) as v:
        v.keys(b"/", b"o")
        for cols in (40, 24, 22, 20, 16, 12, 8, 120):
            v.s.resize(cols, ROWS)
            v.keys(b"o", BACK)
            assert os.waitpid(v.s.pid, os.WNOHANG) == (0, 0), f"ended at {cols} columns"
        wait_for_text(v.s, "o_")
    print("[PASS] VL9. the expression in a window of 8 to 40 columns")


TESTS = [test_typing, test_plain, test_levels, test_place, test_follow, test_big, test_ukrainian, test_colour, test_narrow]


def main() -> None:
    import multiprocessing as mp
    names = sys.argv[1:]
    todo = [t for t in TESTS if not names or t.__name__ in names]

    def one(test) -> None:
        with tempfile.TemporaryDirectory(prefix="duop_vl_") as d:
            test(d)
    ps = [mp.get_context("fork").Process(target=one, args=(t,)) for t in todo]
    for p in ps:
        p.start()
    for p in ps:
        p.join()
    assert not any(p.exitcode for p in ps), [t.__name__ for t, p in zip(todo, ps) if p.exitcode]
    print("ALL VIEWER FILTER TESTS PASSED.")


if __name__ == "__main__":
    main()
