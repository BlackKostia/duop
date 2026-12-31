#!/usr/bin/env python3
"""src/fs/file_ops_copy.c versus the frozen assembly (tests/harness/file_ops_copy_reference.s + file_ops_copy_at_reference.s): the
recursive copy engine (copy_reg_at, copy_dir_fd, copy_subdir, fs_copy_file, fs_copy_recursive).

FC1 differential on two identical trees (x86_64): files of several sizes and modes, nested directories, symlinks to files /
    directories / nowhere, a FIFO and a socket (refused in the UI process), hard links (the same inode as the target), a tree 600
    levels deep (MAX_DIR_DEPTH = 512), an unreadable sub-directory, a directory copied into itself, into its own sub-directory
    (the destination root is never descended into) and onto an existing directory (merge), every conflict policy for existing
    files (skip, same file, crash-safe overwrite through a temp file, in place, error), cancel requests at every poll; the result,
    the items / bytes / begins reported and the trees afterwards (every partial target of a failed or canceled copy removed)
FC2 qemu-aarch64: the C module gives the x86_64 results; FC3 mutation check
FC5 (C only) verification (g_copy_verify = fs_verify_same, src/fs/file_verify.c): a copy that reads back equal to its source is kept; one that
    differs (the harness corrupts the temp file before the check) fails with -EBADMSG and leaves neither the name nor the temp file, an
    overwritten target keeps its old content; an empty file and a FIFO pass; without the hook nothing is read back
FC4 (C only: a deliberate change from the asm, which created a new target in place) a new file is written to a hidden temp sibling and
    gets its name by renameat2(RENAME_NOREPLACE) once complete: a failed rename leaves neither the name nor the temp file; without
    RENAME_NOREPLACE (EINVAL) linkat + unlink gives it the name; without hard links either the target is looked at, then renamed
"""

import os
import resource
import socket
import subprocess
from pathlib import Path

import c_harness as H

ROOT = H.ROOT
SRC = "src/fs/file_ops_copy.c"
REFS = ["tests/harness/file_ops_copy_reference.s", "tests/harness/file_ops_copy_at_reference.s"]
MODS = ["src/fs/copy_meta.c", "src/fs/copy_links.c", "src/fs/move_copied.c", "src/core/string_path.c", "src/fs/file_ops.c", "src/fs/file_ops_read.c", "src/fs/file_ops_overwrite.c", "src/fs/file_verify.c", "src/fs/seu_guard.c", "src/core/hash.c", "build/i18n_en.c"]
CORE = ["src/core/string.c", "src/core/utf8.c", "src/core/memory.c", "src/core/syscall.c", "src/core/try_rt.c", "src/core/mem_prims.c"]


def build(arch: str, t: Path, src: str = SRC, mods: list[str] | None = None) -> Path:
    t.mkdir(parents=True, exist_ok=True)
    path = src if Path(src).is_absolute() else str(ROOT / src)
    extra: list[Path] = []
    if arch == "x86_64":
        inc = ["-I", str(ROOT / "include/os/linux/x86_64"), "-I", str(ROOT / "include")]
        for r in REFS:
            o = t / (Path(r).stem + ".o")
            subprocess.run(["as", *inc, str(ROOT / r), "-o", str(o)], check=True, capture_output=True)
            extra.append(o)
        H.rename_defined_globals(extra, "ref_")
    stub = t / "i18n_stub.c"
    stub.write_text('#include "duop_tui.h"\nconst LangStrings *i18n_get(void) { return &lang_en_table; }\n')
    return H.build(arch, t, ["tests/harness/file_ops_copy_cli.c", *(mods or MODS), str(stub), *CORE], extra,
                   cflags=["-I", str(ROOT / "tests/harness"), "-I", str(ROOT / "build"), f'-DFOC_SRC="{path}"'])


