#!/usr/bin/env python3
"""tests/c_harness.py shared utilities: version_dir, build_with_refs (renamed oracle next to the C module), snapshot (never reads a
FIFO), mutcheck (reports surviving mutants), diff_impls (one implementation per process, identical output required) and the object
cache of sources outside the repo modules (keyed by the preprocessed text: a sibling header that changes is a new object)."""

import os
import tempfile
from pathlib import Path

import c_harness as H

SCRIPT_C = r'''
#include "script_cli.h"
extern int ref_twice(int);
int twice(int);
int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)envp; (void)auxv;
    bool ref = argc > 1 && !str_cmp(argv[1], "ref");
    char *script = sc_read_all();
    for (char *line; (line = sc_next_line(&script));) {
        uint64_t v;
        sc_hex(line, &v);
        sc_num(ref ? ref_twice((int)v) : twice((int)v));
        sc_put(" ");
        sc_esc(line);
        sc_put("\n");
    }
    sc_flush();
    return 0;
}
'''
REF_S = ".intel_syntax noprefix\n.text\n.global twice\ntwice:\n    lea eax, [rdi + rdi]\n    ret\n"
CORE = ["src/core/string.c", "src/core/string_path.c", "src/core/mem_prims.c", "src/core/syscall.c", "src/core/try_rt.c", "src/core/memory.c", "src/core/utf8.c"]
IMPL_C = "int twice(int v) { return v * 2; }\n"


def test_build_and_diff(t: Path) -> None:
    (t / "ref_twice.s").write_text(REF_S)
    (t / "cli.c").write_text(SCRIPT_C)
    (t / "impl.c").write_text(IMPL_C)
    (t / "bad.c").write_text("int twice(int v) { return v * 2 + (v == 255); }\n")
    harness = ["-I", str(H.ROOT / "tests/harness")]
    (t / "v").mkdir()
    ver = H.version_dir(t / "v")
    assert ".macro DUOP_VER_ASCII\n" in (ver / "version.inc").read_text() and ".macro DUOP_VER_ASCIZ\n" in (ver / "version.inc").read_text() and "DUOP_VERSION" in (ver / "version.h").read_text()
    (t / "ok").mkdir()
    exe = H.build_with_refs("x86_64", t / "ok", [str(t / "cli.c"), str(t / "impl.c"), *CORE], [str(t / "ref_twice.s")], cflags=harness)
    assert H.diff_impls(exe, stdin=b"1\nff\n20\n") == b"2 1\n510 ff\n64 20\n"
    (t / "bad").mkdir()
    exe = H.build_with_refs("x86_64", t / "bad", [str(t / "cli.c"), str(t / "bad.c"), *CORE], [str(t / "ref_twice.s")], cflags=harness)
    try:
        H.diff_impls(exe, stdin=b"1\nff\n")
    except AssertionError as exc:
        assert "differ" in str(exc), exc
    else:
        raise AssertionError("diff_impls missed a differing implementation")
    print("[PASS] HU1. build_with_refs renames the oracle; diff_impls runs one implementation per process and flags a difference")


def test_snapshot(t: Path) -> None:
    root = t / "tree"
    (root / "d").mkdir(parents=True)
    (root / "d" / "f").write_bytes(b"data /tmp/x")
    os.symlink("d/f", root / "ln")
    os.mkfifo(root / "pipe")
    snap = H.snapshot(root, scrub=lambda b: b.replace(b"/tmp/x", b"@"))
    kinds = {rel: kind for rel, kind, *_ in snap}
    assert kinds == {"d": "d", "d/f": "f", "ln": "l", "pipe": "s"}, kinds
    assert dict((r, rest[-1]) for r, _, *rest in snap)["d/f"] == b"data @"
    (root / "d" / "f").write_bytes(b"data2")
    assert H.snapshot(root) != snap
    (root / "d" / "deep" / "x" / "y").mkdir(parents=True)
    full = H.snapshot(root)
    assert H.snapshot(root, skip=("deep",)) == [e for e in full if "/deep/" not in "/" + e[0]], "skip prunes below the named dirs only"
    print("[PASS] HU2. snapshot records files, links and dirs, scrubs content, never opens a FIFO, and prunes skipped dirs like a filter")


