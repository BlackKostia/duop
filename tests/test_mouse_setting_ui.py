#!/usr/bin/env python3
"""mouse = on | off in duoprc (src/app/app_start.c, term_mouse in src/core/syscall.c), in the real interface.

MS1 without the setting and with mouse = on the terminal is asked for the mouse, a click works, and the end takes the request back
MS2 mouse = off: never asked, not at the start and not after another program had the terminal; what an earlier program left on is turned off
MS3 another value is reported by --check-config and the mouse stays on
"""

import os
import re
import subprocess
import tempfile

from fs_reliability_support import BINARY
from test_keys_ui import Term
from test_list_changes_ui import keys
from test_undo_ui import write

MODES = ("1000", "1002", "1003", "1006")
SHELL, F10 = b"\x0f", b"\x1b[21~"


def asked(d: Term) -> dict[str, str]:
    """the last word about each mode of the mouse: h or l"""
    last = {}
    for mode, what in re.findall(r"\x1b\[\?(\d+)([hl])", d.s.vt.raw_stream):
        last[mode] = what
    return {m: last.get(m, "") for m in MODES}


def all_are(what: str) -> dict[str, str]:
    return dict.fromkeys(MODES, what)


def test_on(tmp: str) -> None:
    for rc in ("", "mouse = on\n"):
        with Term(tmp, rc=rc) as d:
            write(f"{d.l}/a.txt")
            d.seen("a.txt")
            assert asked(d) == all_are("h"), asked(d)
            x, y = d.s.vt.find_text(" Help ")
            d.s.send_mouse(0, x + 2, y)
            d.shows("KEYBOARD NAVIGATION")
            keys(d, b"\x1b")
            d.gone("KEYBOARD NAVIGATION")
        assert asked(d) == all_are("l"), asked(d)
    print("[PASS] MS1. the mouse is on unless the setting says otherwise, and off again at the end")


def test_off(tmp: str) -> None:
    with Term(tmp, rc="mouse = off\n") as d:
        write(f"{d.l}/a.txt")
        d.seen("a.txt")
        assert asked(d) == all_are("l"), asked(d)
        keys(d, SHELL)
        d.s.send(b"echo in$((40+2)); exit\r", wait=0.3)
        d.seen("a.txt")
        assert "in42" in d.s.vt.raw_stream, d.s.vt.full_text()
        assert not re.search(r"\x1b\[\?100[0236]h", d.s.vt.raw_stream), "asked for the mouse"
    print("[PASS] MS2. mouse = off: the terminal is never asked for the mouse, also after a program")


def test_wrong(tmp: str) -> None:
    rc = write(f"{tmp}/rc", "theme = tokyo\nmouse = maybe\n")
    res = subprocess.run([BINARY, "--check-config"], env={**os.environ, "DUOP_CONFIG": rc, "LANG": "C.UTF-8"}, capture_output=True, text=True)
    assert res.returncode == 1 and "2" in res.stdout and "maybe" in res.stdout, res
    with Term(tmp, rc="mouse = maybe\n") as d:
        assert asked(d) == all_are("h"), asked(d)
    print("[PASS] MS3. a wrong value is reported and changes nothing")


if __name__ == "__main__":
    for test in (test_on, test_off, test_wrong):
        with tempfile.TemporaryDirectory() as t:
            test(t)