def tree(root: Path, deep_levels: int = 0) -> Path:
    s = root / "src"
    (s / "a" / "b").mkdir(parents=True)
    (s / "e").mkdir()
    for name, size, mode in (("f1", 10, 0o644), ("f2", 300000, 0o600), ("x.sh", 50, 0o755), ("a/g", 0, 0o640), ("a/b/h", 9000, 0o444)):
        p = s / name
        p.write_bytes(bytes((i * 13 + len(name)) & 255 for i in range(size)))
        p.chmod(mode)
    os.symlink("f1", s / "l_file")
    os.symlink("a", s / "l_dir")
    os.symlink("nowhere", s / "l_dangling")
    os.mkfifo(s / "fifo")
    sock = socket.socket(socket.AF_UNIX)
    sock.bind(str(s / "sock"))
    sock.close()
    os.link(s / "f1", s / "hard")
    ro = s / "ro"
    ro.mkdir()
    (ro / "secret").write_text("s")
    if deep_levels:                                                    # only the "tree" scenario copies it
        p = root / "deep"
        for _ in range(deep_levels):
            p = p / "d"
        p.mkdir(parents=True)
        (p / "leaf").write_text("x")
    (root / "exist").mkdir()
    (root / "exist" / "f1").write_text("old f1")
    (root / "exist" / "keep").write_text("keep")
    (root / "exist" / "a").mkdir()                                      # merged into by the sub-directory copy
    (root / "exist" / "a" / "g").write_text("old g")
    os.symlink("src", root / "alias")
    (root / "exist2" / "b").mkdir(parents=True)                        # a sub-directory copy merges into it
    (root / "exist2" / "b" / "old").write_text("old")                                   # the destination inside the source by another path
    (root / "target").write_text("existing target")
    (root / "target").chmod(0o640)
    ro.chmod(0)
    return root


def unlock(root: Path) -> None:
    for p in (root / "src" / "ro", root / "copy" / "ro", root / "into" / "ro", root / "exist" / "ro", root / "cxl" / "ro"):
        if p.exists():
            p.chmod(0o755)


SCRIPTS = {
    "file": "F @/src/f1 @/new1\nF @/src/f2 @/new2\nF @/src/x.sh @/new3\nF @/src/missing @/new4\nF @/src/a @/new5\nF @/src/fifo @/new6\n"
            "F @/src/sock @/new7\nF @/src/l_file @/new8\nF @/src/f1 @/nodir/x\n",
    "conflicts": "".join(f"P {p}\nF @/src/f2 @/target\nF @/src/f1 @/src/hard\n" for p in "sxoie"),
    "tree": "R @/src @/copy\nR @/src @/src\nR @/src @/src/a/inside\nP o\nR @/src @/exist\nR @/src/f1 @/single\nR @/src/l_dir @/link_copy\n"
            "R @/missing @/m\nR @/deep @/deep_copy\nR @/src/a @/alias/a/b/inside3\nR @/src/a @/exist2\nP s\nR @/src/f1 @/src/f1\n",
    "worker": "W 1\nR @/src/a @/wa\nF @/src/f2 @/wf2\n",
    "cancel": "".join(f"C {k}\nR @/src @/cxl{k}\n" for k in (1, 2, 3, 5, 8)) + "C 1\nF @/src/f2 @/cf\nC 0\n",
}
VERIFY = {                                                               # C only (FC5): V 1 = verify, V 2 = corrupt then verify
    "verify": "V 2\nP o\nF @/src/f2 @/target\nF @/src/f1 @/v2\nF @/src/a/g @/v2e\nV 1\nF @/src/f2 @/v1\nR @/src/a @/v1d\nV 0\nF @/src/x.sh @/v0\n",
}
COMMIT = {                                                               # C only (FC4): renameat2 316 / linkat 265 fail
    "commit_eio": "S 316 5\nF @/src/f2 @/n1\nF @/src/f1 @/n1b\n",
    "commit_link": "S 316 22\nF @/src/f2 @/n2\nF @/src/a/g @/n2b\n",            # no renameat2 at all: the hard link must do it
    "commit_stat": "S 316 22 1\nS 265 1\nF @/src/f2 @/n3\n",                     # no hard links either: look, then a plain rename
    "commit_fail": "S 316 22\nS 265 1\nF @/src/f2 @/n4\n",                       # every rename fails: nothing is left
    "nofifo": "W 1\nN 1\nF @/src/fifo @/nf\nN 0\n",               # a move to the trash: FIFOs refused in the worker too
}
SECCOMP = {                                                              # fsync fails: the partial target goes, except in place
    "fsync": "S 74 5\nF @/src/f2 @/s1\nP i\nF @/src/f2 @/target\nP o\nF @/src/f1 @/exist/f1\nR @/src/a @/s2\n",
}


