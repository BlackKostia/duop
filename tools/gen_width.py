#!/usr/bin/env python3
"""Writes include/duop_width.h: the characters that take no column of a terminal and those that take two, from the Unicode data of this Python.
    python3 tools/gen_width.py"""
import unicodedata
from pathlib import Path

OUT = Path(__file__).resolve().parents[1] / "include/duop_width.h"
SHOWN_CF = {0xAD, *range(0x600, 0x606), 0x6DD, 0x70F, 0x890, 0x891, 0x8E2, 0x110BD, 0x110CD}      # format characters with a picture
LONGEST = 2048                                                                                      # of a range: 11 bits


def width(cp: int) -> int:
    """As the terminals count: wcwidth() of glibc and VTE."""
    if cp < 0x20 or 0x7F <= cp < 0xA0:
        return 0
    cat = unicodedata.category(chr(cp))
    if cat in ("Mn", "Me") or 0x1160 <= cp <= 0x11FF or 0xD7B0 <= cp <= 0xD7FF or 0xE0000 <= cp <= 0xE0FFF:
        return 0                                                        # marks, the vowels and finals of Hangul, tags
    if (cat == "Cf" and cp not in SHOWN_CF) or 0x2028 <= cp <= 0x2029 or 0x2060 <= cp <= 0x206F or 0xFFF9 <= cp <= 0xFFFB:
        return 0
    return 2 if unicodedata.east_asian_width(chr(cp)) in "WF" else 1


def ranges(want: int) -> list[int]:
    found: list[list[int]] = []
    for cp in range(0xA0, 0x110000):
        if width(cp) != want:
            continue
        if found and found[-1][1] == cp - 1:
            found[-1][1] = cp
        else:
            found.append([cp, cp])
    if want == 2:
        found = [r for r in found if r[1] - r[0] < LONGEST]             # the long ones are in utf8.c
    assert all(b - a < LONGEST for a, b in found if a < 0xE0000)
    return [a << 11 | min(b - a, LONGEST - 1) for a, b in found if a < 0xE0000]


def table(name: str, rows: list[int]) -> str:
    lines = [", ".join(f"0x{v:08X}" for v in rows[i:i + 10]) for i in range(0, len(rows), 10)]
    return f"static const uint32_t {name}[] = {{\n    " + ",\n    ".join(lines) + ",\n};\n"


def main() -> None:
    OUT.write_text(f"""/* include/duop_width.h - characters that take no column of a terminal, and those that take two (for src/core/utf8.c).
 * Made by tools/gen_width.py from Unicode {unicodedata.unidata_version}: do not edit. An element is the first character << 11 | how many follow it. */
#pragma once
#include <stdint.h>

{table("k_width_0", ranges(0))}
{table("k_width_2", ranges(2))}""", encoding="utf-8")


if __name__ == "__main__":
    main()
