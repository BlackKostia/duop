#!/usr/bin/env python3
"""The terminal panel (src/ui/term_pane.c) with a real shell: what Duop types into it, and what it must not.

TE1 after a half-typed command nothing is typed: "rm -r old " does not become "rm -r old cd '/folder'"; at an empty prompt the shell follows the pane
TE2 a program that runs, a loop of the shell and a line that goes on get nothing typed either, and the status line says so
TE3 a folder whose name holds control characters is never typed
TE4 after the end of the shell Enter or showing the panel again starts a new one, and no zombie is left
TE5 the keys of duoprc are text in the terminal and commands outside it
TE6 the shell learns the new size of the window, also of one that changed while the panel was away; CSI K, character sets and titles that end in ESC \\ are understood
TE7 a line holds as many characters as the window has columns, in every alphabet; Backspace, CSI K, a character that comes in parts
"""

import os
import tempfile

from fs_reliability_support import KEY_DOWN, KEY_ESC, wait_for_text
from test_bg_tasks import wait_until
from test_undo_ui import Duop, write

TERM, HOME, CTRL_C, CTRL_D = b"\x00", b"\x1b[H", b"\x03", b"\x04"
BUSY = "a command is running or half typed"


def screen(d: Duop) -> str:
    return d.s.vt.full_text()


def names(path: str) -> list[str]:
    return sorted(os.listdir(path))


def says(d: Duop, command: bytes, answer: str) -> None:
    d.s.send(command + b"\r", wait=0.1)
    wait_for_text(d.s, answer, timeout=5)


def up(d: Duop) -> None:
    """the panel on, with a shell that answers"""
    d.s.send(TERM, wait=0.2)
    says(d, b"echo up$((40+2))", "up42")
    d.s.drain(0.2)


def enter(d: Duop, name: str) -> None:
    d.seen(name)
    d.s.send(HOME + KEY_DOWN * (names(d.l).index(name) + 1), wait=0.1)
    d.s.send(b"\r", wait=0.3)
    wait_until(lambda: f"/{name}" in d.s.vt.row_text(1)[:60], f"the pane in {name}", sess=d.s)


def test_half_typed(tmp: str) -> None:
    with Duop(tmp) as d:
        write(f"{d.l}/sub/precious.txt")
        write(f"{d.l}/other/x")
        up(d)
        d.s.send(b"echo keep > made; /bin/rm -r old ", wait=0.2)
        d.s.send(TERM, wait=0.2)
        enter(d, "sub")
        d.s.send(TERM, wait=0.3)
        wait_for_text(d.s, BUSY)
        assert "cd '" not in screen(d), screen(d)
        d.s.send(CTRL_C, wait=0.2)
        assert names(d.l) == ["other", "sub"] and names(f"{d.l}/sub") == ["precious.txt"], names(d.l)
        d.s.send(TERM, wait=0.2)
        d.s.send(TERM, wait=0.3)                                       # the line is empty again
        says(d, b"echo in:$(pwd):", "/l/sub:")
        d.s.send(TERM, wait=0.1)
    print("[PASS] TE1. nothing is typed after a half-typed command, an empty prompt follows the pane")


def goto(d: Duop, where: str) -> None:
    """the pane there, with the panel away meanwhile"""
    d.s.send(TERM, wait=0.2)
    d.s.send(b"\x07", wait=0.2)
    d.s.send(b"\x15" + where.encode() + b"\r", wait=0.3)
    d.s.send(TERM, wait=0.3)


def test_programs(tmp: str) -> None:
    with Duop(tmp) as d:
        os.mkdir(f"{d.l}/sub")
        notes = f"{d.l}/notes"
        up(d)
        for start, line, stop, want in ((b'while read x; do echo "$x" >> notes; done\r', b"one\r", CTRL_D, "one\n"), (b"/bin/cat >> notes\r", b"two\r", CTRL_D, "one\ntwo\n"),
                                        (b"echo 'a\r", b"b' >> notes\r", b"", "one\ntwo\na\nb\n")):
            d.s.send(start, wait=0.4)
            goto(d, f"{d.l}/sub")
            wait_for_text(d.s, BUSY)
            d.s.send(line, wait=0.3)
            d.s.send(stop, wait=0.3)
            wait_until(lambda want=want: os.path.exists(notes) and open(notes).read() == want, "the program has its line and no other", 5, d.s)
            goto(d, d.l)
            says(d, b"echo here$((1+1)):$(pwd):", "/l:")
        d.s.send(TERM, wait=0.1)
    print("[PASS] TE2. a loop, a program and an open quote get no line of Duop")


def test_control_names(tmp: str) -> None:
    with Duop(tmp) as d:
        os.mkdir(f"{d.l}/a\x03touch pwned\r")                         # Ctrl+C and a command
        up(d)
        d.s.send(TERM, wait=0.2)
        d.s.send(b"\x12", wait=0.3)
        d.s.send(HOME + KEY_DOWN, wait=0.1)
        d.s.send(b"\r", wait=0.3)
        assert "pwned" in d.s.vt.row_text(1)[:60], d.s.vt.row_text(1)
        d.s.send(TERM, wait=0.3)
        says(d, b"echo at:$(pwd):", "/l:")
        d.s.send(TERM, wait=0.1)
        assert len(names(d.l)) == 1, names(d.l)
    print("[PASS] TE3. a name with control characters is not typed")


