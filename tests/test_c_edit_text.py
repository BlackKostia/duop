#!/usr/bin/env python3
"""The text of the editor, src/core/edit_text.c and edit_find.c, against a plain string with a list of its versions.

ET1 random changes, undo, redo and saving: the text, its newlines, places of lines and "changed" are right after every step
ET2 typing is one step until something else happens; joined steps are undone together
ET3 texts of several pieces (64 KiB each), changes across their borders
ET4 finding forwards, backwards, in any case of Latin and Cyrillic, over the border of the window; replacing all
ET5 no memory at any moment: the text is as it was and the undo still works
ET6 the same on aarch64 (qemu)
ET7 mutation check
"""

import random
import shutil
import tempfile
from pathlib import Path

import c_harness as H

ROOT = H.ROOT
SRCS = ["src/core/edit_text.c", "src/core/edit_find.c"]
CORE = ["src/core/oop_rt.c", "src/core/string.c", "src/core/string_format.c", "src/core/utf8.c", "src/core/memory.c", "src/core/syscall.c",
        "src/core/mem_prims.c", "src/core/string_path.c"]
WORDS = ["a", "b", "\n", "\n\n", "x\ny", "жук", "Жук", "line one\nline two\n", "\r\n", "\\", " ", "0123456789" * 3, "aa", "ab", "éÉ", "漢"]


def esc(s: str) -> str:
    return s.replace("\\", "\\\\").replace("\n", "\\n").replace("\r", "\\r")


def build(arch: str, t: Path, src: Path = ROOT / "src/core") -> Path:
    t.mkdir(parents=True, exist_ok=True)
    return H.build(arch, t, ["tests/harness/edit_text_cli.c", *CORE], [], cflags=["-I", str(ROOT / "tests/harness"), "-I", str(ROOT / "build"), "-I", str(src)])


class Model:
    """what the text has to be: bytes, and the steps as (at, removed, added, joined)"""

    def __init__(self, text: str):
        self.b, self.steps, self.at, self.saved, self.sealed = text.encode(), [], 0, 0, False
        self.script, self.want = [f"N {esc(text)}"], []
        self.tell("")

    def tell(self, head: str) -> None:
        self.want.append(f"{head}{len(self.b)} {self.b.count(10)} {int(self.saved != self.at)} {esc(self.b.decode('utf-8', 'replace'))}")

    def put(self, at: int, rem: int, s: str, joined: bool = False) -> None:
        new, old = s.encode(), self.b[at:at + rem]
        self.script.append(f"R {at} {rem} {int(joined)} {esc(s)}")
        if new or old:
            del self.steps[self.at:]
            if self.saved > self.at:
                self.saved = -1
            last = self.steps[-1] if self.steps else None
            if last and not self.sealed and not joined and not old and last[2] and last[0] + len(last[2]) == at:
                last[2] += new
            else:
                self.steps.append([at, old, new, joined])
                self.at += 1
            self.b = self.b[:at] + new + self.b[at + rem:]
            self.sealed = False
        self.tell("ok ")

    def seal(self) -> None:
        self.script.append("S ")
        self.sealed = True

    def save(self) -> None:
        self.script.append("V ")
        self.saved, self.sealed = self.at, True

    def undo(self) -> None:
        self.script.append("U ")
        self.sealed, ok, pos = True, "no", 0
        while self.at:
            at, old, new, joined = self.steps[self.at - 1]
            self.b = self.b[:at] + old + self.b[at + len(new):]
            self.at -= 1
            ok, pos = "ok", at + len(old)
            if not joined:
                break
        self.tell(f"{ok} {pos} ")

    def redo(self) -> None:
        self.script.append("Y ")
        self.sealed, ok, pos = True, "no", 0
        while self.at < len(self.steps) and (ok == "no" or self.steps[self.at][3]):
            at, old, new, _ = self.steps[self.at]
            self.b = self.b[:at] + new + self.b[at + len(old):]
            self.at += 1
            ok, pos = "ok", at + len(new)
        self.tell(f"{ok} {pos} ")

    def places(self, rng: random.Random) -> None:
        at, line = rng.randint(0, len(self.b)), rng.randint(0, self.b.count(10) + 2)
        end = self.b.find(b"\n", at)
        self.script += [f"E {at}", f"L {line}"]
        self.want.append(f"{self.b[:at].count(10)} {end if end >= 0 else len(self.b)} ")
        parts = self.b.split(b"\n")
        self.want.append(f"{sum(len(x) + 1 for x in parts[:line]) if line < len(parts) else len(self.b)} ")

    def check(self, arch: str, exe: Path) -> None:
        r = H.run_impl(arch, exe, "c", stdin=("\n".join(self.script) + "\n").encode())
        assert r.returncode == 0, (r.returncode, r.stderr[-300:])
        got = r.stdout.decode("utf-8", "replace").split("\n")[:-1]
        for i, (g, w) in enumerate(zip(got, self.want)):
            assert g == w, (i, g[:200], w[:200])
        assert len(got) == len(self.want)