def run(exe: Path, impl: str, base: Path, script: str, arch: str = "x86_64") -> str:
    res = subprocess.run([*H.ARCHS[arch]["run"], str(exe), impl, str(base)], input=script.encode(), capture_output=True,
                         env={"PATH": "/usr/bin:/bin"}, timeout=30 if arch != "x86_64" else 8)   # a mutant that blocks on the FIFO hangs
    assert res.returncode == 0, (impl, res.returncode, res.stderr[-300:])
    return res.stdout.decode()


def snap(root: Path) -> list:
    """The tree without the two 600-level chains, and how many entries the copied chain has (counted through directory fds: a walk by
    path would resolve every level again for each entry)."""
    unlock(root)
    s = H.snapshot(root, scrub=None, skip=("deep", "deep_copy"))
    chain = root / "deep_copy"
    depth = sum(len(d) + len(f) for _, d, f, _ in os.fwalk(chain)) if chain.is_dir() and not chain.is_symlink() else 0
    return s + [("deep_depth", depth)]


def writable(s: list, tag: str) -> list:
    """The asm left every copy writable by its owner; the C engine keeps the source's mode (a deliberate change, tests/test_copy_metadata.py)."""
    owner = {"f": 0o600, "d": 0o700}
    s = [e for e in s if (tag, e[0]) != ("fsync", "target")]            # overwritten in place: now with the mode of the source
    return [(e[0], e[1], oct(int(e[2], 8) | owner[e[1]]), *e[3:]) if e[1] in owner else e for e in s]


def one(exe: Path, t: Path, tag: str, impl: str, arch: str = "x86_64") -> tuple[str, list]:
    base = tree(t / f"{tag}_{impl}_{arch}", 600 if tag == "tree" else 0)
    out = run(exe, impl, base, {**SCRIPTS, **SECCOMP, **COMMIT, **VERIFY}[tag], arch)
    return out, snap(base)


def test_differential(exe: Path, t: Path) -> dict[str, tuple[str, list]]:
    got = {}
    for tag in {**SCRIPTS, **SECCOMP}:
        a, b = one(exe, t, tag, "ref"), one(exe, t, tag, "c")
        assert a[0] == b[0], f"{tag}: oracle and C differ:\n" + "\n".join(f"  ref {x}\n  c   {y}" for x, y in zip(a[0].splitlines(), b[0].splitlines()) if x != y)
        assert writable(a[1], tag) == writable(b[1], tag), f"{tag}: the trees differ afterwards"
        got[tag] = b
    text = "".join(o for o, _ in got.values())
    assert got["fsync"][0].startswith("S 0 0\n"), "the seccomp filter is installed"
    for code in ("r=-9999", "r=-95", "r=-36", "r=-125", "r=-13", "r=-5", "r=0"):
        assert code in text, f"coverage: {code}"
    print(f"[PASS] FC1. copy engine identical to the asm in {sum(o.count(chr(10)) for o, _ in got.values())} copies on identical trees "
          "(files, links, FIFO/socket, hard links, 600 levels, unreadable dir, into itself / a descendant, merge, 5 conflict policies, "
          "worker mode, cancel)")
    return got