def zombies(pid: int) -> list[str]:
    out = []
    for p in filter(str.isdigit, os.listdir("/proc")):
        try:
            f = open(f"/proc/{p}/stat").read().rsplit(")", 1)[1].split()
        except OSError:
            continue
        if f[0] == "Z" and int(f[1]) == pid:
            out.append(p)
    return out


def test_exit(tmp: str) -> None:
    with Duop(tmp) as d:
        up(d)
        for how in (b"\r", TERM + TERM):
            d.s.send(b"exit\r", wait=0.2)
            wait_for_text(d.s, "The shell has ended", timeout=5)
            d.s.send(b"ls", wait=0.1)                                 # nobody is there to read it
            for k in (how,) if how == b"\r" else (TERM, TERM):
                d.s.send(k, wait=0.3)
            says(d, b"echo new$((50+%d))" % len(how), f"new{50 + len(how)}")
            wait_until(lambda: not zombies(d.s.pid), "no zombie", 3, d.s)
        d.s.send(TERM, wait=0.1)
    print("[PASS] TE4. a new shell after the end of the last one, with Enter or by showing the panel")


def test_own_keys(tmp: str) -> None:
    write(f"{tmp}/home/.config/duop/duoprc", "bind y copy\n")
    with Duop(tmp) as d:
        write(f"{d.l}/a")
        up(d)
        says(d, b"echo yy$((1+1))y", "yy2y")
        assert "Copy destination" not in screen(d), screen(d)
        d.s.send(TERM, wait=0.2)
        d.seen("a")
        d.s.send(HOME + KEY_DOWN + b"y", wait=0.1)
        wait_for_text(d.s, "Copy destination")
        d.s.send(KEY_ESC, wait=0.4)
    print("[PASS] TE5. own keys are text in the terminal")


def test_size_and_escapes(tmp: str) -> None:
    with Duop(tmp) as d:
        up(d)
        d.s.resize(80, 30)
        says(d, b"/usr/bin/stty size", "7 78")
        d.s.send(TERM, wait=0.2)
        d.s.resize(100, 30)
        d.s.send(TERM, wait=0.3)
        says(d, b"/usr/bin/stty size", "7 98")
        for command, line in ((rb"printf '123456\rab\033[K|\n'", "ab|"), (rb"printf '123456\r\033[2Kcd|\n'", "cd|"), (rb"printf 'abcd\b\b\033[1K\r|\n'", "|  d"),
                              (rb"printf '12\r\033[1;2K\033[?0Kx\n'", "x2"), (rb"printf '(\033(B)\n'", "()"),
                              (rb"printf '\033]0;title\033\\shown\n'", "shown"), (rb"printf '\033]0;t\033[1mbold\n'", "bold"), (rb"printf '\033P1q\033\\dcs\n'", "dcs")):
            d.s.send(command + b"\r", wait=0.1)
            wait_until(lambda want=line: any(r.strip("│ ") == want for r in screen(d).splitlines()), f"{line!r} after {command!r}", sess=d.s)
        d.s.send(TERM, wait=0.1)
    print("[PASS] TE6. the size of the window and the sequences of the line editors reach the panel")



def test_alphabets(tmp: str) -> None:
    def shows(line: str, command: str) -> None:
        d.s.send(command.encode() + b"\r", wait=0.1)
        wait_until(lambda: any(r.strip("│ ") == line for r in screen(d).splitlines()), f"{line!r} after {command!r}", sess=d.s)

    with Duop(tmp) as d:
        up(d)
        long = "абвгґ" * 23                                             # 115 of the 118 columns
        shows(long, f"x={long}; clear; echo $x")
        shows("їжак|", r"printf 'їжакю\b|\n'")
        shows("їж|", r"printf 'їжак\b\b\033[K|\n'")
        shows("ї       ж", r"printf 'ї\tж\n'")
        shows("жé", r"printf '\320'; /bin/sleep 0.3; printf '\266é\n'")
        shows("\ufffd|\ufffdz", r"printf '\320|\377z\n'")
        d.s.send("echo ї".encode(), wait=0.2)
        row = next(i for i in range(35) if d.s.vt.row_text(i).rstrip("│ ").endswith("echo ї"))
        col = d.s.vt.row_text(row).index("echo ї") + 6
        assert d.s.vt.bg[row][col] != d.s.vt.bg[row][col + 1] and d.s.vt.bg[row][col - 1] == d.s.vt.bg[row][col + 1], "the cursor after the letter"
        d.s.send(CTRL_C + TERM, wait=0.1)
    print("[PASS] TE7. Cyrillic letters take the room they have on the screen")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="duop_te_") as tmp:
        for i, test in enumerate((test_half_typed, test_programs, test_control_names, test_exit, test_own_keys, test_size_and_escapes, test_alphabets), 1):
            test(f"{tmp}/te{i}")
    print("SUCCESS: the terminal panel types only at an empty prompt")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
