#!/usr/bin/env python3
"""src/fs/text_diff.c (Myers in linear space) and src/fs/text_diff_file.c against `diff --minimal`.

TD1 random and edited texts: applying the hunks to the first file gives the second, and no fewer changed lines are possible (as diff --minimal says)
TD2 the rows side by side go through every line of both files once, in order; equal rows hold equal lines
TD3 identical, empty, binary files, a last line without '\\n', CRLF, a folder, a missing file, too large, too many lines, too different: all or nothing
TD4 an allocation that fails at any place gives -ENOMEM and leaks nothing
TD5 100 000 lines with 2 000 edits in reasonable time;  TD6 qemu-aarch64 gives the x86_64 output;  TD7 mutation check
"""

import random
import subprocess
import sys
import time
from pathlib import Path

import c_harness as H

ROOT = H.ROOT
SRCS = {"TD_SRC": "src/fs/text_diff.c", "TDF_SRC": "src/fs/text_diff_file.c"}
CORE = ["src/core/memory.c", "src/core/mem_prims.c", "src/core/string.c"]
OK, SAME, BINARY, TOO_BIG, TOO_FAR = range(5)
ENOENT, ENOMEM, EINVAL = -2, -12, -22


def build(arch: str, t: Path, ovr: dict[str, str] | None = None) -> Path:
    t.mkdir(parents=True, exist_ok=True)
    paths = {k: str(ROOT / v) for k, v in SRCS.items()} | (ovr or {})
    return H.build(arch, t, ["tests/harness/text_diff_cli.c", *CORE], cflags=["-I", str(ROOT / "tests/harness"), *[f'-D{k}="{v}"' for k, v in paths.items()]])


def run(exe: Path, script: list[str], arch: str = "x86_64", timeout: int = 60) -> str:
    res = H.run(arch, exe, [], ("\n".join(script) + "\n").encode(), timeout=timeout)
    assert res.returncode == 0, (res.returncode, res.stderr[-300:])
    return res.stdout.decode()


def mutate(rng: random.Random, lines: list[bytes], edits: int) -> list[bytes]:
    out = list(lines)
    for _ in range(edits):
        i, kind = rng.randrange(len(out) + 1), rng.randrange(4)
        if kind == 0:
            out.insert(i, b"new %d\n" % rng.randrange(1000))
        elif kind == 1 and i < len(out):
            del out[i]
        elif kind == 2 and i < len(out):
            out[i] = b"changed %d\n" % rng.randrange(1000)
        else:                                                      # a block moves
            j = min(len(out), i + rng.randrange(1, 6))
            part = out[i:j]
            del out[i:j]
            k = rng.randrange(len(out) + 1)
            out[k:k] = part
    return out


def cases(t: Path, count: int) -> list[tuple[Path, Path]]:
    rng, res = random.Random(20261223), []
    for i in range(count):
        kind = i % 4
        if kind == 0:                                              # a small alphabet: many equal lines, many optimal paths
            a, b = ([rng.choice([b"a\n", b"b\n", b"c\n"]) for _ in range(rng.randrange(0, 40))] for _ in range(2))
        elif kind == 1:
            a = [b"line %d\n" % rng.randrange(30) for _ in range(rng.randrange(1, 120))]
            b = mutate(rng, a, rng.randrange(1, 12))
        elif kind == 2:                                            # nothing in common, or almost
            a, b = [b"x%d\n" % k for k in range(rng.randrange(0, 20))], [b"y%d\n" % k for k in range(rng.randrange(1, 20))]
            if rng.random() < 0.5:
                b.insert(rng.randrange(len(b)), b"x3\n")
        else:
            a = [b"%d %s\n" % (k % 50, b"long " * rng.randrange(0, 9)) for k in range(rng.randrange(1, 300))]
            b = mutate(rng, a, rng.randrange(1, 60))
        pa, pb = t / f"a{i}", t / f"b{i}"
        ta, tb = b"".join(a), b"".join(b)
        if rng.random() < 0.2:
            ta = ta[:-1]
        if rng.random() < 0.2:
            tb = tb[:-1]
        pa.write_bytes(ta)
        pb.write_bytes(tb)
        res.append((pa, pb))
    return res


def edits_of_diff(a: Path, b: Path) -> int:
    out = subprocess.run(["diff", "--minimal", "-a", str(a), str(b)], capture_output=True).stdout
    return sum(ln[:2] in (b"< ", b"> ") for ln in out.split(b"\n"))


def check(out: str, pairs: list[tuple[Path, Path]], want: list[int]) -> None:
    blocks = out.split("F r=")[1:]
    assert len(blocks) == len(pairs), (len(blocks), len(pairs))
    for (pa, pb), minimal, blk in zip(pairs, want, blocks):
        lines = blk.splitlines()
        a, b = pa.read_bytes().splitlines(keepends=True), pb.read_bytes().splitlines(keepends=True)
        if a == b:
            assert lines[0].startswith(f"{SAME} "), (pa, lines[0])
            continue
        assert lines[0].startswith(f"{OK} ") and lines[-1] == "R ok", (pa, lines[0], lines[-1])
        got, at, changed = [], 0, 0
        for ln in lines[1:-1]:
            ha, an, hb, bn, _ = map(int, ln[2:].split())
            assert ha >= at and an + bn > 0, (pa, ln)
            got += a[at:ha]
            assert len(got) == hb, (pa, ln)
            got += b[hb:hb + bn]
            at, changed = ha + an, changed + an + bn
        assert got + a[at:] == b, f"{pa}: the hunks do not give the second file"
        assert changed == minimal, f"{pa}: {changed} changed lines, diff --minimal has {minimal}"


