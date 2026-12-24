#!/usr/bin/env python3
"""src/ui/syntax.c: highlighting of a line by the kind of its file.

SY1 what did not change is still equal to the frozen assembly (plain files, simple C and Python, cutting at the width)
SY2 syntax_detect: names and extensions of every language, near-misses, no path
SY3 the colour of every character in lines of every language
SY4 whole characters: UTF-8 in strings and comments, a wide character at the edge, nothing outside the width
SY5 qemu-aarch64 gives the same output
SY6 mutation check
"""

import re
import subprocess
from pathlib import Path

import c_harness as H

ROOT = H.ROOT
SRC = "src/ui/syntax.c"
REF = "tests/harness/syntax_reference.s"
CORE = [
    "src/ui/log_level.c", "src/core/oop_rt.c", "src/core/string.c", "src/core/string_path.c", "src/core/utf8.c",
    "src/core/memory.c", "src/core/syscall.c", "src/core/mem_prims.c", "src/core/string_format.c",
    "src/tui/screen.c", "src/tui/screen_buffer.c", "src/tui/screen_text.c", "src/tui/screen_rect.c",
]

# same colours before and after the languages got tables of their own: x, y, width, background, path, text
SAME = [
    (0, 0, 40, 22, "notes.txt", "def foo(int x): # not highlighted 0x10"),
    (2, 1, 30, 1, "!", "const char *s = \"plain\"; // 123"),
    (0, 0, 80, 22, "a.py", "def f(x): return x if x in y else 'str' # Привіт"),
    (0, 0, 80, 22, "a.sh", "if x; return 0x1f2a # shell comment"),
    (0, 0, 80, 22, "main.c", "const struct Foo *f(int a, void *b, char c) { return 0; }"),
    (0, 0, 80, 22, "main.c", "define _if if1 INT Void_0 Z9_a0 _0123"),
    (0, 0, 80, 22, "main.c", "\"\" \"abc\" \"unclosed string"),
    (3, 2, 10, 2, "main.c", "\"unclosed_long_string\""),
    (1, 0, 5, 22, "main.c", "return 12345"),
    (1, 0, 4, 22, "main.c", "0xdeadbeef"),
    (1, 0, 6, 22, "main.c", "ab // comment_text"),
    (1, 0, 0, 22, "main.c", "int x = 1;"),
    (1, 0, 20, 22, "main.c", ""),
]

# files of one language share a line; the languages differ from each other
NAMES = [
    "a.py x.PYI", "run.sh .bashrc dir/PKGBUILD", "x.s boot.asm", "Makefile d/makefile a.mk CMakeLists.txt", "main.c duop.h",
    "a.cpp a.hpp a.cc", "a.json", "README.md dir/.md", "m.go", "m.rs", "a.js a.ts a.tsx", "A.java a.kt a.cs", "a.yml a.yaml",
    "Cargo.toml", "a.ini a.conf x.service .env duoprc", "a.sql", "a.html a.svg a.xml", "a.css a.scss", "Dockerfile d/Dockerfile.dev Containerfile",
    "a.lua", "a.diff a.patch", "a.log syslog messages a.log.1 a.LOG.12 syslog-20261224 a.log-2026-12-24 a.log.2.gz b.err vfs_view_0000000a_syslog.1.gz",
]
PLAIN = ["!", "", "a", ".p", "a.py.bak", "MyMakefile", "Makefile.bak", "main.cx", "go", "rs", "notes.txt", "dir.c/file", "a.c.1", "a.gz", ".gz", "1", "-1", "a.txt.1", "vfs_view_0000000a", "x.7z", "a.", "a. b"]

