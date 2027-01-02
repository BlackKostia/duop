#!/usr/bin/env python3
"""W in the F3 viewer: lines longer than the window go on in the next row (src/ui/viewer_wrap.c), on a real process through a pty.

WR1 every word of a long line is on the screen, rows break between words, one number for a line; W again shows one row for a line
WR2 up and down by rows, End and Home; the way up stops at the same rows as the way down
WR3 a word longer than the window, Cyrillic, wide letters, tabs, CRLF, empty lines: nothing is lost
WR4 the choice stays for the next file; wrap_lines = on in duoprc; the Ukrainian layout and texts
WR5 with a filter: the rows of the chosen lines, all of a line can be reached; a followed file stays at its end
WR6 the colours go on: a string and the level of a log line in the second row
WR7 30 MB in one line: keys are answered at once
WR8 Hex and back, a small window, an empty file
"""

import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_bg_tasks import KEY_ESC, ROWS, wait_for_text, wait_until  # noqa: E402
from test_viewer_filter_ui import DOWN, END, F3, HOME, PGDN, UP, View  # noqa: E402

PGUP = b"\x1b[5~"


def shown(v: View) -> list[tuple[str, str]]:
    """(number or "", text) of the rows of the viewer; the number column is 6 wide"""
    out = []
    for r in range(3, ROWS - 4):
        row = v.s.vt.row_text(r)[4:]
        out.append((row[:6].strip(), row[7:].rstrip(" │█░─┤")))
    while out and out[-1] == ("", ""):
        out.pop()
    return out


def texts(v: View) -> list[str]:
    return [t for _, t in shown(v)]


def words(first: int, n: int) -> str:
    return " ".join(f"w{i:04}" for i in range(first, first + n))


def test_rows(tmp: str) -> None:
    with View(tmp, f"short\n{words(0, 60)}\nend\n", "a.txt") as v:
        assert [n for n, _ in shown(v)] == ["1", "2", "3"], shown(v)
        assert "w0059" not in v.s.vt.full_text()
        v.keys(b"w")
        got = shown(v)
        assert [n for n, _ in got] == ["1", "2", "", "", "", "3"][:len(got)] and got[-1] == ("3", "end"), got
        assert " ".join(t for _, t in got[1:-1]) == words(0, 60), got
        v.keys(b"\x1b[C")                                             # nothing to the right of a wrapped line
        assert shown(v) == got
        v.keys(b"W")
        assert [n for n, _ in shown(v)] == ["1", "2", "3"], shown(v)
    print("[PASS] WR1. a long line goes on between words, with one number")


def test_scroll(tmp: str) -> None:
    text = "".join(f"{words(i * 100, 10 + i * 7 % 60)}\n" for i in range(40))
    with View(tmp, text, "a.txt") as v:
        v.keys(b"w")
        down = [texts(v)[0]]
        for _ in range(30):
            v.s.send(DOWN, wait=0.02)
            v.s.drain(0.05)
            down.append(texts(v)[0])
        assert " ".join(down) == " ".join(text.split())[: len(" ".join(down))], down
        for want in reversed(down[:-1]):
            v.s.send(UP, wait=0.02)
            v.s.drain(0.05)
            assert texts(v)[0] == want, (texts(v)[0], want)
        v.keys(END)
        rows = shown(v)
        assert " ".join(texts(v)).endswith(text.split()[-1]) and len(rows) >= ROWS - 9, rows
        v.keys(PGUP, PGDN)
        assert shown(v) == rows, shown(v)
        v.keys(HOME)
        assert texts(v)[0] == down[0]
    print("[PASS] WR2. rows up and down, End and Home")


def test_letters(tmp: str) -> None:
    lines = ["Ж" * 250, "漢" * 130, "", "\tif (x)\t" + "y" * 150, "    " + "z" * 120, words(0, 30)]
    with View(tmp, "\r\n".join(lines) + "\r\n", "a.txt") as v:
        v.keys(b"w")
        got, out = shown(v), []
        for n, t in got:
            if n:
                out.append(t)
            else:
                out[-1] += t if len(out) < 6 else " " + t
        flat = [s.replace(" ", "") for s in out]
        want = [s.replace(" ", "").replace("\t", "") for s in lines]
        assert flat[0] == want[0] and flat[2:] == want[2:], flat
        assert flat[1].count("漢") == 130, flat[1]
        assert got[-1][1].endswith("w0029")
    print("[PASS] WR3. long words, Cyrillic, wide letters, tabs, CRLF, empty lines")