def cut_at(rng: random.Random, b: bytes) -> int:
    """a place between two characters"""
    at = rng.randint(0, len(b))
    while at < len(b) and b[at] & 0xC0 == 0x80:
        at += 1
    return at


def test_random(arch: str, exe: Path, rounds: int) -> None:
    for seed in range(rounds):
        rng = random.Random(seed)
        m = Model("".join(rng.choices(WORDS, k=rng.choice([0, 3, 40]))))
        near = 0
        for _ in range(60):
            k = rng.random()
            if k < 0.35:                                               # typing on, or somewhere else
                near = near if rng.random() < 0.7 and near <= len(m.b) and (near == len(m.b) or m.b[near] & 0xC0 != 0x80) else cut_at(rng, m.b)
                s = rng.choice(WORDS)
                m.put(near, 0, s, rng.random() < 0.1)
                near += len(s.encode())
            elif k < 0.6:
                a, b = sorted((cut_at(rng, m.b), cut_at(rng, m.b)))
                if rng.random() < 0.6:
                    b = min(b, a + 1) if m.b[a:a + 1].isascii() else a
                m.put(a, b - a, rng.choice(WORDS + [""] * 12), rng.random() < 0.4)
            elif k < 0.78:
                m.undo()
            elif k < 0.88:
                m.redo()
            elif k < 0.92:
                m.save()
            elif k < 0.95:
                m.seal()
            else:
                m.places(rng)
        for _ in range(70):
            m.undo()
        for _ in range(70):
            m.redo()
        m.check(arch, exe)


def test_steps(arch: str, exe: Path) -> None:
    m = Model("end")
    for i, c in enumerate("typed"):
        m.put(i, 0, c)
    m.undo()
    assert m.b == b"end"
    m.redo()
    m.put(5, 0, "!")
    m.undo()
    assert m.b == b"typedend"
    m.put(4, 1, "")
    m.put(3, 1, "", True)
    m.undo()
    assert m.b == b"typedend"
    m.save()
    m.put(0, 0, "x")
    m.undo()
    m.check(arch, exe)


def test_large(arch: str, exe: Path) -> None:
    rng = random.Random(5)
    m = Model("".join(f"line {i}\n" for i in range(22000)))
    edges = [65536 * i + d for i in range(1, 4) for d in (-1, 0, 1)]
    for e in edges:
        m.put(e, 0, "<>")
        m.put(e - 3, 9, "\n")
        m.places(rng)
    m.put(10, 200000, "")
    m.put(10, 0, "z\n" * 70000)
    m.put(65546, 65536, "w")
    for _ in range(5):
        m.places(rng)
    for _ in range(25):
        m.undo()
    for _ in range(25):
        m.redo()
    m.check(arch, exe)


