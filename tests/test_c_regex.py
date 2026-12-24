#!/usr/bin/env python3
"""src/core/regex*.c, the expressions of the viewer's line filter, against Python's `re`.

RX1 a table of patterns, each on many lines: the same answer as `re`
RX2 random patterns on random lines, more states than the table holds included
RX3 what is no expression is refused: open brackets, nothing to repeat, back references, too big ones
RX4 plain text, both cases of Cyrillic and Greek, bytes that are no UTF-8
RX5 patterns that make a backtracking matcher hang are linear
RX6 the same on aarch64 (qemu)
RX7 mutation check
"""

import random
import re
import shutil
import tempfile
import time
from pathlib import Path

import c_harness as H

ROOT = H.ROOT
SRCS = ["src/core/regex.c", "src/core/regex_parse.c", "src/core/regex_class.c"]
CORE = ["src/core/oop_rt.c", "src/core/string.c", "src/core/string_format.c", "src/core/utf8.c", "src/core/memory.c", "src/core/syscall.c",
        "src/core/mem_prims.c", "src/core/string_path.c"]
NOCASE, LITERAL = 1, 2

PATTERNS = [
    "error", "err|warn", "^err", "err$", "^$", "^", "$", "a.c", "a..c", "a.*c", "ab+c", "ab?c", "ab*c", "(ab)+c", "(a|b)*c", "x{3}", "x{2,}y", "x{1,3}y", "x{0,2}y", "^x{0,1}y$",
    "[abc]x", "[^abc]x", "[a-c0-3]", "[]x]", "[^]x]y", "[a\\]]b", "[a-]z", r"\d+", r"^\D+$", r"\w+=\d", r"\s$", r"\S\s\S", r"\berr\b", r"\Berr", r"err\B", r"\bжук\b", r"5\d\d", r"\.", r"\[error\]",
    r"\x41", "жук", "[а-г]ж", "[^а-я ]", "ж.к", "^..$", "(a|ab)(c|bcd)$", "(?:ab|cd){2}", "(a*)*b", "(a+)+$", "a||b", "()", "(|a)c", "漢", "[一-龥]", "[^一-龥]$", "🙂+", "[a🙂]x", "[\u0590-\u0610]",
    "a{,2}", "a{x", "}", "]", r"[\d.]+$", r"[^\d]$", r"[\w-]+@", r"[^\W]x", r"\t", "(a|b|c|d)(e|f){1,2}$", "x*", "timeout after \\d+ ?ms", "a??b", "a+?b", "((a)|(b))c", "[*+?]", r"\*\+", r"[\]]",
]
LINES = [
    "", "a", "b", "c", "error", "an err", "err", "errs", "terr", "warn: x", "abc", "ac", "abbbc", "ababc", "aac", "a\tc", "xxx", "xxy", "xy", "y", "xxxxy", "bx", "dx", "]", "]y", "xy]", "a]b", "-z", "az", "az-z",
    "2026-12-24 err=5", "k=v", "k=7 ", " lead", "жук", "Жук", "жуки", "ж к", "жжк", "вж", "я", "漢字", "漢", "\u9fa6", "\u4dff", "a漢", "🙂🙂", "🙂x", "\u05d0", "abcd", "abcdab", "cdab", "aaaaab", "aaaaaaaaaaaaac",
    "[error] x", "HTTP 503", "a.c", "a*+b", "me-x@y", "1.2.3", "timeout after 30ms", "timeout after 30 ms", "bf", "cee", "a{x", "a{,2}", "}", "A", "é", "ab", "é é",
]
BAD = ["(", ")", "a)", "(a", "[", "[a", "[]", "[^]", "*a", "+", "?", "a|*", "(*a)", "[z-a]", "\\", r"\1", r"\q", r"\x4", "(?=a)", "(?P<n>a)", "[[:nothing:]]", "a{3,1}", "a{101}", "(" * 17 + "a" + ")" * 17,
       "((a{50}){50})", "[[:digit:]"]


def build(arch: str, t: Path, srcs: list[str] | None = None) -> Path:
    t.mkdir(parents=True, exist_ok=True)
    return H.build(arch, t, ["tests/harness/regex_cli.c", *CORE, *(srcs or SRCS)], [],
                   cflags=["-I", str(ROOT / "tests/harness"), "-I", str(ROOT / "build")])


