#!/usr/bin/env python3
"""src/fs/drop_stack.c (the list) and src/fs/drop_stack_pane.c (its listing in a DirModel).

DS1 add / remove / rename / clear: order kept, each path once, relative paths and "/" refused, 1024 at most (-ENOSPC), -ENOMEM changes nothing, no leak
DS2 leaving + settle: only entries that were marked and whose files are gone are dropped
DS3 the listing: absolute names, real size and type, a link to a folder, a file that is gone (mode 0), the filter; the folder's path stays
DS4 leaving the listing: a reload or a chdir gives the real folder again (also from the dir cache: the stack is never cached as the folder)
DS5 qemu-aarch64 gives the x86_64 output;  DS6 mutation check
"""

import os
import subprocess
import sys
from pathlib import Path

import c_harness as H

ROOT = H.ROOT
SRCS = {"DS_SRC": "src/fs/drop_stack.c", "DSP_SRC": "src/fs/drop_stack_pane.c"}
CORE = ["src/core/string.c", "src/core/string_path.c", "src/core/utf8.c", "src/core/memory.c", "src/core/mem_prims.c", "src/core/oop_rt.c", "src/core/syscall.c",
        "src/fs/dir_model.c", "src/fs/dir_model_filter.c", "src/fs/dir_model_load.c", "src/fs/dir_model_stream.c", "src/fs/dir_model_stat.c",
        "src/fs/dir_model_select.c", "src/fs/dir_sort.c", "src/fs/dir_sort_radix.c", "src/fs/dir_cache.c", "src/fs/dir_search.c", "src/fs/dir_search_match.c"]
STUB = """#include "duop_fs.h"
int git_refresh(DirModel *m) { (void)m; return 0; }
void git_free_ctx(DirModel *m) { (void)m; }
void arc_free_ctx(DirModel *m) { m->arc_ctx = nullptr; }
"""
EINVAL, ENOSPC, ENOMEM = -22, -28, -12


def build(arch: str, t: Path, srcs: dict[str, str] | None = None) -> Path:
    t.mkdir(parents=True, exist_ok=True)
    (t / "stub.c").write_text(STUB)
    paths = {k: str(ROOT / v) for k, v in SRCS.items()} | (srcs or {})
    uring = t / "pal_uring.o"
    subprocess.run([*H.ARCHS[arch]["as_"], "-I", str(ROOT / f"include/os/linux/{arch}"), "-I", str(ROOT / "include"),
                    str(ROOT / f"src/os/linux/{arch}/pal_uring.s"), "-o", str(uring)], check=True, capture_output=True)
    return H.build(arch, t, ["tests/harness/drop_stack_cli.c", str(t / "stub.c"), *CORE], [uring],
                   cflags=["-I", str(ROOT / "tests/harness"), *[f'-D{k}="{v}"' for k, v in paths.items()]])


def tree(t: Path) -> Path:
    r = t / "tree"
    (r / "d/sub").mkdir(parents=True)
    (r / "e").mkdir()
    (r / "d/f1").write_bytes(b"x" * 100)
    (r / "e/f2").write_bytes(b"y" * 20)
    os.symlink("d", r / "ln")
    for f in ("d/f1", "e/f2"):
        (r / f).chmod(0o644)
    return r


def script(r: Path) -> str:
    return "\n".join([
        "A /a/x", "A /b/y", "A /a/x", "A rel", "A /", "N", "H /b/y", "H /b", "G", "M /a/x /c/z", "G", "M /c/z /b/y", "G", "M /b/y /b/y", "M /none /k", "G",
        "R /b/y", "R /b/y", "N", "L", "A /1", "A /2", "A /3", "A /4", "R /2", "G", "C", "N", "L", "Q 1024", "A /over", "N", "A /q/5", "C", "L",
        "F 1", "A /oom", "N", "A /p", "F 1", "M /p /pp", "G", "M /p /pp", "H /pp", "C", "L",
        f"A {r}/gone1", f"A {r}/gone2", f"A {r}/d/f1", f"V {r}/gone1", f"V {r}/d/f1", "V /none", "S", "G", "C",
        f"D {r}/e", f"A {r}/e/f2", f"A {r}/d/f1", f"A {r}/d/sub", f"A {r}/ln", f"A {r}/gone", "P", "P f1", f"Y {r}/d", f"Y {r}/e", "P", "X", "P", f"Y {r}/e", "C", "L",
    ]) + "\n"


def run(exe: Path, r: Path, arch: str = "x86_64") -> list[str]:
    res = H.run(arch, exe, [], script(r).encode(), timeout=60)
    assert res.returncode == 0, res.stderr[-300:]
    return [ln.replace(str(r), "@") for ln in res.stdout.decode().splitlines()]