def low(s: str) -> str:
    return "".join(c.lower() if len(c.lower().encode()) == len(c.encode()) else c for c in s)


def test_find(arch: str, exe: Path) -> None:
    long = "Щука й Їжак " * 6000 + "GOLD" + " ґава" * 9000
    texts = ["", "abc aBc ABC", "жук Жук ЖУК", long, "x" * 65533 + "Жовтий" + "x" * 70000, "aaaa", "É é ×÷ Ґ ґ Є є Ї Я Ё"]
    needles = ["abc", "Abc", "жук", "Жук", "gold", "GOLD", "їжак", "ґава", "жовтий", "aa", "нема", "é", "×", "÷", "ґ", "є", "ї", "я", "ё", "Ґ", "k й"]
    script, want = [], []
    for t in texts:
        script.append(f"N {esc(t)}")
        want.append(None)
        for n in needles:
            hay, nb = (low(t) if low(n) == n else t).encode(), n.encode()
            assert len(hay) == len(t.encode())
            for at in {0, 1, 5, len(hay) // 2, max(len(hay) - 3, 0), len(hay)}:
                script += [f"F {at} {n}", f"B {at} {n}"]
                f, b = hay.find(nb, at), hay.rfind(nb, 0, max(at + len(nb) - 1, 0)) if at else -1
                want += [f"{f} " if f >= 0 else "- ", f"{b} " if b >= 0 else "- "]
    for t, n, w in (("one two one", "one", "1"), ("aaa", "a", "aa"), ("Їжак і їжак", "їжак", "їжаки"), ("abab", "ab", ""), ("abc", "x", "y"), (long, "й", "\n"), ("a.b.c", ".", "\\")):
        script += [f"N {esc(t)}", f"A 0 {esc(n)}|{esc(w)}", "U ", "Y "]
        k, new = low(t).count(n), "".join(p for p in splice(t, n, w))
        show = lambda s, dirty: f"{len(s.encode())} {s.count(chr(10))} {dirty} {esc(s)}"
        end = len(new.encode()) - len(t.encode()) + (low(t).rfind(n) + len(n) if k else 0) if t.isascii() else None
        want += [None, f"ok {k} " + show(new, int(k > 0)), None, None if end is None or not k else f"ok {end} " + show(new, 1)]
    r = H.run_impl(arch, exe, "c", stdin=("\n".join(script) + "\n").encode())
    got = r.stdout.decode().split("\n")[:-1]
    assert r.returncode == 0 and len(got) == len(want), (r.returncode, len(got), len(want))
    for i, (g, w) in enumerate(zip(got, want)):
        assert w is None or g == w, (i, script[i][:80], g[:120], w[:120])


def splice(t: str, n: str, w: str):
    at, l = 0, low(t)
    while (i := l.find(n, at)) >= 0:
        yield t[at:i] + w
        at = i + len(n)
    yield t[at:]


def test_memory(arch: str, exe: Path) -> None:
    """the n-th allocation of each change fails"""
    big = "q" * 100
    for nth in range(12):
        script = ["N " + "start\\n" * 30, "R 3 0 0 one", "U ", f"M {nth}", f"R 5 9 0 {big * 700}", "M 99999", "Y ", "U ", "U ", f"M {nth}", "A 0 s|" + "t" * 200, "M 99999", "U ", "U "]
        out = H.run_impl(arch, exe, "c", stdin=("\n".join(script) + "\n").encode()).stdout.decode().split("\n")[:-1]
        first = out[0].split(" ", 3)[3]
        assert len(out) == 10, len(out)
        assert out[3].startswith("memory") == (first in out[3]), (nth, out[3][:200])
        for i in (2, 5, 6, 8, 9):
            assert out[i].split(" ")[-1] == first, (nth, i, out[i][:200])
        if out[7].startswith("memory"):
            assert out[7].endswith(first), (nth, out[7][:200])


def test_table(arch: str, exe: Path) -> None:
    """many small pieces: the table itself cannot grow"""
    for n in range(25, 40):
        for nth in range(4):
            script = ["N " + "." * 200] + [f"R {3 * i + 1} 0 0 +" for i in range(n)] + (["U ", "Y "] if n % 2 else []) + [f"M {nth}", "R 170 0 0 #", "M 99999", "R 171 0 0 @"]
            out = H.run_impl(arch, exe, "c", stdin=("\n".join(script) + "\n").encode()).stdout.decode().split("\n")[:-1]
            before, tried, then = (x.split(" ")[-1] for x in out[-3:])
            assert tried == (before if out[-2].startswith("memory") else before[:170] + "#" + before[170:]), (n, nth)
            assert then == tried[:171] + "@" + tried[171:], (n, nth)


def every(arch: str, exe: Path, rounds: int) -> None:
    test_random(arch, exe, rounds)
    test_steps(arch, exe)
    test_large(arch, exe)
    test_find(arch, exe)
    test_memory(arch, exe)
    test_table(arch, exe)


MUTANTS = [
    ("edit_text.c", "if (t->saved != SIZE_MAX && t->saved > t->step_at) t->saved = SIZE_MAX;", ""),
    ("edit_text.c", "if (!s->joined) break;", "break;"),
    ("edit_text.c", "(!any || t->step[t->step_at].joined)", "!any"),
    ("edit_text.c", "a->off + a->len == b->off", "true"),
    ("edit_text.c", "t->hint_at -= a;", ""),
    ("edit_text.c", "while (s > at) s -= t->p[--i].len;", "if (s > at) s = 0, i = 0;"),
    ("edit_text.c", "t->lines -= lines;", ""),
    ("edit_text.c", "|| !room(&t->p, &t->cap, t->n + k + 2, sizeof *t->p)) return", ") return"),
    ("edit_text.c", "&& !t->sealed", ""),
    ("edit_text.c", "if (line > t->lines) return t->len;", "if (line > t->lines) return 0;"),
    ("edit_find.c", "f->base + f->got - f->n;", "f->base + f->got;"),
    ("edit_find.c", "if (f->nocase) str_small(f->win, f->got);", ""),                 # the letters themselves: test_c_string.py
    ("edit_find.c", "&& f->base + i < before", ""),
    ("edit_find.c", "first = at = hit;", "first = hit;"),
]
SAME = {"while (s > at) s -= t->p[--i].len;"}                          # slower, not wrong


def test_mutations(t: Path) -> None:
    survivors: list[str] = []

    def go(i: int, name: str, old: str, new: str) -> None:
        d = t / f"m{i}"
        d.mkdir(parents=True)
        for s in SRCS:
            shutil.copy(ROOT / s, d)
        text = (d / name).read_text()
        assert old in text, (name, old)
        (d / name).write_text(text.replace(old, new, 1))
        try:
            every("x86_64", build("x86_64", t / f"b{i}", d), 40)
        except (AssertionError, UnicodeDecodeError, IndexError):
            return
        survivors.append(old)

    H.parallel([lambda i=i, m=m: go(i, *m) for i, m in enumerate(MUTANTS)])
    assert set(survivors) == SAME, survivors
    print(f"[PASS] ET7. {len(MUTANTS) - len(SAME)} mutants noticed")


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="duop_et_") as d:
        t = Path(d)
        every("x86_64", build("x86_64", t / "x"), 400)
        print("[PASS] ET1-ET5. changes, steps, large texts, finding and replacing, no memory")
        if H.available("aarch64"):
            every("aarch64", build("aarch64", t / "a"), 25)
            print("[PASS] ET6. the same on aarch64")
        else:
            print("[SKIP] ET6. no aarch64 toolchain or qemu")
        test_mutations(t)
    print("ALL EDITOR TEXT TESTS PASSED.")


if __name__ == "__main__":
    main()