# K word, S string, N number, C comment, H key or section, T everything else; E W O M level or diff colours
LINES = [
    ("a.py", "@cached", "KKKKKKK"),
    ("a.py", "x = '# no' # yes", "TTTTSSSSSSTCCCCC"),
    ("a.sh", 'echo "$#" $# a#b', "KKKKTSSSSTTTTTTT"),
    ("a.sh", "x=`ls`;#c", "TTSSSSTCC"),
    ("a.s", "mov x0, #16 // c", "KKKTTTTTTNNTCCCC"),
    ("a.s", "ret # c", "KKKTCCC"),
    ("Makefile", "all: a.o # c", "HHHTTTTTTCCC"),
    ("Makefile", "CC = gcc", "HHTTTTTT"),
    ("a.c", "#include <a.h>", "KKKKKKKKTTTTTT"),
    ("a.c", "/* a */ int b;", "CCCCCCCTKKKTTT"),
    ("a.c", "  x = '\\''; // c", "TTTTTTSSSSTTCCCC"),
    ("a.c", 's = "a\\"b" c', "TTTTSSSSSSTT"),
    ("a.c", "class = 1.5f", "TTTTTTTTNNNN"),
    ("a.cpp", "class A {", "KKKKKTTTT"),
    ("a.json", '{"a": "b", "c": 1}', "THHHTTSSSTTHHHTTNT"),
    ("a.json", '  "a": null', "TTHHHTTKKKK"),
    ("a.md", "## Head", "KKKKKKK"),
    ("a.md", "it's `code` #1", "TTTTTSSSSSSTTN"),
    ("a.md", "> quote", "CCCCCCC"),
    ("a.go", "func f() { return `x` }", "KKKKTTTTTTTKKKKKKTSSSTT"),
    ("a.rs", "fn f<'a>(x: &'a str) {}", "KKTTTTTTTTTTTTTTKKKTTTT"),
    ("a.rs", "#[derive(A)] 'x'", "KKKKKKKKTTTTTSSS"),
    ("a.js", "let a = `b` // c", "KKKTTTTTSSSTCCCC"),
    ("a.java", "@Override public", "KKKKKKKKKTKKKKKK"),
    ("a.yml", "- a-b: yes # c", "TTHHHTTKKKTCCC"),
    ("a.yml", "url: http://a", "HHHTTTTTTTTTT"),
    ("a.yml", "a: it's 5", "HTTTTTTTN"),
    ("a.toml", "[a.b] # c", "HHHHHTCCC"),
    ("a.toml", "k-1 = true", "HHHTTTKKKK"),
    ("a.ini", "; c", "CCC"),
    ("a.ini", "Key=on", "HHHTKK"),
    ("a.sql", "SELECT a From b -- c", "KKKKKKTTTKKKKTTTCCCC"),
    ("a.html", '<a href="x">it\'s</a>', "KKTTTTTTSSSTTTTTKKKT"),
    ("a.html", "<!-- c --> d", "CCCCCCCCCCTT"),
    ("a.css", "@media { /* c */ }", "KKKKKKTTTCCCCCCCTT"),
    ("a.css", "url(http://a) x", "TTTTTTTTTTTTTTT"),
    ("Dockerfile", "RUN from", "KKKTTTTT"),
    ("a.lua", "local a --[[b]] = nil -- c", "KKKKKTTTCCCCCCCTTTKKKTCCCC"),
    ("a.diff", "+ if", "OOOO"),
    ("a.diff", "- 12", "EEEE"),
    ("a.diff", "@@ -1", "LLLLL"),
    ("a.diff", "--- a", "CCCCC"),
    ("a.log", "ERROR x Warning info 5", "EEEEEEEEEEEEEEEEEEEEEE"),
    ("a.log", " [warn] err 5", "NNWWWWNNNNNNN"),
    ("a.log", "x DEBUG 5", "CCCCCCCCC"),
    ("a.log", "INFO x Warning info debug 5", "OOOOTTTWWWWWWWTOOOOTCCCCCTN"),
    ("a.log", "an error 'x' 5", "TTTEEEEETSSSTN"),
    ("a.c.gz", "int x", "KKKTT"),
]
COLOURS = {("accent", "1"): "K", ("exec_fg", "0"): "S", ("warn_fg", "0"): "N", ("muted", "0"): "C", ("dir_fg", "0"): "H", ("text", "0"): "T",
           ("err_fg", "1"): "E", ("err_fg", "0"): "E", ("warn_fg", "1"): "W", ("ok_fg", "0"): "O", ("link_fg", "0"): "L"}


def build(arch: str, t: Path, src_override: str | None = None) -> Path:
    t.mkdir(parents=True, exist_ok=True)
    inc = ["-I", str(ROOT / f"include/os/linux/{arch}"), "-I", str(ROOT / "include")]
    extra = []
    if arch == "x86_64":
        o = t / "syntax_reference.o"
        subprocess.run(["as", *inc, str(ROOT / REF), "-o", str(o)], check=True, capture_output=True)
        H.rename_defined_globals([o], "ref_")
        extra.append(o)
    full = src_override if src_override else str(ROOT / SRC)
    return H.build(arch, t, ["tests/harness/syntax_cli.c", *CORE], extra,
                   cflags=["-I", str(ROOT / "tests/harness"), "-I", str(ROOT / "build"), f'-DSYN_SRC="{full}"'])


