#!/usr/bin/env python3
"""src/ui/log_level.c: the level of a line of a log, whatever its format.

LL1 lines of real formats: syslog, journald, nginx, apache, PostgreSQL, MySQL, JSON, logfmt, glog, logcat, Python, Java, Go, Rust
LL2 words in sentences, keys and names are no levels; the first level counts
LL3 any bytes, cut anywhere: no crash and the word lies in the line
LL4 aarch64 (qemu)
LL5 mutation check
"""

import random
import subprocess
import tempfile
from pathlib import Path

import c_harness as H

ROOT = H.ROOT
SRC = "src/ui/log_level.c"
CORE = ["src/core/oop_rt.c", "src/core/string.c", "src/core/string_format.c", "src/core/memory.c", "src/core/syscall.c", "src/core/mem_prims.c", "src/core/string_path.c"]
NO, ERR, WARN, INFO, DEBUG = range(5)

REAL = [
    ("Dec 24 10:00:01 web sshd[812]: error: kex_exchange_identification: read", ERR, "error"),
    ("Dec 24 10:00:01 web kernel: Out of memory", NO, "-"),
    ("<3>usb 1-1: device descriptor read/64", ERR, "-"), ("<4>x", WARN, "-"), ("<14>x y", INFO, "-"), ("<7>x", DEBUG, "-"),
    ("2026/12/24 10:00:01 [error] 31#31: *5 open() failed", ERR, "error"), ("2026/12/24 10:00:01 [warn] 31#31: x", WARN, "warn"),
    ("[Thu Dec 24 10:00:01.1 2026] [core:notice] [pid 1] AH00094", INFO, "notice"), ("[Thu Dec 24] [error] [client 1.2.3.4] x", ERR, "error"),
    ('1.2.3.4 - - [24/Dec/2026:10:00:01 +0200] "GET /error HTTP/1.1" 200 5', NO, "-"), ('1.2.3.4 - - [24/Dec/2026] "GET / HTTP/1.1" 503 5', ERR, "-"),
    ('1.2.3.4 - - [24/Dec/2026] "GET /warning HTTP/2.0" 404 5', WARN, "-"),
    ("2026-12-24 10:00:01 EET [12] FATAL:  role does not exist", ERR, "FATAL"), ("2026-12-24 EET [12] LOG:  checkpoint", NO, "-"),
    ("2026-12-24T10:00:01Z 0 [Warning] [MY-010068] CA certificate", WARN, "Warning"),
    ('{"level":"error","msg":"info"}', ERR, "error"), ('{"error": "none", "level": "info"}', INFO, "info"), ('{"level":50,"msg":"x"}', ERR, "-"), ('{"level":30,"msg":"x"}', INFO, "-"),
    ('time="2026-12-24" level=warning msg="x"', WARN, "warning"), ("ts=1 level=debug err=nil", DEBUG, "debug"),
    ("E1224 10:00:01.1 1 main.go:5] x", ERR, "-"), ("W1224 10:00:01.1 1 x", WARN, "-"), ("E/Tag( 12): x", ERR, "-"), ("D/Tag: x", DEBUG, "-"),
    ("2026-12-24 10:00:01,1 - root - ERROR - x", ERR, "ERROR"), ("WARNING:root:x", WARN, "WARNING"), ("Traceback (most recent call last):", ERR, "Traceback"),
    ("ValueError: x", ERR, "ValueError"), ("Caused by: java.io.IOException: x", ERR, "IOException"), ("panic: runtime error", ERR, "panic"),
    ("2026-12-24T10:00:01Z  INFO app: started", INFO, "INFO"), ("2026-12-24 TRACE x", DEBUG, "TRACE"), ("npm ERR! code 1", ERR, "ERR"), ("(warn) x", WARN, "warn"),
]
SAID = [
    ("no error found", NO), ("an info page", NO), ("the errors: 5", NO), ("ERRORS 5", NO), ("INFO no error: none", INFO), ("DEBUG then ERROR", DEBUG), ("my-error: x", NO), ("error_log: x", NO),
    ("/var/log/error: x", NO), ("std::error::Error", NO), ("error::x", NO), ("error=none", NO), ("ERROR_CODE 5", NO), ("x.ERROR", NO), ("ERROR5", NO), ("PAN x", NO), ("ERROR=5", NO), ("E122456 x", NO), ("Error", NO), ("Error: x", ERR), ("MyError x", NO),
    ("", NO), ("E", NO), ("<", NO), ("<3", NO), ('"', NO), ('HTTP/1.1" 50', NO), ("x" * 600 + " ERROR", NO),
]