def test_choice(tmp: str) -> None:
    long = f"{words(0, 40)}\n"
    with View(os.path.join(tmp, "1"), long, "a.txt") as v:
        v.keys(b"w", b"q")
        v.s.send(F3, wait=0.3)
        assert "w0039" in v.s.vt.full_text()
    home = os.path.join(tmp, "2")
    os.makedirs(os.path.join(home, ".config/duop"))
    with open(os.path.join(home, ".config/duop/duoprc"), "w") as f:
        f.write("wrap_lines = on\n")
    with View(home, long, "a.txt", lang="uk") as v:
        wait_for_text(v.s, "w0039")
        assert "W: Перенос" in v.s.vt.full_text(), v.s.vt.full_text()
        v.keys("ц".encode())
        assert "w0039" not in v.s.vt.full_text()
    print("[PASS] WR4. the choice stays; wrap_lines in duoprc; the Ukrainian layout")


def test_filter_follow(tmp: str) -> None:
    text = "".join(f"{'pick' if i % 3 == 0 else 'drop'}{i} {words(i * 1000, 400 if i == 30 else 30)} tail{i}\n" for i in range(60))
    with View(os.path.join(tmp, "1"), text, "a.log") as v:
        v.keys(b"w", b"/", b"pick", b"\r")
        wait_until(lambda: shown(v)[0][0] == "1" and "drop" not in " ".join(texts(v)), "filter", sess=v.s)
        seen = set()
        for _ in range(12):
            seen |= set(" ".join(texts(v)).split())
            v.keys(PGDN)
        want = {w for ln in text.splitlines() if ln.startswith("pick") for w in ln.split()}
        assert want <= seen, sorted(want - seen)[:5]
        v.keys(END)
        rows = shown(v)
        assert rows[-1][1].endswith("tail57") and len(rows) >= ROWS - 9, rows
        v.keys(PGUP, PGDN)
        assert shown(v) == rows
        v.keys(b"w")
        assert shown(v)[-1][0] == "58", shown(v)
        v.keys(b"w", HOME, DOWN, KEY_ESC)
        time.sleep(0.1)
        v.keys(b"")
        assert shown(v)[0][1] and "drop1" in " ".join(texts(v)), shown(v)
    with View(os.path.join(tmp, "2"), text, "a.log") as v:
        v.keys(b"f")
        wait_for_text(v.s, "drop59")
        v.keys(b"w")
        assert texts(v)[-1].endswith("tail59"), shown(v)
        with open(v.log, "a") as f:
            f.write(words(0, 50) + " newest\n")
        wait_for_text(v.s, "newest")
    print("[PASS] WR5. a filter and a followed file with wrapped lines")


def test_colours(tmp: str) -> None:
    def colour(v: View, word: str) -> object:
        r, row = next((r, v.s.vt.row_text(r)) for r in range(ROWS) if word in v.s.vt.row_text(r))
        return v.s.vt.fg[r][row.index(word)]
    with View(os.path.join(tmp, "1"), f'x = "{words(0, 30)}" + beta\n', "a.py") as v:
        v.keys(b"w")
        assert colour(v, "w0029") == colour(v, "w0001") != colour(v, "beta")
    with View(os.path.join(tmp, "2"), f"10:00 ERROR {words(0, 30)}\n10:01 plain\n", "a.log") as v:
        v.keys(b"w")
        assert colour(v, "w0029") == colour(v, "w0001") != colour(v, "plain")
    print("[PASS] WR6. colours go on in the next row")


def test_endless(tmp: str) -> None:
    with View(tmp, '{"a":1},' * (30 << 17), "a.json") as v:
        v.keys(b"w")
        begun = time.monotonic()
        v.keys(*[PGDN] * 5, *[PGUP] * 2, END, *[PGUP] * 3, HOME)
        took = time.monotonic() - begun
        assert len(shown(v)) >= ROWS - 9 and shown(v)[0][0] == "1" and took < 6, (took, shown(v)[:2])
    print(f"[PASS] WR7. one line of 30 MB ({took:.1f} s for 11 keys)")


def test_edges(tmp: str) -> None:
    for i, (text, cols) in enumerate(((words(0, 300) + "\n", 120), (words(0, 300), 16), ("", 80), ("\n\n", 80), ("Ж漢" * 200, 14))):
        with View(os.path.join(tmp, str(i)), text, "a.txt", cols=cols) as v:
            v.keys(b"w", DOWN, DOWN, b"h", b"h", END, PGUP, b"w", END, b"w", b"/", b"w", b"\r", END, UP, KEY_ESC)
            time.sleep(0.1)
            v.keys(b"q")
            assert os.waitpid(v.s.pid, os.WNOHANG) == (0, 0), (i, "Duop ended")
    print("[PASS] WR8. Hex and back, small windows, empty files")


def main() -> None:
    for t in (test_rows, test_scroll, test_letters, test_choice, test_filter_follow, test_colours, test_endless, test_edges):
        with tempfile.TemporaryDirectory() as tmp:
            t(tmp)


if __name__ == "__main__":
    main()
