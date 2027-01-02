#!/usr/bin/env python3
"""src/fs/dir_fuzzy.c, dir_fuzzy_walk.c and fs_write.c versus the frozen assembly: the scorer on random query/candidate pairs
(case folding, boundary and consecutive bonuses, the 64-bit match mask), the bounded tree collector on real trees (the same
entries as the asm down to its depth cap 8, and since 3.11.1 all below it, near folders first; .git and dot entries, symlinks, caps, over-long paths) and the atomic file writer (new / existing / refused targets)."""

import os
import random
import stat
import subprocess
from pathlib import Path

import c_harness as H

ROOT = H.ROOT
REFS = ["dir_fuzzy", "dir_fuzzy_walk"]
CLI_C = ["tests/harness/fuzzy_cli.c", "src/fs/dir_fuzzy.c", "src/fs/dir_fuzzy_walk.c", "src/fs/fs_write.c", "src/core/string.c", "src/core/string_path.c",
         "src/core/string_format.c", "src/core/utf8.c", "src/core/memory.c", "src/core/syscall.c", "src/core/try_rt.c", "src/core/mem_prims.c",
         "src/core/tmpfile.c", "src/core/hash.c"]
ENV = {"PATH": os.environ.get("PATH", "")}


def build(t: Path) -> Path:
    objs = []
    for m in REFS:
        o = t / f"{m}_ref.o"
        subprocess.run(["as", "-I", str(ROOT / "include/os/linux/x86_64"), "-I", str(ROOT / "include"),
                        str(ROOT / f"tests/harness/{m}_reference.s"), "-o", str(o)], check=True)
        objs.append(o)
    H.rename_defined_globals(objs, "ref_")
    return H.build("x86_64", t, CLI_C, objs)


def run(exe: Path, *args: str, data: bytes = b"", cwd: str | None = None) -> str:
    res = subprocess.run([str(exe), *args], input=data, capture_output=True, env=ENV, timeout=120, cwd=cwd)
    assert res.returncode == 0, res.stderr
    return res.stdout.decode("utf-8", "replace")


def test_score(exe: Path) -> None:
    rng = random.Random(11)
    alpha = "abcABC/_-. xyzXYZ12"
    lines = []
    for _ in range(30000):
        cand = "".join(rng.choice(alpha) for _ in range(rng.choice([0, 1, 3, 8, 20, 70, 130])))
        if rng.random() < 0.6 and cand:                              # a subsequence of the candidate: mostly matches
            q = "".join(ch for ch in cand if rng.random() < 0.4)
            q = q.swapcase() if rng.random() < 0.3 else q
        else:
            q = "".join(rng.choice(alpha) for _ in range(rng.randrange(0, 6)))
        lines.append(f"{q}\t{cand}\n")
    lines += ["\t\n", "\tabc\n", "a\t\n", "ABC\tabc\n", "abc\tA_B-C\n", "x\t" + "a" * 70 + "x\n"]
    out = run(exe, "score", data="".join(lines).encode()).splitlines()
    assert len(out) == len(lines) and not any("MISMATCH" in o for o in out)
    bad = [(l, o) for l, o in zip(lines, out) if o.split()[:3] != o.split()[3:]]
    assert not bad, bad[:3]
    scores = [int(o.split()[0]) for o in out]
    assert sum(s > 0 for s in scores) > 5000 and sum(s < 0 for s in scores) > 3000, "the generator must produce matches and misses"
    assert any(o.split()[2] == "0" and o.split()[1] != "0" for o in out), "masks with high bits are exercised"
    for q, c, ok, mask in (("жук", "ЖУК.md", 1, 7), ("ЇЖ", "a/їж", 1, 12), ("é", "xÉ", 1, 2), ("щ", "Ш", 0, 0), ("md", "Жук.md", 1, 48)):       # letters, not bytes
        o = run(exe, "score", data=f"{q}\t{c}\n".encode()).split()[3:]
        assert (int(o[0]) > 0) == bool(ok) and int(o[1]) == mask, (q, c, o)
    print(f"[PASS] FZ1. fuzzy_score + match mask identical to the asm on {len(lines)} random pairs")


def make_tree(t: Path, rng: random.Random) -> Path:
    root = t / "tree"
    root.mkdir()
    for n in ("a.txt", "B_c.md", "é.txt", "x y", ".hidden", "Жук.md"):
        (root / n).write_text("x")
    (root / ".git").mkdir()
    (root / ".git" / "config").write_text("x")
    (root / "src").mkdir()
    (root / "src" / ".git").mkdir()
    (root / "src" / ".gitignore").write_text("x")                 # prefix of .git is not .git
    (root / "src" / "mod").mkdir()
    for i in range(6):
        (root / "src" / "mod" / f"f{i}.c").write_text("x")
    os.symlink("src", root / "link_dir")
    os.symlink("a.txt", root / "link_file")
    os.mkfifo(root / "fifo")
    cur = root / "deep"
    for i in range(12):                                           # deeper than FUZZY_MAX_DEPTH (8)
        cur.mkdir()
        (cur / f"d{i}.txt").write_text("x")
        cur = cur / f"n{i}"
    (root / "wide").mkdir()
    for i in range(300):
        (root / "wide" / f"w{i:03d}_{rng.randrange(1000)}.txt").write_text("x")
    (root / "empty").mkdir()
    return root


def listing(exe: Path, impl: str, root: str, cap: int = 1 << 20, mx: int = 20000) -> tuple[list[str], bool]:
    out = run(exe, "list", impl, root, str(cap), str(mx)).splitlines()
    return (out, False) if impl == "ref" else (out[1:], out[0] == "cut=1")