MUTANTS = [
    ("depth limit", "#define MAX_DIR_DEPTH 512", "#define MAX_DIR_DEPTH 511"),
    ("fifo in the UI", "static bool fifo_streamed(void) { return g_fs_progress && !g_copy_no_fifo; }", "static bool fifo_streamed(void) { return true; }"),
    ("UI blocking open", "(fifo_streamed() ? 0 : O_NONBLOCK)", "0"),
    ("trash fifo streamed", "static bool fifo_streamed(void) { return g_fs_progress && !g_copy_no_fifo; }", "static bool fifo_streamed(void) { return g_fs_progress != nullptr; }"),
    ("skip not counted", "            fs_progress_item();\n            (void)os_close((int)sfd);\n            return 0;", "            (void)os_close((int)sfd);\n            return 0;"),
    ("temp not committed", "if (made == 2) r = fo_overwrite_commit(ddir, created, dname);", ""),
    ("partial kept", "if (made) (void)os_unlinkat(ddir, created, 0);", "(void)made;"),
    ("verify skipped", "if (r >= 0 && g_copy_verify && type == S_IFREG) r = g_copy_verify(sdir, sname, ddir, made ? created : dname);", ""),
    ("verify the name", "r = g_copy_verify(sdir, sname, ddir, made ? created : dname);", "r = g_copy_verify(sdir, sname, ddir, dname);"),
    ("new file not committed", "if (made == 3) r = cra_commit_new(ddir, created, dname);", ""),
    ("new file in place", "intptr_t dfd = cra_open_new(ddir, dname, (st.mode & 0777) | 0600, created);", "intptr_t dfd = cra_open_direct(ddir, dname, (st.mode & 0777) | 0600, created);\n    made = 1;"),
    ("no link fallback", "    r = os_linkat(ddir, tmp, ddir, dname, 0);\n", "    r = -EPERM;\n"),
    ("link keeps temp", "if (r >= 0) (void)os_unlinkat(ddir, tmp, 0);", ""),
    ("no last-resort rename", "    return os_renameat2(ddir, tmp, ddir, dname, 0);                    /* safe-overwrite", "    return r;                    /* safe-overwrite"),
    ("fsync error ignored", "if (s < 0 && s != -EINVAL) rc = s;", ""),
    ("cancel ignored", "r = fs_progress_cancelled() ? -ECANCELED : cdf_entry(sfd, dfd, name, type, depth);", "r = cdf_entry(sfd, dfd, name, type, depth);"),
    ("error ignored", "while (r >= 0 && (name", "while ((name"),
    ("root not skipped", "st.dev == g_copy_root_dev && st.ino == g_copy_root_ino) r = 0;", "false) r = 0;"),
    ("merge refused", "if (made || r == -EEXIST) {", "if (made) {"),
    ("self copy allowed", "if (path_is_same_or_descendant(src, dst)) return FO_SAME_FILE;", ""),
    ("links followed", "if ((st.mode & S_IFMT) == S_IFLNK) return copy_symlink(AT_FDCWD, src_path, AT_FDCWD, dst_path);", ""),
    ("same path allowed", "if (!str_cmp(src_path, dst_path)) return FO_SAME_FILE;", ""),
]


# Not mutated: the creation modes (the final mode is set once the copy is complete: tests/test_copy_metadata.py); the look before the last-resort rename of cra_commit_new (it only matters when the name appears during the copy, a race
# the harness cannot stage); the DT_UNKNOWN branch (tmpfs / ext4 always report d_type); "made" for an in-place target (its name is "", the
# unlink of "" fails harmlessly).
def test_mutants(t: Path, expect: dict[str, tuple[str, list]]) -> None:
    src = (ROOT / SRC).read_text()
    for name, old, _ in MUTANTS:
        assert old in src, f"mutation anchor vanished: {name}"
    noticed: dict[str, bool] = {}

    memo = H.KillMemo(__file__)
    def job(i: int, name: str, old: str, new: str):
        def go() -> None:
            mt = t / f"m{i}"
            mt.mkdir()
            (mt / "file_ops_copy.c").write_text(src.replace(old, new, 1))
            try:
                exe = build("x86_64", mt, str(mt / "file_ops_copy.c"))
                noticed[name] = memo.noticed(name, list(expect), lambda tag: one(exe, mt, tag, "c") != expect[tag])
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError, OSError):
                noticed[name] = True
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    survivors = sorted(n for n, ok in noticed.items() if not ok)
    assert not survivors, f"mutants not noticed: {survivors}"
    print(f"[PASS] FC3. {len(MUTANTS)}/{len(MUTANTS)} mutants of the C module are noticed")


