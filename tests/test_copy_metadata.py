#!/usr/bin/env python3
"""What a copy keeps besides the bytes (src/fs/copy_meta.c, copy_links.c, the sparse path of file_ops.c copy_data).

CM1 engine (tests/harness/file_ops_copy_cli.c): permissions with the special bits whatever the umask, modification times (ns) of files,
    symlinks and new directories, user.* attributes (of a read-only file too) and POSIX ACLs; an existing directory merged into keeps its own
CM2 engine: names of one file are hard links again, across the items of one worker batch too, never across separate copies in the UI
    process, and a linked copy changed meanwhile is not linked to; a taken name goes through the conflict policy
CM3 engine: holes stay holes (at the start, in the middle, at the end, a file of nothing but a hole), the bytes reported are the full size
CM4 a file system refusing attributes (seccomp: fsetxattr, fchmod, utimensat) does not fail the copy
CM5 the real program: F5, and F6 to another file system, keep all of it; the journal names lost attributes in its errno field
CM6 qemu-aarch64: CM1 - CM3 hold; CM7 mutation check of the metadata, link and sparse code
"""

import contextlib
import io
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import c_harness as H  # noqa: E402
from pty_session import PtySession  # noqa: E402
from test_c_file_ops_copy import MODS, SRC, build  # noqa: E402

T0 = 1_000_000_000_123_456_789
MIB = 1 << 20
ACL = struct.pack("<I", 2) + b"".join(struct.pack("<HHI", *e) for e in (
    (1, 6, 0xFFFFFFFF), (2, 4, 65534), (4, 0, 0xFFFFFFFF), (16, 4, 0xFFFFFFFF), (32, 0, 0xFFFFFFFF)))   # u::rw- u:65534:r-- g::--- m::r-- o::---
HOLES = {"mid": [(0, b"a" * 5000), (8 * MIB, b"b" * 70000)], "lead": [(6 * MIB, b"c")], "tail": [(0, b"d")], "none": []}


def stamp(p: Path, k: int = 0) -> None:
    os.utime(p, ns=(T0, T0 + k), follow_symlinks=False)


def tree(base: Path, top: int = 0o555) -> Path:
    s = base / "src"
    (s / "sub").mkdir(parents=True)
    for name, mode in (("plain", 0o666), ("ro", 0o444), ("suid", 0o4755), ("sub/inner", 0o600)):
        (s / name).write_text(name)
        os.setxattr(s / name, "user.note", name.encode())
        (s / name).chmod(mode)
        stamp(s / name, 7)
    (s / "acl").write_text("acl")
    os.setxattr(s / "acl", "system.posix_acl_access", ACL)
    (s / "h1").write_text("linked")
    os.link(s / "h1", s / "sub" / "h2")
    for name, parts in HOLES.items():
        with open(s / name, "wb") as f:
            for off, data in parts:
                f.seek(off)
                f.write(data)
            f.truncate(10 * MIB)
    os.symlink("plain", s / "sym")
    for name in ("acl", "h1", "sym", *HOLES):
        stamp(s / name)
    os.setxattr(s / "sub", "user.dir", b"d")
    (s / "sub").chmod(0o2750)
    stamp(s / "sub", 3)
    s.chmod(top)
    stamp(s, 5)
    return s


def facts(p: Path) -> tuple:
    st = p.lstat()
    names = [] if p.is_symlink() else [n for n in os.listxattr(p) if n.startswith(("user.", "system.posix_acl"))]
    return oct(st.st_mode), st.st_mtime_ns, st.st_uid, {n: os.getxattr(p, n) for n in names}


def compare(src: Path, dst: Path) -> None:
    rels = ["."] + sorted(str(p.relative_to(src)) for p in src.rglob("*"))
    assert rels == ["."] + sorted(str(p.relative_to(dst)) for p in dst.rglob("*")), "names differ"
    for rel in rels:
        a, b = src / rel, dst / rel
        assert facts(a) == facts(b), f"{rel}: {facts(a)} became {facts(b)}"
        if a.is_file() and not a.is_symlink():
            assert a.read_bytes() == b.read_bytes(), rel
    for name in HOLES:
        assert (dst / name).stat().st_blocks * 512 <= (src / name).stat().st_blocks * 512 + 65536, f"{name}: the holes were filled"
    assert (dst / "h1").stat().st_ino == (dst / "sub" / "h2").stat().st_ino, "the hard link became a second file"
    assert (dst / "h1").stat().st_ino != (src / "h1").stat().st_ino


def run(exe: Path, base: Path, script: str, arch: str = "x86_64") -> list[str]:
    res = subprocess.run([*H.ARCHS[arch]["run"], str(exe), "c", str(base)], input=script.encode(), capture_output=True, timeout=60)
    assert res.returncode == 0, (res.returncode, res.stderr[-300:])
    return res.stdout.decode().splitlines()