def ask(arch: str, exe: Path, cases: list[tuple[int, str]], lines: list[str]) -> list[list[str]]:
    """for each (flags, pattern): "ok" or "bad", then the answer for every line"""
    script = "".join(f"P {f} {p}\n" + "".join(f"T {ln}\n" for ln in lines) for f, p in cases)
    r = H.run_impl(arch, exe, "c", stdin=script.encode("utf-8", "surrogateescape"))
    assert r.returncode == 0, (r.returncode, r.stderr[-300:])
    out, n = r.stdout.decode().split(), len(lines) + 1
    assert len(out) == n * len(cases), (len(out), n * len(cases))
    return [out[i * n:(i + 1) * n] for i in range(len(cases))]


def oracle(flags: int, pattern: str) -> re.Pattern:
    # here as in the shell tools \d and \s are ASCII, \w is ASCII and the letters up to Cyrillic; `{,2}` is plain text
    p = pattern.replace(r"[^\W]", r"\w").replace("{,", r"\{,").replace(r"\d", "0-9" if pattern.startswith(("[\\d", "[^\\d")) else "[0-9]").replace(r"\D", "[^0-9]")
    return re.compile(p, re.IGNORECASE if flags & NOCASE else 0)


def compare(arch: str, exe: Path, cases: list[tuple[int, str]], lines: list[str]) -> None:
    for (flags, pattern), got in zip(cases, ask(arch, exe, cases, lines)):
        rx = oracle(flags, pattern)
        if got[0] == "bad" and pattern.count("{") > 3 and len(pattern) > 60:
            continue                                                   # a random one that is too big when its repetitions are written out
        assert got[0] == "ok", pattern
        for ln, g in zip(lines, got[1:]):
            assert (g == "1") == bool(rx.search(ln)), f"{pattern!r} (flags {flags}) on {ln!r}: {g}"


def test_table(arch: str, exe: Path) -> None:
    compare(arch, exe, [(f, p) for p in PATTERNS for f in (0, NOCASE)], LINES)
    print(f"[PASS] RX1. {arch}: {len(PATTERNS)} patterns on {len(LINES)} lines as `re` answers")


def random_pattern(rng: random.Random, depth: int = 0) -> str:
    def atom() -> str:
        k = rng.randrange(12)
        if k < 5 or depth > 2:
            return rng.choice("abcжї")
        return [".", "[ab]", "[^a]", r"\b", "[а-я]", f"({random_pattern(rng, depth + 1)})", f"(?:{random_pattern(rng, depth + 1)})"][k - 5]

    def piece() -> str:
        a = atom()
        return a if a == r"\b" else a + rng.choice(["", "", "", "*", "+", "?", "{2}", "{1,3}"])
    return "|".join("".join(piece() for _ in range(rng.randint(1, 5))) for _ in range(rng.randint(1, 2)))


def check_random(arch: str, exe: Path, count: int) -> None:
    rng = random.Random(18)
    lines = ["".join(rng.choice("aabbcжї ") for _ in range(rng.randint(0, 14))) for _ in range(60)]
    cases = [(rng.choice([0, NOCASE]), random_pattern(rng)) for _ in range(count)]
    long = ["".join(rng.choice("ab") for _ in range(6000)) + tail for tail in ("", "c", " c", "aabababababc")]
    long += [long[0][:400 + k] + "abbbbbbbbbbc" for k in range(300)]       # so that the table fills up just before the end too
    compare(arch, exe, cases, lines)
    got = ask(arch, exe, [(0, "(a|b)*a(a|b){10}c")], long)[0]          # 2^10 states: the table is emptied again and again
    assert got == ["ok", *("1" if re.search("a[ab]{10}c", ln) else "0" for ln in long)], got


def test_random(arch: str, exe: Path, count: int) -> None:
    check_random(arch, exe, count)
    print(f"[PASS] RX2. {arch}: {count} random patterns, and one with more states than there is room for")


def check_bad(arch: str, exe: Path) -> None:
    for p, got in zip(BAD, ask(arch, exe, [(0, p) for p in BAD], [])):
        assert got == ["bad"], (p, got)
    assert all(g == ["ok"] for g in ask(arch, exe, [(LITERAL, p) for p in BAD], []))


def test_bad(arch: str, exe: Path) -> None:
    check_bad(arch, exe)
    print(f"[PASS] RX3. {arch}: {len(BAD)} things that are no expression are refused; as plain text they are fine")