def test_commit(exe: Path, t: Path) -> dict[str, tuple[str, list]]:
    got = {tag: one(exe, t, tag, "c") for tag in COMMIT}
    for tag, (out, snapshot) in got.items():
        names = [e[0] for e in snapshot]
        assert not [n for n in names if ".duop-ovw." in n], f"{tag}: a temp file is left: {names}"
        base = t / f"{tag}_c_x86_64"
        if tag == "commit_eio":
            assert out.splitlines()[1:] == ["F r=-5 items=0 bytes=300000 begins=1", "F r=-5 items=0 bytes=10 begins=1"], out
            assert not (base / "n1").exists() and not (base / "n1b").exists(), "a failed rename left the target"
        elif tag == "commit_link":
            assert all(ln.startswith("F r=0 ") for ln in out.splitlines()[1:]), out
            assert (base / "n2").read_bytes() == (base / "src" / "f2").read_bytes() and (base / "n2").stat().st_nlink == 1, "linkat fallback"
            assert (base / "n2b").stat().st_size == 0
        elif tag == "nofifo":
            assert out.splitlines() == ["F r=-95 items=0 bytes=0 begins=0"], out
            assert not (base / "nf").exists(), "a refused FIFO left a target"
        elif tag == "commit_stat":
            assert out.splitlines()[2].startswith("F r=0 "), out
            assert (base / "n3").read_bytes() == (base / "src" / "f2").read_bytes(), "look-and-rename fallback"
        else:
            assert out.splitlines()[2].startswith("F r=-22 "), out
            assert not (base / "n4").exists()
    print("[PASS] FC4. a new file gets its name only when complete (RENAME_NOREPLACE; linkat, then look-and-rename without it); "
          "a failed commit leaves neither the name nor the temp file")
    return got


def test_verify(exe: Path, t: Path) -> dict[str, tuple[str, list]]:
    out, snapshot = one(exe, t, "verify", "c")
    base = t / "verify_c_x86_64"
    lines = out.splitlines()
    assert [ln.split(" items")[0] for ln in lines] == ["F r=-74", "F r=-74", "F r=0", "F r=0", "R r=0", "F r=0"], out
    assert (base / "target").read_text() == "existing target", "a failed verification replaced the old target"
    assert not (base / "v2").exists() and (base / "v2e").stat().st_size == 0, "a copy that differs was kept"
    assert (base / "v1").read_bytes() == (base / "src" / "f2").read_bytes() and (base / "v1d" / "b" / "h").read_bytes() == (base / "src" / "a" / "b" / "h").read_bytes()
    assert not [e[0] for e in snapshot if ".duop-ovw." in e[0]], "a temp file is left"
    print("[PASS] FC5. verified copies are kept, one that reads back different fails with -EBADMSG and leaves neither name nor temp file "
          "(an overwritten target keeps its old content); empty files pass")
    return {"verify": (out, snapshot)}


def main() -> None:
    hard = resource.getrlimit(resource.RLIMIT_NOFILE)[1]               # two fds per level: 512 levels need more than the usual soft limit of 1024
    resource.setrlimit(resource.RLIMIT_NOFILE, (4096 if hard == resource.RLIM_INFINITY else min(4096, hard), hard))
    with H.workdir() as d:
        t = Path(d).resolve()
        try:
            exe = build("x86_64", t / "x86")
            expect = test_differential(exe, t)
            expect.update(test_commit(exe, t))
            expect.update(test_verify(exe, t))
            if H.available("aarch64"):
                a64 = build("aarch64", t / "a64")
                for tag in SCRIPTS:                                            # FC4 uses seccomp: x86_64 only
                    assert one(a64, t, tag, "c", "aarch64") == expect[tag], f"qemu-aarch64 differs in {tag}"
                print("[PASS] FC2. qemu-aarch64: the C module gives the x86_64 results")
            else:
                print("[SKIP] FC2: aarch64 toolchain/qemu not installed")
            test_mutants(t, expect)
        finally:
            for p in t.rglob("ro"):
                p.chmod(0o755)
    print("ALL C FILE OPS COPY TESTS PASSED.")


if __name__ == "__main__":
    main()