def line_hash(data: bytes) -> int:
    """the hash of text_diff.c for a line shorter than 8 bytes"""
    m = (1 << 64) - 1
    h = len(data) * 0x9E3779B97F4A7C15 & m
    for ch in data:
        h = (h ^ ch) * 0x100000001B3 & m
    return (h * 0xC4CEB9FE1A85EC53 & m) >> 32


def collision() -> tuple[bytes, bytes]:
    """two different lines with one hash"""
    seen: dict[int, bytes] = {}
    for i in range(1 << 22):
        line = b"%x\n" % (i * 7919 & 0xFFFFFF)
        other = seen.setdefault(line_hash(line), line)
        if other != line:
            return other, line
    raise AssertionError("no collision: line_hash differs from text_diff.c?")


def special(exe: Path, t: Path, arch: str = "x86_64") -> str:
    d = t / "special"
    d.mkdir(exist_ok=True)
    (d / "dir").mkdir(exist_ok=True)
    big = 1 << 26
    h1, h2 = COLLISION
    at = next(i for i in range(8) if h1[i] != h2[i])
    files = {"e": b"", "t": b"one\ntwo\n", "n": b"one\ntwo", "c": b"one\r\ntwo\n", "b1": b"ab\0c" * 3000, "b2": b"ab\0c" * 2999 + b"ab\0d", "b3": b"ab\0c" * 3001,
             "h1": h1, "h2": h2, "nl": b"\n" * ((1 << 20) + 1), "nl1": b"\n" * (1 << 20)}
    for name, data in files.items():
        (d / name).write_bytes(data)
    for name, size in (("huge", big + 1), ("full", big)):
        with open(d / name, "wb") as f:
            f.truncate(size)
    rng = random.Random(7)
    for name in ("far1", "far2"):                                  # both have every line, in an order of its own
        (d / name).write_bytes(b"".join(b"%d\n" % k for k in rng.sample(range(60000), 60000)))
    steps = [("h1", "h2", f"{OK} where={at} rows=1|0 1 0 1 0"), ("e", "e", f"{SAME} where=0"), ("t", "t", f"{SAME} where=8"), ("e", "t", f"{OK} where=0 rows=2|0 0 0 2 0"), ("t", "e", f"{OK} where=0 rows=2|0 2 0 0 0"),
             ("t", "n", f"{OK} where=7 rows=2|1 1 1 1 1"), ("t", "c", f"{OK} where=3 rows=2|0 1 0 1 0"), ("b1", "b2", f"{BINARY} where=11999"),
             ("b1", "b3", f"{BINARY} where=12000"), ("b3", "b1", f"{BINARY} where=12000"), ("b1", "b1", f"{SAME} where=12000"), ("t", "b1", f"{BINARY} where=0"),
             ("dir", "t", f"{EINVAL} "), ("t", "dir", f"{EINVAL} "), ("none", "t", f"{ENOENT} "), ("huge", "t", f"{TOO_BIG} "), ("t", "huge", f"{TOO_BIG} "),
             ("full", "t", f"{BINARY} where=0"), ("nl", "t", f"{TOO_BIG} "), ("nl1", "t", f"{OK} "), ("far1", "far2", f"{TOO_FAR} ")]
    out = run(exe, [f"F {d / a} {d / b}" for a, b, _ in steps] + ["L"], arch, 120)
    for (a, b, want), blk in zip(steps, out.split("F r=")[1:], strict=True):
        head, _, hunk = want.partition("|")
        assert blk.startswith(head), (a, b, blk[:80], want)
        assert not hunk or f"\nH {hunk}\nR ok\n" in blk, (a, b, blk[:200], want)
    assert out.endswith("L 0\n"), out[-20:]
    return out


def oom(exe: Path, pair: tuple[Path, Path]) -> None:
    out = run(exe, [ln for k in range(1, 15) for ln in (f"O {k}", f"F {pair[0]} {pair[1]}", "L")])
    codes = [ln.split()[1][2:] for ln in out.splitlines() if ln.startswith("F")]
    assert codes == [str(ENOMEM)] * 13 + ["0"], codes
    assert out.count("L 0\n") == 14, out[-200:]