def check_text(arch: str, exe: Path) -> None:
    def one(flags: int, pattern: str, line: str) -> bool:
        return ask(arch, exe, [(flags, pattern)], [line])[0] == ["ok", "1"]
    assert one(LITERAL, "a.*(b", "xa.*(by") and not one(LITERAL, "a.*(b", "xaa(b")
    for low, up in (("помилка", "ПОМИЛКА"), ("їжак ґ є і", "ЇЖАК Ґ Є І"), ("λάθος"[0], "Λ"), ("straße é", "STRAßE É"), ("ž", "Ž")):
        assert one(NOCASE, low, up) and one(NOCASE, up, low) and not one(0, low, up), low
    assert one(NOCASE, "[а-г]", "Б") and one(0, "(?i)Жук", "жУК") and not one(NOCASE, "×", "÷")
    assert one(0, "[[:digit:][:upper:]]x", "Qx") and not one(0, "[[:digit:][:upper:]]x", "qx")
    raw = b"\xce\xf8\xe8\xe1\xea\xe0 E1 \xff\x80".decode("utf-8", "surrogateescape")
    assert one(0, "E1", raw) and one(0, "^.+E1 .+$", raw) and one(0, "E.", raw)


def test_text(arch: str, exe: Path) -> None:
    check_text(arch, exe)
    print(f"[PASS] RX4. {arch}: plain text, letters of any case, bytes that are no UTF-8")


def test_speed(exe: Path) -> None:
    line = "a" * 200_000
    t0 = time.monotonic()
    got = ask("x86_64", exe, [(0, "(a+)+b"), (0, "(a|a)*b"), (0, "(a?){20}a{20}b"), (0, ".*.*.*x")], [line])
    dt = time.monotonic() - t0
    assert all(g == ["ok", "0"] for g in got) and dt < 3, (dt, got)
    print(f"[PASS] RX5. no pattern is slow: {dt * 1000:.0f} ms for four of them on 200 000 letters")


MUTANTS = [
    ("regex.c", "go(&w, 0);", "if (from->before & AT_START) go(&w, 0);"),
    ("regex.c", "case RE_MATCH: return FOUND;", "case RE_MATCH: if (c != END) return FOUND; break;"),
    ("regex.c", "r->st[i].before == s->before && ", ""),
    ("regex.c", "return step(r, &from, c);", "return step(r, &r->st[(void)&from, 0], c);"),
    ("regex.c", "|| (c >= 0x80 && c < END)", ""),
    ("regex_parse.c", "b - a + 2)", "b - a + 1)"),
    ("regex_parse.c", "(hi - i) * (n + 1)", "n + 1 + (hi - i)"),
    ("regex_parse.c", "bool first = true;", "bool first = false;"),
    ("regex_parse.c", "|| hi < lo) return false;", ") return false;"),
    ("regex_parse.c", "++q->depth > RE_DEPTH ||", ""),
    ("regex_parse.c", "(!not || re_class_negate(&c))", "true"),
    ("regex_class.c", "if (cp == 0xD7 || cp == 0xF7) return cp;", ""),
    ("regex_class.c", "if (nocase) put(c, other_case(cp));", "if (nocase && cp < 128) put(c, other_case(cp));"),
    ("regex_class.c", "if (lo & m) cut = lo | m;", "if (lo & m) cut = 0;"),
    ("regex_class.c", "from = was.high[best][1] + 1;", "from = was.high[best][1] + 2;"),
    ("regex_class.c", "(0xC0 | (lead - 1))", "(0xC0 | first)"),
]


def test_mutations(t: Path) -> None:
    survivors: list[str] = []

    def go(i: int, name: str, old: str, new: str) -> None:
        d = t / f"m{i}"
        d.mkdir(parents=True)
        for s in SRCS:
            shutil.copy(ROOT / s, d)
        text = (d / name).read_text()
        assert text.count(old) >= 1, (name, old)
        (d / name).write_text(text.replace(old, new, 1))
        exe = build("x86_64", t / f"b{i}", [str(d / Path(s).name) for s in SRCS])
        try:
            compare("x86_64", exe, [(f, p) for p in PATTERNS for f in (0, NOCASE)], LINES)
            check_quiet(exe)
        except (AssertionError, UnicodeDecodeError):
            return
        survivors.append(f"{name}: {old}")

    def check_quiet(exe: Path) -> None:
        check_bad("x86_64", exe)
        check_text("x86_64", exe)
        check_random("x86_64", exe, 60)

    H.parallel([lambda i=i, m=m: go(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, survivors
    print(f"[PASS] RX7. all {len(MUTANTS)} mutants noticed")


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="duop_rx_") as d:
        t = Path(d)
        exe = build("x86_64", t / "x")
        for arch in ("x86_64", "aarch64"):
            if arch == "aarch64":
                test_speed(exe)
                if not H.available("aarch64"):
                    print("[SKIP] RX6. no aarch64 toolchain or qemu")
                    break
                exe = build("aarch64", t / "a")
            test_table(arch, exe)
            test_random(arch, exe, 400 if arch == "x86_64" else 60)
            test_bad(arch, exe)
            test_text(arch, exe)
        test_mutations(t)
    print("ALL REGEX TESTS PASSED.")


if __name__ == "__main__":
    main()