def test_engine(exe: Path, t: Path, arch: str = "x86_64") -> None:
    base = t / f"tree_{arch}"
    src = tree(base)
    out = run(exe, base, "W 1\nR @/src @/copy\n", arch)
    assert out[0].startswith("R r=0 "), out
    compare(src, base / "copy")
    size = sum(p.lstat().st_size for p in src.rglob("*") if p.is_file() and not p.is_symlink())
    assert f"bytes={size} " in out[0], (out, size)

    merged = base / "merged"
    merged.mkdir(mode=0o700)
    stamp(merged, 99)
    before = oct(merged.stat().st_mode)
    out = run(exe, base, "P o\nR @/src/sub @/merged\n", arch)
    assert out[0].startswith("R r=0 ") and oct(merged.stat().st_mode) == before and not os.listxattr(merged), out
    print(f"[PASS] CM1/CM3 {arch}: modes, times, attributes, ACLs, hard links and holes are kept; a merged directory keeps its own")


def test_links(exe: Path, t: Path, arch: str = "x86_64") -> None:
    base = t / f"links_{arch}"
    base.mkdir()
    for n in "abcd":
        (base / n).write_text("same") if n == "a" else os.link(base / "a", base / n)
    (base / "taken").write_text("old")
    run(exe, base, "W 1\nF @/a @/a1\nF @/b @/b1\nP o\nF @/c @/taken\n", arch)
    ino = {n: (base / n).stat().st_ino for n in ("a", "a1", "b1", "taken")}
    assert ino["a1"] == ino["b1"] != ino["a"], "one batch: linked"
    assert (base / "taken").read_text() == "same" and ino["taken"] != ino["a1"]
    run(exe, base, "R @/a @/u1\nR @/b @/u2\n", arch)
    assert (base / "u1").stat().st_ino != (base / "u2").stat().st_ino, "separate copies of the UI process share no table"
    os.mkfifo(base / "gate")
    p = subprocess.Popen([*H.ARCHS[arch]["run"], str(exe), "c", str(base)], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    w = None                                                          # the script arrives at once: a FIFO copy in the middle is the pause
    try:
        p.stdin.write(b"W 1\nF @/a @/c1\nF @/gate @/g1\nF @/b @/c2\n")
        p.stdin.close()
        w = os.open(base / "gate", os.O_WRONLY)                       # returns once the program reads the FIFO: c1 is complete
        (base / "c1").write_text("edited meanwhile")
        os.close(w)
        assert p.wait(30) == 0
    finally:
        p.kill()
        p.stdout.close()
    assert (base / "c2").read_text() == "same", "linked to a copy that was changed"
    print(f"[PASS] CM2 {arch}: links within a batch, not across UI copies, not to a changed copy, not over a taken name")


def test_refused(exe: Path, t: Path) -> None:
    base = t / "refused"
    tree(base)
    out = run(exe, base, "S 190 95\nS 91 1\nS 280 1\nR @/src @/copy\n")
    assert out[-1].startswith("R r=0 "), out
    assert (base / "copy" / "plain").read_text() == "plain" and not os.listxattr(base / "copy" / "plain")
    print("[PASS] CM4. refused attributes, permissions and times do not fail the copy")


META, LINKS, DATA = "src/fs/copy_meta.c", "src/fs/copy_links.c", "src/fs/file_ops.c"
MUTANTS = [
    (META, "mode kept as created", "lost(os_fchmod(dfd, mode));", "mode = 0;"),
    (META, "special bits lost", "st->mode & 07777;", "st->mode & 0777;"),
    (META, "time lost", "lost(os_utimensat(dfd, nullptr, ts, 0));", "(void)ts;"),
    (META, "link time lost", "lost(os_utimensat(ddir, dname, ts, AT_SYMLINK_NOFOLLOW));", "(void)ts;"),
    (META, "nanoseconds lost", "{0, UTIME_OMIT, st->mtime, st->mtime_nsec};\n    lost(os_utimensat(dfd", "{0, UTIME_OMIT, st->mtime, 0};\n    lost(os_utimensat(dfd"),
    (META, "attributes after the mode", "    copy_xattrs(sfd, dfd, false);\n", ""),
    (META, "ACLs lost", "    copy_xattrs(sfd, dfd, true);\n", ""),
    (LINKS, "changed copy linked", "if (d.size != st->size || d.mtime != st->mtime || d.mtime_nsec != st->mtime_nsec) return -ENOENT;", ""),
    (LINKS, "never linked", "    if (!g_lk_head) return -ENOENT;\n", "    return -ENOENT;\n"),
    (SRC, "table outlives a UI copy", "if (!g_fs_progress) copy_links_reset();", ""),
    (SRC, "merged directory restamped", "if (r >= 0 && made) copy_meta_fd((int)sfd, (int)dfd, sst);", "if (r >= 0 && (made || r == 0)) copy_meta_fd((int)sfd, (int)dfd, sst);"),
    (SRC, "sub-directory not stamped", "if (r >= 0 && made) copy_meta_fd((int)sfd, (int)dfd, &st);", ""),
    (SRC, "linked bytes not counted", "    fs_progress_bytes((uint64_t)st->size);\n", ""),
    (DATA, "holes filled", "return sparse ? copy_sparse(sfd, dfd, sparse) : ", "(void)copy_sparse;\n    return "),
    (DATA, "tail hole lost", "os_ftruncate(dfd, st.size < size ? st.size : size)", "0"),
    (DATA, "holes not counted", "        fs_progress_bytes((uint64_t)(data - pos));\n", ""),
    (DATA, "target position", "if (r >= 0) r = os_lseek(dfd, data, SEEK_SET);", ""),
    (DATA, "source position", "intptr_t r = os_lseek(sfd, data, SEEK_SET);", "intptr_t r = 0;"),
]


# Not mutated: the device / inode comparison of copy_links_try (only two files sharing a hash bucket reach it: not a stable setup).
def test_mutants(t: Path) -> None:
    noticed: dict[str, bool] = {}

    def job(i: int, path: str, name: str, old: str, new: str):
        def go() -> None:
            src = (H.ROOT / path).read_text()
            assert old in src, f"mutation anchor vanished: {name}"
            mt = t / f"m{i}"
            mt.mkdir()
            mod = mt / Path(path).name
            mod.write_text(src.replace(old, new, 1))
            exe = build("x86_64", mt, str(mod) if path == SRC else SRC, [str(mod) if m == path else m for m in MODS])
            try:
                test_engine(exe, mt)
                test_links(exe, mt)
                noticed[name] = False
            except (AssertionError, OSError, subprocess.SubprocessError):
                noticed[name] = True
        return go

    with contextlib.redirect_stdout(io.StringIO()):
        H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    survivors = sorted(n for n, ok in noticed.items() if not ok)
    assert len(noticed) == len(MUTANTS) and not survivors, f"mutants not noticed: {survivors}"
    print(f"[PASS] CM7. {len(MUTANTS)}/{len(MUTANTS)} mutants are noticed")


def program(src_root: Path, dst_root: Path, home: Path, key: bytes) -> str:
    s = PtySession(str(H.ROOT / "duop"), ["--lang", "en", str(src_root), str(dst_root)], extra_env={"HOME": str(home), "XDG_STATE_HOME": str(home)})
    try:
        s.drain(0.6)
        s.send(b"\x1b[B", 0.2)
        s.send(key, 0.4)
        s.send(b"\r", 0.4)
        log, end = home / "duop" / "ops.log", time.monotonic() + 20
        while time.monotonic() < end and not (log.exists() and log.read_text().endswith("\n")):
            s.drain(0.1)
        return log.read_text()
    finally:
        os.kill(s.pid, 9)
        os.waitpid(s.pid, 0)
        os.close(s.master)


def test_program(t: Path) -> None:
    dirs = [Path(tempfile.mkdtemp(prefix="duop-cm-", dir=d)) for d in (str(H.ROOT / "build"), "/dev/shm")]
    try:
        for key, name in ((b"\x1b[15~", "F5"), (b"\x1b[17~", "F6")):
            home, a, b = t / name, dirs[0] / name, dirs[1] / name
            for d in (home, a, b):
                d.mkdir()
            if a.stat().st_dev == b.stat().st_dev and name == "F6":
                print("[SKIP] CM5 F6: one file system")
                continue
            tree(a, 0o755)                                            # a move has to empty the source
            ref = tree(t / f"ref_{name}", 0o755)
            log = program(a, b, home, key)
            assert "\tOK\t" in log and log.split("\t")[4] == "0", log
            compare(ref, b / "src")
            assert (a / "src").exists() == (name == "F5")
    finally:
        for d in dirs:
            for p in d.rglob("src"):
                p.chmod(0o755)
            shutil.rmtree(d)
    print("[PASS] CM5. F5, and F6 to another file system, keep modes, times, attributes, ACLs, hard links and holes")


def main() -> None:
    os.umask(0o027)
    with H.workdir() as d:
        t = Path(d).resolve()
        try:
            exe = build("x86_64", t / "x86")
            test_engine(exe, t)
            test_links(exe, t)
            test_refused(exe, t)
            test_program(t)
            test_mutants(t)
            if H.available("aarch64"):
                a64 = build("aarch64", t / "a64")
                test_engine(a64, t, "aarch64")
                test_links(a64, t, "aarch64")
            else:
                print("[SKIP] CM6: aarch64 toolchain/qemu not installed")
        finally:
            for p in [*t.rglob("src"), *t.rglob("copy")]:
                p.chmod(0o755)
    print("ALL COPY METADATA TESTS PASSED.")


if __name__ == "__main__":
    main()