COLLISION = collision()
MUTANTS = [
    ("TD_SRC", "last line", "+ (s->p[s->len - 1] != '\\n')", ""),
    ("TD_SRC", "hash only", " && k->len == len && !os_mem_cmp_fast(k->p, p, len)", " && 1"),
    ("TD_SRC", "lines not set aside", "c->chg[k][i] = 1;\n                continue;", "continue;"),
    ("TD_SRC", "greedy choice", "from = lo < hi ? hi : lo + 1", "from = lo < hi ? lo + 1 : lo + 1"),
    ("TD_SRC", "greedy choice back", "from = lo < hi ? lo : hi - 1", "from = lo < hi ? hi - 1 : hi - 1"),
    ("TD_SRC", "overlap forwards", "bd[d] <= x)", "bd[d] < x)"),
    ("TD_SRC", "overlap parity", "bool odd = (fmid - bmid) & 1;", "bool odd = !((fmid - bmid) & 1);"),
    ("TD_SRC", "no suffix", "b.x1--, b.y1--, c->work++;", "break;"),
    ("TD_SRC", "endless work", "while (c->work < DIFF_MAX_WORK) {", "while (c->work < DIFF_MAX_WORK * 64) {"),
    ("TD_SRC", "half a result", "if (!middle(c, b, &x, &y)) return DIFF_TOO_FAR;", "if (!middle(c, b, &x, &y)) continue;"),
    ("TD_SRC", "line limit", "if (n > DIFF_MAX_LINES) return DIFF_TOO_BIG;", ""),
    ("TD_SRC", "rows of a hunk", "row += x.an > x.bn ? x.an : x.bn;", "row += x.an;"),
    ("TD_SRC", "leak", "    mem_free(c.slot);\n", ""),
    ("TDF_SRC", "leak on refusal", "    if (r) text_diff_close(d);\n", ""),
    ("TDF_SRC", "byte limit", "(uint64_t)st.size > DIFF_MAX_BYTES ? DIFF_TOO_BIG : DIFF_OK", "DIFF_OK"),
    ("TDF_SRC", "prefix is equal", "if (*where == d->s[0].len && *where == d->s[1].len)", "if (*where == d->s[0].len)"),
    ("TDF_SRC", "binary second", " || binary(&d->s[1])", ""),
    ("TDF_SRC", "row search", "if (d->h[mid].row <= r) lo", "if (d->h[mid].row < r) lo"),
    ("TDF_SRC", "row after a hunk", "(int64_t)(h->b + h->bn + i - n)", "(int64_t)(h->b + h->an + i - n)"),
]


def test_mutants(t: Path, pairs: list[tuple[Path, Path]], want: list[int]) -> None:
    survivors: list[str] = []

    def job(i: int, key: str, name: str, old: str, new: str):
        def go() -> None:
            src = (ROOT / SRCS[key]).read_text()
            assert src.count(old) == 1, f"mutation anchor: {name}"
            d = t / f"m{i}"
            d.mkdir()
            (d / "m.c").write_text(src.replace(old, new))
            exe = build("x86_64", d, {key: str(d / "m.c")})
            try:
                check(run(exe, [f"F {a} {b}" for a, b in pairs], timeout=20), pairs, want)
                special(exe, d)
                oom(exe, pairs[1])
            except (AssertionError, ValueError, IndexError, subprocess.TimeoutExpired):
                return
            survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {survivors}"
    print(f"[PASS] TD7. {len(MUTANTS)}/{len(MUTANTS)} mutants are noticed")


def main() -> int:
    with H.workdir() as w:
        t = Path(w).resolve()
        exe = build("x86_64", t / "x86")
        pairs = cases(t, 800)
        want: list[int] = [0] * len(pairs)
        H.parallel([lambda k=k: want.__setitem__(slice(k, None, 8), [edits_of_diff(*p) for p in pairs[k::8]]) for k in range(8)])
        script = [f"F {a} {b}" for a, b in pairs]
        out = run(exe, script)
        check(out, pairs, want)
        print(f"[PASS] TD1. {len(pairs)} pairs: the hunks give the second file with as few changed lines as diff --minimal")
        print("[PASS] TD2. every row side by side is right")
        sp = special(exe, t)
        print("[PASS] TD3. identical, empty, binary, unfinished, CRLF, unreadable, too large and too different files")
        oom(exe, pairs[1])
        print("[PASS] TD4. no memory at any of 13 places: -ENOMEM and no leak")
        rng = random.Random(3)
        a = [b"some text of line %d\n" % (k * 7919 % 90000) for k in range(100000)]
        big = (t / "bigA", t / "bigB")
        big[0].write_bytes(b"".join(a))
        big[1].write_bytes(b"".join(mutate(rng, a, 2000)))
        t0 = time.monotonic()
        res = run(exe, [f"F {big[0]} {big[1]}"])
        dt = time.monotonic() - t0
        check(res, [big], [edits_of_diff(*big)])
        assert dt < 5, dt
        print(f"[PASS] TD5. 100000 lines, 2000 edits: {dt:.2f} s")
        if H.available("aarch64"):
            arm = build("aarch64", t / "arm")
            assert run(arm, script[:200], "aarch64") == run(exe, script[:200]) and special(arm, t, "aarch64") == sp, "qemu-aarch64 differs"
            print("[PASS] TD6. qemu-aarch64 gives the x86_64 output")
        else:
            print("[SKIP] TD6: aarch64 toolchain / qemu-user missing")
        test_mutants(t, pairs[:200], want[:200])
    print("ALL C TEXT DIFF TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