def test_mutcheck(t: Path) -> None:
    src = t / "m.c"
    src.write_text("int f(int a) { return a + 1; }\n")
    seen = []
    survivors = H.mutcheck(src, [("a+2", "a + 1", "a + 2"), ("noop-equivalent", "int f", "int  f")],
                           lambda p, i: seen.append(p.read_text()) or "a + 2" in p.read_text(), t)
    assert survivors == ["noop-equivalent"] and len(seen) == 2
    for bad in ([("gone", "zzz", "y")], [("same", "a", "a")]):
        try:
            H.mutcheck(src, bad, lambda p, i: True, t)
        except AssertionError:
            continue
        raise AssertionError(f"mutcheck accepted {bad}")
    print("[PASS] HU3. mutcheck reports survivors and rejects vanished anchors and no-op mutations")


def test_pp_cache(t: Path) -> None:
    """HU4: copies of a source with the same preprocessed text share one cached object; a changed sibling header or -D gives a new one."""
    (t / "cli.c").write_text(SCRIPT_C)
    (t / "ref_twice.s").write_text(REF_S)
    harness, nonce = ["-I", str(H.ROOT / "tests/harness")], os.urandom(6).hex()

    def variant(name: str, k: str, cflags: tuple[str, ...] = ()) -> bytes:
        d = t / name
        d.mkdir()
        (d / "k.h").write_text(f"#define K {k}\n")
        (d / "pp_twice.c").write_text(f'#include "k.h"\nenum {{ RUN_{nonce} }};\nint twice(int v) {{ return v * K; }}\n')    # new keys every run
        exe = H.build_with_refs("x86_64", d, [str(t / "cli.c"), str(d / "pp_twice.c"), *CORE], [str(t / "ref_twice.s")], cflags=[*harness, *cflags])
        return H.run_impl("x86_64", exe, "c", stdin=b"3\n").stdout

    def entries() -> set[str]:
        return {p.name for p in H.OBJ_CACHE.glob("pp_twice_p*.o")}

    assert variant("k2", "2") == b"6 3\n"
    before = entries()
    assert variant("k2b", "2") == b"6 3\n" and entries() == before, "an identical copy compiled again"
    assert variant("k5", "5") == b"15 3\n" and len(entries()) == len(before) + 1, "a changed sibling header reused the old object"
    assert variant("kd", "K2", ("-DK2=7",)) == b"21 3\n", "a -D define reused the old object"
    print("[PASS] HU4. the object cache keys sources outside src/ by their preprocessed text: copies hit, header / -D changes miss")


def test_kill_memo(t: Path) -> None:
    """HU5: the memo tries the check that noticed a mutant last time first, survives a new process, and never hides a survivor."""
    suite = t / f"memo_{os.getpid()}.py"
    m = H.KillMemo(str(suite))
    calls: list[str] = []
    assert m.noticed("mut", ["a", "b", "c"], lambda c: calls.append(c) or c == "c") and calls == ["a", "b", "c"]
    m.save()
    again, calls2 = H.KillMemo(str(suite)), []
    assert again.noticed("mut", ["a", "b", "c"], lambda c: calls2.append(c) or c == "c") and calls2 == ["c"], calls2
    calls3: list[str] = []
    assert not again.noticed("mut", ["a", "b", "c"], lambda c: calls3.append(c) or False) and sorted(calls3) == ["a", "b", "c"]
    assert again.order("other", [3, 1, 2]) == [3, 1, 2] and again.order("mut", ["x"]) == ["x"]       # no hint / a stale hint
    again.path.unlink(missing_ok=True)
    print("[PASS] HU5. the kill memo puts last time's check first across processes; a survivor still runs every check")


def main() -> None:
    with tempfile.TemporaryDirectory() as d:
        t = Path(d)
        test_build_and_diff(t)
        test_snapshot(t)
        test_mutcheck(t)
        test_pp_cache(t)
        test_kill_memo(t)
    print("ALL C HARNESS UTILITY TESTS PASSED.")


if __name__ == "__main__":
    main()