def build(arch: str, t: Path, src: str = SRC) -> Path:
    t.mkdir(parents=True, exist_ok=True)
    return H.build(arch, t, ["tests/harness/log_level_cli.c", *CORE, src], [], cflags=["-I", str(ROOT / "tests/harness"), "-I", str(ROOT / "build")])


def levels(arch: str, exe: Path, lines: list[bytes]) -> list[tuple[int, bytes]]:
    r = H.run_impl(arch, exe, "c", stdin=b"\n".join(lines) + b"\n")
    assert r.returncode == 0, r.returncode
    out = [ln.split(b" ", 1) for ln in r.stdout.split(b"\n")[:-1]]
    assert len(out) == len(lines), (len(out), len(lines))
    return [(int(a), b) for a, b in out]


def check(arch: str, exe: Path) -> None:
    for (line, level, word), got in zip(REAL, levels(arch, exe, [r[0].encode() for r in REAL])):
        assert got == (level, word.encode()), (line, got)
    for (line, level), got in zip(SAID, levels(arch, exe, [r[0].encode() for r in SAID])):
        assert got[0] == level, (line, got)


def test_any(arch: str, exe: Path) -> None:
    rng = random.Random(3)
    lines = [r[0].encode()[:k] for r in REAL for k in range(0, len(r[0]), 3)]
    lines += [bytes(rng.choice(b'EWIF<>[]"=:/ 0159errorwarnHTTP/.\xd0\xff') for _ in range(rng.randint(0, 40))) for _ in range(4000)]
    for line, (_, word) in zip(lines, levels(arch, exe, lines)):
        assert word == b"-" or word in line, (line, word)


MUTANTS = [
    ("if (n > LOG_LOOK) n = LOG_LOOK;", ""), ("(n == sizeof known[i].word || !known[i].word[n])", "true"), ("caps &= upper(s[i]);", "caps &= true;"),
    ("before == '/' ||", ""), ("|| after == '_'", ""), ("s[k - 1] == ':' || s[k - 1] == '='", "true"), ("if (after == '=' ||", "if (after == 'x' ||"),
    ("!(b + 1 < n && s[b + 1] == ':')", "true"), ("v & 7", "v & 3"), ("s[5] == ' '", "true"), ("|| s[0] == 'F'", "&& s[0] != 'F' && n < 3"), ("s[i + 2] == '4' ? LOG_WARN : LOG_NONE", "LOG_NONE"),
    ("(b < n && s[b] != ':')", "n > 9999"), ("|| before == '='", ""), ("(before == '(' && after == ')')", "false"),
]


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="duop_ll_") as d:
        t = Path(d)
        for arch in ("x86_64", "aarch64"):
            if not H.available(arch):
                print(f"[SKIP] LL4. no toolchain for {arch}")
                continue
            exe = build(arch, t / arch)
            check(arch, exe)
            test_any(arch, exe)
            print(f"[PASS] LL1-3. {arch}: {len(REAL)} lines of real formats, {len(SAID)} that only look like it, thousands of odd ones")
        text = (ROOT / SRC).read_text()
        alive: list[str] = []

        def go(i: int, old: str, new: str) -> None:
            assert old in text, old
            m = t / f"m{i}" / "log_level.c"
            m.parent.mkdir()
            m.write_text(text.replace(old, new, 1))
            try:
                exe = build("x86_64", t / f"b{i}", str(m))
            except subprocess.CalledProcessError as e:
                raise RuntimeError(f"{old}: {(e.stderr or b'').decode()[-300:]}") from e
            try:
                check("x86_64", exe)
            except AssertionError:
                return
            alive.append(old)
        H.parallel([lambda i=i, m=m: go(i, *m) for i, m in enumerate(MUTANTS)])
        assert not alive, alive
        print(f"[PASS] LL5. all {len(MUTANTS)} mutants noticed")
    print("ALL LOG LEVEL TESTS PASSED.")


if __name__ == "__main__":
    main()
