#!/usr/bin/env python3
"""Names with characters that take no column of the terminal, or that terminals count differently (src/core/utf8.c, src/tui/screen.c).

WD1 a row with such a name has its size and date in the same columns as the others, whatever the terminal takes the character for
WD2 and nothing of it, or of what was there before, stays on the screen when the folder changes
WD3 a name of broken UTF-8 as well
"""

import os
import tempfile
import unicodedata

from test_undo_ui import Duop, write

OLD = 10**9
# the ends of "S", the sign, "?" and bytes that are no UTF-8: pieces of an .exe file that a shell took for names
MARKS = {"hebrew point": "\u05bf", "cyrillic thousands": "\u0483", "arabic": "\u064b", "syriac": "\u0730", "thai": "\u0e31", "enclosing": "\u20dd",
         "jamo vowel": "\u1161", "accent": "\u0301"}
UNSURE = {"check": "\u2705", "flash": "\u26a1", "tools": "\U0001f6e0", "soft hyphen": "\u00ad", "private": "\ue0b0", "emoji": "\U0001f600"}


def natural(ch: str) -> int:
    if unicodedata.category(ch) in ("Mn", "Me", "Cf") and ch != "\u00ad" or "\u1160" <= ch <= "\u11ff":
        return 0
    return 2 if unicodedata.east_asian_width(ch) in "WF" else 1


def rows(d: Duop) -> list[str]:
    """by columns: the second half of a wide character is a space"""
    return ["".join(c or " " for c in d.s.vt.grid[y][:60]) for y in range(4, 31)]


def check(tmp: str, own, label: str) -> None:
    with Duop(tmp) as d:
        d.s.vt.columns = own
        where = f"{d.l}/names"
        os.makedirs(where)
        names = [b"S" + c.encode() + b"?\xff\xfe\xfd" for c in (MARKS | UNSURE).values()] + [b"PEd\x86", b"plain"]
        for n in names:
            with open(os.path.join(where.encode(), n), "w"):
                pass
            os.utime(os.path.join(where.encode(), n), (OLD, OLD))
        write(f"{d.l}/other/o1")
        d.seen("names")
        before = rows(d)
        d.s.send(b"\x1b[H" + b"\x1b[B\r", wait=0.4)
        listed = [r for r in rows(d) if "2001-09-09" in r]
        assert len(listed) == len(names), (label, len(listed), listed)
        assert len({r.index("2001-09-09") for r in listed}) == 1 and len({r.index("0 B") for r in listed}) == 1, label + "\n" + "\n".join(listed)
        assert len({r[r.index("2001"):] for r in listed}) == 1, label + "\n" + "\n".join(listed)
        d.s.send(b"\x7f", wait=0.4)
        assert rows(d)[2:] == before[2:], label + "\n" + "\n".join(rows(d))


def main() -> int:
    unsure = set(UNSURE.values()) | {"\u0301"}
    with tempfile.TemporaryDirectory(prefix="duop_wd_") as tmp:
        check(f"{tmp}/1", natural, "as Unicode says")
        check(f"{tmp}/2", lambda c: 1 if c in unsure else natural(c), "one column")
        check(f"{tmp}/3", lambda c: 0 if c in unsure else natural(c), "no column")
    print("[PASS] WD1-WD3. names of odd width keep the columns of the panel")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