def draw_line(x: int, y: int, w: int, bg: int, path: str, text: str) -> str:
    return f"L {x} {y} {w} {bg} {path}\t{text}\n"


def script() -> str:
    paths = [p for row in NAMES for p in row.split()] + PLAIN
    out = ["D!\n" if p == "!" else f"D {p}\n" for p in paths]
    out += [draw_line(*c) for c in SAME]
    out += [draw_line(0, 0, 96, 22, p, t) for p, t, _ in LINES]
    out += [draw_line(0, 0, *c) for c in WIDE]
    return "".join(out)


WIDE = [
    (96, 22, "a.c", '"їжак" // ґава'),
    (96, 22, "a.c", "'ї' x"),
    (4, 22, "a.c", '"a漢字"'),
    (3, 22, "a.c", '"a漢字"'),
    (3, 22, "a.c", "ab漢x"),
    (96, 22, "a.txt", "ї" * 90),
    (96, 22, "a.c", "// " + "ї" * 90),
]


def parse(out: str) -> tuple[list[int], list[tuple[str, str]]]:
    """the detected languages; for each line drawn its text and one colour letter per column"""
    langs = [int(m) for m in re.findall(r"^D (-?\d+)$", out, re.M)]
    drawn = []
    for block in out.split("L\n")[1:]:
        rows = block.splitlines()
        cells = ""
        for r in rows[1:]:
            m = re.match(r"\s+(\d+)-(\d+) ([^/]+)/\S+ a=(\d+)", r)
            if m:
                cells += COLOURS.get((m[3], m[4]), ".") * (int(m[2]) - int(m[1]) + 1)
        shown = re.sub(r"\\x([0-9a-f]{2})", lambda m: chr(int(m[1], 16)), rows[0][3:-1]).encode("latin-1").decode()
        drawn.append((shown, cells))
    return langs, drawn


def check(out: str) -> None:
    langs, drawn = parse(out)
    paths = [row.split() for row in NAMES]
    pos, seen = 0, set()
    for row in paths:
        ids = set(langs[pos:pos + len(row)])
        assert len(ids) == 1 and 0 not in ids and not ids & seen, (row, ids)
        seen |= ids
        pos += len(row)
    assert langs[pos:] == [0] * len(PLAIN), list(zip(PLAIN, langs[pos:]))
    drawn = drawn[len(SAME):]
    wrong = [f"{path}: {text}\n want {want}\n got  {got[:len(text)]}" for (path, text, want), (_, got) in zip(LINES, drawn)
             if got[:len(text)] != want or set(got[len(text):]) - {"."}]
    assert not wrong, "\n".join(wrong)
    w = drawn[len(LINES):]
    assert w[0][0].startswith('"їжак" // ґава ') and w[0][1].startswith("SSSSSSTCCCCCCC."), w[0]
    assert w[1][0].startswith("'ї' x ") and w[1][1].startswith("SSSTT."), w[1]
    assert w[2][0].startswith('"a漢 ') and w[2][1].startswith("SSSS."), w[2]
    assert w[3][0].startswith('"a ') and w[3][1].startswith("SS."), w[3]
    assert w[4][0].startswith("ab ") and w[4][1].startswith("TT."), w[4]
    assert w[5][0].startswith("ї" * 90 + " ") and w[6][0].startswith("// " + "ї" * 90 + " "), w[5:]