def same_entries(exe: Path, root: str) -> list[str]:
    """Everything is there, near folders first; down to the depth cap of the asm the entries are the same."""
    ref, _ = listing(exe, "ref", root)
    got, cut = listing(exe, "c", root)
    depth = [l.count("/") for l in got]
    assert not cut and depth == sorted(depth), got[:10]
    assert sorted(ref) == sorted(l for l, d in zip(got, depth) if d < 8), (root, set(ref) ^ set(got))
    return got


def test_collect(exe: Path, t: Path) -> None:
    root = make_tree(t, random.Random(12))
    for r in (root, root / "src", root / "empty", root / "deep", root / "link_dir", root / "a.txt", t / "missing"):
        same_entries(exe, str(r))
    got = same_entries(exe, str(root))
    paths = [l.split(" ", 1)[1] for l in got]
    assert ".git" not in paths and ".git/config" not in paths and "src/.git" not in paths, "the .git directory is skipped"
    assert "src/.gitignore" in paths and ".hidden" in paths and "link_dir" in paths and "link_dir/mod" not in paths, paths[:20]
    assert "deep/" + "/".join(f"n{i}" for i in range(11)) + "/d11.txt" in paths, "no depth cap"
    steps, cut, *slow = run(exe, "list", "slow", str(root), str(1 << 20), "20000").splitlines()
    assert slow == got and cut == "cut=0" and int(steps[6:]) > 2 * sum(l[0] == "1" for l in got), (steps, cut, len(slow))
    for cap, mx in ((1 << 20, 300), (1 << 20, 7), (1 << 20, 1), (1 << 20, 0), (200, 1000), (40, 1000), (1, 1000), (0, 1000)):
        part, cut = listing(exe, "c", str(root), cap, mx)
        assert cut and part == got[:len(part)] and len(part) <= mx and sum(len(p.encode()) - 1 for p in part) <= cap, (cap, mx, len(part))
        assert cap < 1000 or len(part) == mx, (cap, mx, len(part))
    print("[PASS] FZ2. fuzzy_walk, at once and in small steps: the entries of the asm and all deeper ones, near folders first (.git, symlinks); pool and item caps are told")


def test_long_paths(exe: Path, t: Path) -> None:
    deep = t / "longroot"
    deep.mkdir()
    cwd = os.getcwd()
    try:
        os.chdir(deep)
        for _ in range(19):
            os.mkdir("d" * 200)
            os.chdir("d" * 200)
        base = os.getcwd()
        for name in ("s" * 200, "s" * 60, "x"):
            os.mkdir(name)
            Path(name, "f.txt").write_text("x")
            Path(name, "g" * 150).write_text("x")
    finally:
        os.chdir(cwd)
    assert len(base) > 3700
    assert same_entries(exe, base), "entries are still collected below the long root"
    for extra in range(0, 400, 37):                               # push the root length across the PATH_MAX join limits
        same_entries(exe, base + "/" + "z" * extra)
    print("[PASS] FZ3. over-long roots: dfc_join limits and skipped entries identical to the asm")


def test_write(exe: Path, t: Path) -> None:
    rng = random.Random(13)
    big = bytes(rng.randrange(256) for _ in range(300000))
    for impl_i, impl in enumerate(("ref", "c")):
        d = t / f"w_{impl}"
        d.mkdir()
        results = {}
        (d / "exist.txt").write_text("old")
        os.chmod(d / "exist.txt", 0o640)
        (d / "exe.sh").write_text("old")
        os.chmod(d / "exe.sh", 0o755)
        os.symlink("exist.txt", d / "link")
        (d / "sub").mkdir()
        os.mkfifo(d / "fifo")
        cases = [("new.txt", b"hello"), ("exist.txt", b"replaced"), ("exe.sh", big), ("empty.bin", b""), ("link", b"x"), ("sub", b"x"), ("fifo", b"x"),
                 ("no/such/dir/f", b"x"), ("n" * 250, b"long")]
        for name, data in cases:
            r = run(exe, "write", impl, str(d / name), data=data).strip()
            p = d / name
            info = None
            if p.is_file() and not p.is_symlink():
                info = (p.read_bytes() == data, stat.S_IMODE(p.stat().st_mode) if name in ("exist.txt", "exe.sh") else 0)
            results[name] = (r, info)
        assert not [f for f in os.listdir(d) if ".tmp." in f], f"{impl}: temp files left behind"
        assert (d / "link").is_symlink() and (d / "exist.txt").read_text() in ("old", "replaced")
        if impl_i == 0:
            first = results
        else:
            assert results == first, (first, results)
    assert first["new.txt"] == ("0", (True, 0)) and first["exist.txt"] == ("0", (True, 0o640)) and first["exe.sh"][1] == (True, 0o755), first
    assert first["link"][0] == "-1" and first["sub"][0] == "-1" and first["fifo"][0] == "-1" and first["no/such/dir/f"][0] == "-1", first
    print("[PASS] FZ4. fs_write_file: new/existing/mode-preserving writes and refused targets identical to the asm, no .tmp left")


def main() -> None:
    with H.workdir() as d:
        t = Path(d)
        exe = build(t)
        test_score(exe)
        test_collect(exe, t)
        test_long_paths(exe, t)
        test_write(exe, t)
    print("ALL C DIR FUZZY TESTS PASSED.")


if __name__ == "__main__":
    main()
