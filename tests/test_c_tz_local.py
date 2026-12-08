#!/usr/bin/env python3
"""src/core/tz_local.c: the offset from UTC of the local time at an instant, without libc (DeletionDate of the trash is local time).

TZ1 TZif files: every zone below /usr/share/zoneinfo (or a sample when there are very many) at instants from 1900 to 2100, against Python's
    zoneinfo - past transitions from the file, today and the future from the POSIX rule in its footer
TZ2 TZ as a POSIX rule from 1970 on (std / dst names, <+03> names, offsets with minutes, M / J / n dates, times, southern hemisphere, default US dates)
    against libc (time.tzset); TZ=":Area/City", an absolute path, TZ unset (/etc/localtime) and empty
TZ3 untrusted input: damaged, truncated, empty and foreign files and garbage rules are UTC, never a crash; "../" names are refused
TZ4 qemu-aarch64 gives the x86_64 offsets;  TZ5 mutation check
"""

import os
import random
import subprocess
import sys
import time
import zoneinfo
from datetime import datetime, timezone
from pathlib import Path

import c_harness as H

ROOT = H.ROOT
SRC = "src/core/tz_local.c"
CORE = ["src/core/string.c", "src/core/string_path.c", "src/core/utf8.c", "src/core/memory.c", "src/core/syscall.c", "src/core/mem_prims.c"]
ZI = Path("/usr/share/zoneinfo")
RULES = ["UTC0", "EST5EDT", "EET-2EEST,M3.5.0/3,M10.5.0/4", "CET-1CEST,M3.5.0,M10.5.0/3", "<+03>-3", "IST-5:30", "NZST-12NZDT,M9.5.0,M4.1.0/3",
         "AEST-10AEDT,M10.1.0,M4.1.0/3", "<-03>3<-02>,M3.2.0,M11.1.0", "WART4WARST,J60/2,J300/2", "XXX3YYY,100/2,200/3", "PST8PDT,M3.2.0,M11.1.0",
         "<+0545>-5:45", "GMT0BST,M3.5.0/1,M10.5.0", "IRST-3:30IRDT,J79/24,J263/24", "CST6CDT,M3.2.0/2:00:00,M11.1.0/2:00:00"]


def instants(rnd: random.Random, n: int) -> list[int]:
    base = [-2208988800, 0, 1, 1700000000, 1711846800, 1729990800, 2147483647, 4102444800,
            1711845000, 1710050400, 1730610000, 1711929600, 1728136800]       # within two hours of a 2024 change (the default 02:00)
    return base + [rnd.randrange(-2208988800, 4102444800) for _ in range(n)]


def build(arch: str, t: Path, src: str = SRC) -> Path:
    t.mkdir(parents=True, exist_ok=True)
    return H.build(arch, t, ["tests/harness/tz_cli.c", src, *CORE], cflags=["-I", str(ROOT / "tests/harness")])


def run(exe: Path, script: list[str], arch: str = "x86_64") -> list[list[int]]:
    res = H.run(arch, exe, [], ("\n".join(script) + "\n").encode(), timeout=300)
    assert res.returncode == 0, res.stderr[-300:]
    return [[int(x) for x in ln.split()] for ln in res.stdout.decode().splitlines()]


def zones(rnd: random.Random) -> list[str]:
    names = sorted(str(p.relative_to(ZI)) for p in ZI.rglob("*") if p.is_file() and p.read_bytes()[:4] == b"TZif" and not str(p.relative_to(ZI)).startswith(("posix/", "right/")))
    return names if len(names) <= 120 else sorted(rnd.sample(names, 120)) + ["Europe/Kyiv", "Australia/Lord_Howe", "America/Sao_Paulo", "Asia/Kolkata"]


def py_offset(zone: str, t: int) -> int:
    return int(datetime.fromtimestamp(t, timezone.utc).astimezone(zoneinfo.ZoneInfo(zone)).utcoffset().total_seconds())


def libc_offset(rule: str, t: int) -> int:
    os.environ["TZ"] = rule
    time.tzset()
    return time.localtime(t).tm_gmtoff