MUTANTS = [
    ("no-path", "if (!path || !*path) return L_NONE;", "if (!path) return L_PY;"),
    ("word-prefix", "if (n && i == n && p[i] == ' ') return true;", "if (n && i == n) return true;"),
    ("name-case", "has_word(g_names[i].names, name, n, true)", "has_word(g_names[i].names, name, n, false)"),
    ("docker-dev", 'str_starts_with(name, "Dockerfile.")', 'str_starts_with(name, "Dockerfile,")'),
    ("escape", "s[n] == '\\\\' && s[n + 1] ? 2 : 1", "1"),
    ("lifetime", "if (!one || n > 12) return 0;", "if (!one && n > 99) return 0;"),
    ("number", "(s[n] == '.' && is_digit(s[n + 1]))", "false"),
    ("glued-hash", "bool glued = ", "bool glued = false && "),
    ("immediate", "if (l == &g_langs[L_ASM] &&", "if (false && l == &g_langs[L_ASM] &&"),
    ("url", "if (s[0] == '/' && s > start && s[-1] == ':') continue;", ""),
    ("block-end", "return s[n] ? n + c : n;", "return c ? str_len(s) : n;"),
    ("lua-block", "&& !(l->open && str_starts_with(s, l->open))", ""),
    ("apostrophe", "is_ident(before) ||", ""),
    ("json-key", "id == L_JSON && s[e] == ':'", "false"),
    ("yaml-dash", "dash += 2;", "break;"),
    ("sql-case", "l->flags & F_NOCASE);\n        span", "false);\n        span"),
    ("bold", "word ? ATTR_BOLD : ATTR_NONE", "ATTR_NONE"),
    ("split-char", "while (k > 1 && ((uint8_t)s[k] & 0xC0) == 0x80) k--;", "k--;"),
    ("wide-edge", "w < utf8_display_width(buf) ? 0 : p->left - w", "p->left - w"),
    ("diff-head", "span(p, s, n, head ? ", "span(p, s, n, !head && !s[0] ? "),
    ("level", "if (id == L_LOG && draw_level", "if (false && draw_level"),
    ("whole-line", "if (id == L_LOG && draw_log", "if (false && draw_log"),
    ("rotated", "== L_LOG ? L_LOG : L_NONE", "== L_LOG ? L_NONE : L_NONE"),
    ("rotated-only-logs", "return by_name(name, e) == L_LOG ? L_LOG : L_NONE;", "return by_name(name, e);"),
    ("packed", "id = by_name(name, n = e - 1);", "n = e - 1;"),
    ("remote", "name += 18;", "name += 17;"),
    ("level-bold", "l == LOG_DEBUG ? ATTR_NONE : ATTR_BOLD", "ATTR_NONE"),
    ("tag-close", "s[1] == '/' ||", ""),
]


def test_mutations(t: Path) -> None:
    text = (ROOT / SRC).read_text()
    data = script().encode()
    survivors: list[str] = []

    def go(i: int, name: str, old: str, new: str) -> None:
        assert text.count(old) >= 1, name
        mp = t / f"m{i}" / "syntax.c"
        mp.parent.mkdir(parents=True)
        mp.write_text(text.replace(old, new, 1))
        r = H.run_impl("x86_64", build("x86_64", t / f"b{i}", str(mp)), "c", stdin=data)
        try:
            assert r.returncode == 0
            check(r.stdout.decode())
        except (AssertionError, UnicodeDecodeError):
            return
        survivors.append(name)

    def report(i: int, m: tuple[str, str, str]) -> None:
        try:
            go(i, *m)
        except subprocess.CalledProcessError as e:
            raise AssertionError(f"mutant {m[0]} does not compile: {(e.stderr or b'').decode()[-600:]}") from e

    H.parallel([lambda i=i, m=m: report(i, m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"surviving mutants: {survivors}"
    print(f"[PASS] SY6. {len(MUTANTS)}/{len(MUTANTS)} mutants killed")


def main() -> None:
    with H.workdir() as wd:
        t = Path(wd)
        exe = build("x86_64", t / "x86")
        H.diff_impls(exe, stdin="".join(draw_line(*c) for c in SAME).encode())
        print(f"[PASS] SY1. {len(SAME)} lines whose colours did not change are equal to the frozen asm")
        r = H.run_impl("x86_64", exe, "c", stdin=script().encode())
        assert r.returncode == 0, r
        check(r.stdout.decode())
        print(f"[PASS] SY2. {len(NAMES)} languages by {sum(len(n.split()) for n in NAMES)} names, {len(PLAIN)} plain files")
        print(f"[PASS] SY3. {len(LINES)} lines have the right colour in every column")
        print("[PASS] SY4. UTF-8 and wide characters are drawn whole, inside the width")
        if H.available("aarch64"):
            a = H.run_impl("aarch64", build("aarch64", t / "arm64"), "c", stdin=script().encode())
            assert a.returncode == 0 and a.stdout == r.stdout, "aarch64 differs"
            print("[PASS] SY5. qemu-aarch64 gives the same output")
        test_mutations(t)
    print("ALL SYNTAX TESTS PASSED.")


if __name__ == "__main__":
    main()