def check(out: list[str], quiet: bool = False) -> None:
    say = (lambda *_: None) if quiet else print
    cut = next(i for i, ln in enumerate(out) if ln.startswith("P r="))
    want = ["A 1", "A 1", "A 0", f"A {EINVAL}", f"A {EINVAL}", "N 2", "H 1", "H 0", "G /a/x", "G /b/y", "G /c/z", "G /b/y", "G /b/y", "G /b/y",
            "R 1", "R 0", "N 0", "L 0", "A 1", "A 1", "A 1", "A 1", "R 1", "G /1", "G /3", "G /4", "N 0", "L 0", "Q 1024", f"A {ENOSPC}", "N 1024", "A 0", "L 0",
            f"A {ENOMEM}", "N 0", "A 1", "G /p", "H 1", "L 0", "A 1", "A 1", "A 1", "G @/gone2", "G @/d/f1", *["A 1"] * 5]
    assert out[:cut] == want, [(a, b) for a, b in zip(out, want) if a != b][:4] or (len(out[:cut]), len(want))
    say("[PASS] DS1. add, remove, rename and clear: order kept, no duplicates, 1024 at most, an allocation failure changes nothing, no leak")
    say("[PASS] DS2. settle drops only the leaving entries whose files are gone")
    heads = [i for i, ln in enumerate(out) if ln.startswith("P r=")]
    first = out[heads[0]:heads[1]]
    assert first[0] == "P r=0 mode=4 count=6 dirs=2 files=3 bytes=121 ino=0 path=@/e", first[0]
    got = {p: (int(f), int(m), int(w)) for f, m, w, p in (ln[2:].split(" ") for ln in first[1:])}
    assert set(got) == {"@/e/..", "@/e/f2", "@/d/f1", "@/d/sub", "@/ln", "@/gone"}, got
    kinds = {p: m & 0o170000 for p, (_, m, _) in got.items()}
    assert kinds["@/gone"] == 0 and got["@/d/f1"][1] == 0o100644 and kinds["@/d/sub"] == 0o040000 and kinds["@/ln"] == 0o120000, got
    assert got["@/d/f1"][2] - got["@/gone"][2] == len("/d/f1") - len("/gone"), got
    second = out[heads[1]:heads[1] + 3]
    assert "count=2" in second[0] and second[2].endswith("@/d/f1"), second
    say("[PASS] DS3. the listing: absolute names, types and sizes, a link to a folder, a missing file, the filter; the real path stays")
    rest = [ln for ln in out[heads[1]:] if ln[0] in "XYL"]
    assert rest == ["Y r=0 mode=0 count=3", "Y r=0 mode=0 count=2", "X mode=0 count=2", "Y r=0 mode=0 count=2", "L 0"], rest
    say("[PASS] DS4. a reload or a chdir gives the folder itself again; the stack is never cached under its path")


MUTANTS = [
    ("DS_SRC", "duplicates", "    if (find(path) < g_count) return 0;\n", ""),
    ("DS_SRC", "no limit", "    if (g_count >= DROP_STACK_MAX) return -ENOSPC;\n", "    if (g_count >= DROP_STACK_MAX) return 1;\n"),
    ("DS_SRC", "relative accepted", "path[0] != '/' || !path[1]", "!path[1]"),
    ("DS_SRC", "root accepted", "path[0] != '/' || !path[1]", "path[0] != '/'"),
    ("DS_SRC", "drop leaks", "    mem_free(g_items[i].path);\n    for", "    for"),
    ("DS_SRC", "drop order", "g_items[i] = g_items[i + 1];", "g_items[i] = g_items[g_count];"),
    ("DS_SRC", "rename onto another", "        if (str_cmp(from, to)) drop_at(i);\n", ""),
    ("DS_SRC", "rename to itself", "        if (str_cmp(from, to)) drop_at(i);", "        drop_at(i);"),
    ("DS_SRC", "settle all gone", "        if (!g_items[i].leaving) continue;\n", ""),
    ("DS_SRC", "settle present", "if (r == -ENOENT || r == -ENOTDIR) drop_at(i);", "drop_at(i);"),
    ("DS_SRC", "rename hash", "(Item){p, hash_of(to), false}", "(Item){p, 0, false}"),
    ("DSP_SRC", "cached", "    m->dir_ino = 0; ", "    "),
    ("DSP_SRC", "missing left out", "< 0) st = (FileStat){};", "< 0) continue;"),
    ("DSP_SRC", "link to a folder", "mark_link_dir(m, e);", "(void)e;"),
    ("DSP_SRC", "no parent", "ds_append_parent(m) < 0 ? -ENOMEM : 0", "0"),
    ("DSP_SRC", "filter ignored", "    DirModel_apply_filter(m); ", "    "),
    ("DSP_SRC", "rows kept", "m->count = m->raw_count = m->name_used", "m->count = m->name_used"),
]


def test_mutants(t: Path, r: Path) -> None:
    survivors: list[str] = []

    def job(i: int, key: str, name: str, old: str, new: str):
        def go() -> None:
            src = (ROOT / SRCS[key]).read_text()
            assert old in src, f"mutation anchor vanished: {name}"
            p = t / f"m{i}.c"
            p.write_text(src.replace(old, new, 1))
            try:
                check(run(build("x86_64", t / f"mb{i}", {key: str(p)}), r), quiet=True)
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError, StopIteration, KeyError, IndexError, ValueError):
                return
            survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {survivors}"
    print(f"[PASS] DS6. {len(MUTANTS)}/{len(MUTANTS)} mutants of the drop stack are noticed")


def main() -> int:
    with H.workdir() as d:
        t = Path(d).resolve()
        r = tree(t)
        out = run(build("x86_64", t / "x86"), r)
        check(out)
        if H.available("aarch64"):
            assert run(build("aarch64", t / "a64"), r, "aarch64") == out, "qemu-aarch64 differs"
            print("[PASS] DS5. qemu-aarch64 gives the x86_64 output")
        else:
            print("[SKIP] DS5: aarch64 toolchain / qemu-user missing")
        test_mutants(t, r)
    print("ALL C DROP STACK TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