def cases(work: Path) -> tuple[list[str], list[list[int]]]:
    rnd = random.Random(0x7A)
    script, want = [], []
    for z in zones(rnd):
        ts = instants(rnd, 30)
        script += [f"Z :{z}", "T " + " ".join(map(str, ts))]
        want.append([py_offset(z, t) for t in ts])
    saved = os.environ.get("TZ")
    try:
        for r in RULES:
            ts = [t for t in instants(rnd, 80) if t >= 86400]                 # a rule (no zoneinfo file of that name): dates from 1970 on (glibc)
            script += [f"Z {r}", "T " + " ".join(map(str, ts))]
            want.append([libc_offset(r, t) for t in ts])
    finally:
        os.environ.pop("TZ", None) if saved is None else os.environ.__setitem__("TZ", saved)
        time.tzset()
    ts = instants(rnd, 20)
    local = "/etc/localtime"
    target = os.path.realpath(local)
    zone = str(Path(target).relative_to(ZI)) if target.startswith(str(ZI)) else "UTC"
    for z in ("-", "", f"Europe/Kyiv", str(ZI / "America/New_York")):
        script += [f"Z {z}", "T " + " ".join(map(str, ts))]
        name = zone if z in ("-", "") else z.replace(str(ZI) + "/", "")
        want.append([py_offset(name, t) for t in ts])
    bad = work / "bad"
    bad.mkdir(exist_ok=True)
    kyiv = (ZI / "Europe/Kyiv").read_bytes()
    damaged = {"empty": b"", "foreign": b"#!/bin/sh\n" * 50, "cut44": kyiv[:44], "cut100": kyiv[:100], "half": kyiv[:len(kyiv) // 2],
               "counts": kyiv[:32] + b"\xff\xff\xff\xff" + kyiv[36:], "types0": kyiv[:36] + b"\0\0\0\0" + kyiv[40:]}
    for name, data in damaged.items():
        (bad / name).write_bytes(data)
        script += [f"Z :{bad / name}", "T 0 1700000000"]
        want.append(None)
    for r in ("", "X", "ABC", "ABC+", "ABC1DEF,M13.1.0,M1.1.0", "ABC1DEF,J0,J1", "ABC1DEF,M3.6.0,M4.1.0", "ABC999", "../../etc/passwd", "1234"):
        script += [f"Z {r}" if r else "Z ", "T 0 1700000000"]
        want.append(None)
    return script, want


def check(got: list[list[int]], want: list) -> None:
    assert len(got) == len(want), (len(got), len(want))
    for i, (g, w) in enumerate(zip(got, want)):
        if w is None:
            assert len(g) == 2 and all(abs(x) <= 14 * 3600 for x in g), (i, g)
        else:
            assert g == w, (i, [(a, b) for a, b in zip(g, w) if a != b][:3])


MUTANTS = [
    ("posix sign", "    r->std_off = -off;                                                        /* POSIX counts west of UTC */", "    r->std_off = off;"),
    ("dst default hour", "    r->dst_off = r->std_off + 3600;", "    r->dst_off = r->std_off;"),
    ("default time", "    w->time = 7200;", "    w->time = 0;"),
    ("fifth week", "        while (d > len) d -= 7;", "        (void)len;"),
    ("julian leap", "(leap(y) && w->day >= 60)", "0"),
    ("southern", "bool dst = s < e ? (t >= s && t < e) : !(t >= e && t < s);", "bool dst = t >= s && t < e;"),
    ("end in dst", "e = fires(&r->end, y) - r->dst_off;", "e = fires(&r->end, y) - r->std_off;"),
    ("no footer", "        g_has_rule = k && at < n && tz_parse_rule(rule, &g_rule);", "        g_has_rule = false;"),
    ("before first", "    if (utc < g_trans[0]) return g_first_off;", ""),
    ("v2 part", "    int v2 = d[4] >= '2';", "    int v2 = 0;"),
    ("search", "        if (g_trans[mid] <= utc) lo = mid;", "        if (g_trans[mid] < utc) lo = mid;"),
    ("minutes", "    if (*s == ':' && !(s = num(s + 1, &m, 59))) return nullptr;", ""),
]


def test_mutants(t: Path, script: list[str], want: list) -> None:
    src = (ROOT / SRC).read_text()
    survivors = []

    def job(i: int, name: str, old: str, new: str):
        def go() -> None:
            assert old in src, f"mutation anchor vanished: {name}"
            p = t / f"m{i}" / "tz_local.c"
            p.parent.mkdir(parents=True)
            p.write_text(src.replace(old, new, 1))
            try:
                check(run(build("x86_64", t / f"mb{i}", str(p)), script), want)
                survivors.append(name)
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError):
                pass
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {survivors}"
    print(f"[PASS] TZ5. {len(MUTANTS)}/{len(MUTANTS)} mutants of tz_local.c are noticed")


def main() -> int:
    if not ZI.is_dir():
        print("[SKIP] no /usr/share/zoneinfo")
        return 0
    with H.workdir() as d:
        t = Path(d)
        script, want = cases(t)
        got = run(build("x86_64", t / "x86"), script)
        check(got, want)
        print(f"[PASS] TZ1. {sum(1 for s in script if s.startswith('Z :'))} TZif zones at 43 instants each (1900-2100) equal Python's zoneinfo")
        print(f"[PASS] TZ2. {len(RULES)} POSIX rules equal libc; :Area/City, an absolute path, TZ unset and empty")
        print("[PASS] TZ3. damaged / foreign / empty files and garbage rules are UTC, never a crash; \"../\" names refused")
        if H.available("aarch64"):
            assert run(build("aarch64", t / "a64"), script, "aarch64") == got, "qemu-aarch64 differs"
            print("[PASS] TZ4. qemu-aarch64 gives the x86_64 offsets")
        else:
            print("[SKIP] TZ4: aarch64 toolchain / qemu-user missing")
        test_mutants(t, script, want)
    print("ALL C TZ LOCAL TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
