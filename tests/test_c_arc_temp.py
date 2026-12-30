#!/usr/bin/env python3
"""src/fs/arc_temp.c (docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 3): where a compressed archive is unpacked for browsing. The scratch file is anonymous
(O_TMPFILE, or a created-and-unlinked file where that is not supported), and its folder is chosen in this order, the first with room for the estimated
unpacked size (fstatfs pre-flight) winning: $TMPDIR, the folder of the archive (O_TMPFILE only: no name is ever created next to the user's files),
the private /tmp/duop-<uid>-<pid>; when none has the room the one with the most free space is used and the worker reports -ENOSPC if it really runs out.

TP1 default: the folder of the archive;  $TMPDIR (absolute, a folder) first;  a relative, missing or non-folder $TMPDIR is ignored
TP2 pre-flight: a $TMPDIR without room for `need` is passed over;  nobody has room: the roomiest is used
TP3 a folder of the archive that cannot take the file (read-only, missing) falls back to the private folder; the file has no name (nlink 0)
TP4 aarch64 (qemu-user) opens the same places (the O_TMPFILE value of that ABI);  TP5 mutation check
"""

import os
import shutil
import subprocess
import sys
from pathlib import Path

import c_harness as H
import test_c_arc_open_bg as B
import test_c_arc_vfs as V

ROOT = H.ROOT


def run(exe: Path, script: str, env_tmpdir: str | None, arch: str = "x86_64") -> list[str]:
    cwd = os.environ.get("ARC_TEMP_CWD")
    env = {k: v for k, v in os.environ.items() if k != "TMPDIR"}
    if env_tmpdir is not None:
        env["TMPDIR"] = env_tmpdir
    res = subprocess.run([*H.ARCHS[arch]["run"], str(exe)], input=script.encode(), capture_output=True, timeout=120, env=env, cwd=cwd)
    assert res.returncode == 0, res.stderr[-300:]
    return res.stdout.decode(errors="backslashreplace").splitlines()


def place(line: str) -> tuple[str, int, str]:
    """(fd flag or -errno, nlink, folder it lives in) of a 'Y' line"""
    head, _, rest = line.partition(" at=")
    f = dict(t.split("=", 1) for t in head.split()[1:])
    at = V.unesc(rest).decode()
    return int(f["fd"]), int(f.get("nlink", -1)), os.path.dirname(at.replace(" (deleted)", ""))


def avail(p: str) -> int:
    s = os.statvfs(p)
    return s.f_bavail * s.f_frsize


def test_choice(exe: Path, w: Path) -> None:
    ad, td = w / "archive_dir", w / "scratch"
    ad.mkdir()
    td.mkdir()
    (ad / "x.tar.gz").write_bytes(b"x")
    arc = f"{ad}/x.tar.gz"
    fd, nlink, where = place(run(exe, f"Y {arc} 0\n", None)[0])
    assert (fd, nlink, where) == (1, 0, str(ad)), (fd, nlink, where)                                   # default: next to the archive, no name
    for tmp in (str(td), f"{td}/"):
        fd, nlink, where = place(run(exe, f"Y {arc} 0\n", tmp)[0])
        assert (fd, nlink) == (1, 0) and where == str(td), (tmp, where)                                  # $TMPDIR first
        assert "cloexec=1" in run(exe, f"Y {arc} 0\n", tmp)[0]
    (w / "afile").write_bytes(b"f")
    os.environ["ARC_TEMP_CWD"] = str(w)                                                                   # a relative $TMPDIR that exists from here is still ignored
    for bad in ("relative/dir", "scratch", str(w / "missing"), str(w / "afile"), ""):
        fd, nlink, where = place(run(exe, f"Y {arc} 0\n", bad)[0])
        assert (fd, nlink, where) == (1, 0, str(ad)), (bad, where)                                       # unusable $TMPDIR: the next candidate
    print("[PASS] TP1. next to the archive by default, $TMPDIR first when it is an absolute folder, a bad $TMPDIR is ignored; the file has no name")


def test_preflight(exe: Path, w: Path) -> None:
    ad, td = w / "archive_dir", w / "scratch"
    arc = f"{ad}/x.tar.gz"
    shm = Path("/dev/shm")
    if shm.is_dir() and os.access(shm, os.W_OK) and avail("/dev/shm") + 1 < avail(str(ad)):
        need = avail("/dev/shm") + 1
        fd, _, where = place(run(exe, f"Y {arc} {need}\n", "/dev/shm")[0])
        assert fd == 1 and where == str(ad), where                                                       # /dev/shm is too small for it: the archive's folder
        fd, _, where = place(run(exe, f"Y {arc} {avail('/dev/shm') // 2}\n", "/dev/shm")[0])
        assert fd == 1 and where == "/dev/shm", where                                                    # and takes it when it is not
    else:
        print("[SKIP] TP2a. no smaller tmpfs at /dev/shm")
    fd, _, where = place(run(exe, f"Y {arc} {1 << 60}\n", str(td))[0])
    assert fd == 1 and (where in (str(td), str(ad)) or where.startswith("/tmp/duop-")), where            # nobody has the room: the roomiest still takes the file
    if Path("/dev/shm").is_dir() and avail("/dev/shm") + 1 < avail(str(ad)):
        fd, _, where = place(run(exe, f"Y {arc} {1 << 60}\n", "/dev/shm")[0])
        assert fd == 1 and where != "/dev/shm", where                                                    # the tiny tmpfs is not the roomiest
    print("[PASS] TP2. a $TMPDIR without room is passed over; when none has room the roomiest folder is used")


def test_fallback(exe: Path, w: Path) -> None:
    ro = w / "readonly"
    ro.mkdir()
    (ro / "x.tar.gz").write_bytes(b"x")
    ro.chmod(0o555)
    try:
        for arc in (f"{ro}/x.tar.gz", f"{w}/nowhere/x.tar.gz"):
            if arc.startswith(str(ro)) and os.geteuid() == 0:
                continue
            fd, nlink, where = place(run(exe, f"Y {arc} 0\n", None)[0])
            assert (fd, nlink) == (1, 0) and where.startswith("/tmp/duop-"), (arc, fd, nlink, where)       # the private folder
    finally:
        ro.chmod(0o755)
    print("[PASS] TP3. a read-only or missing archive folder falls back to the private /tmp/duop-<uid>-<pid>, still without a name")


def test_aarch64(exe: Path, w: Path) -> None:
    if not H.available("aarch64"):
        print("[SKIP] TP4. no aarch64 toolchain / qemu")
        return
    arm = B.build(w / "arm", "aarch64", srcs=B.NEWSRC)
    arc = f"{w}/archive_dir/x.tar.gz"
    for tmp in (None, str(w / "scratch")):
        assert place(run(arm, f"Y {arc} 0\n", tmp, "aarch64")[0]) == place(run(exe, f"Y {arc} 0\n", tmp)[0]), tmp
    print("[PASS] TP4. aarch64 (qemu-user) opens the same places")


def test_named_fallback(exe_notmp: Path, w: Path) -> None:
    """Where O_TMPFILE is not supported (this build never tries it): $TMPDIR and the private folder get a created-and-unlinked file, the archive's folder none."""
    ad, td = w / "archive_dir", w / "scratch"
    arc = f"{ad}/x.tar.gz"
    fd, nlink, where = place(run(exe_notmp, f"Y {arc} 0\n", str(td))[0])
    assert (fd, nlink, where) == (1, 0, str(td)), (fd, nlink, where)
    fd, nlink, where = place(run(exe_notmp, f"Y {arc} 0\n", None)[0])
    assert (fd, nlink) == (1, 0) and where.startswith("/tmp/duop-"), where                              # never a created name next to the user's files
    left = [p.name for d in (ad, td) for p in d.iterdir() if p.name.startswith(".duop_arc_")]
    assert not left, left
    print("[PASS] TP4b. without O_TMPFILE: a created-and-unlinked file in $TMPDIR / the private folder, none next to the archive, no name is left")


def scenarios(exe: Path, exe_notmp: Path, w: Path) -> list[str]:
    ad, td = w / "archive_dir", w / "scratch"
    arc = f"{ad}/x.tar.gz"
    out: list[str] = []
    for tmp in (None, str(td), "scratch", "", str(w / "afile")):
        out += run(exe, f"Y {arc} 0\n", tmp)
    if Path("/dev/shm").is_dir() and avail("/dev/shm") + 1 < avail(str(ad)):
        out += run(exe, f"Y {arc} {avail('/dev/shm') + 1}\nY {arc} {avail('/dev/shm') // 2}\nY {arc} {1 << 60}\n", "/dev/shm")
    out += run(exe_notmp, f"Y {arc} 0\n", str(td)) + run(exe_notmp, f"Y {arc} 0\n", None)
    return out


def norm(lines: list[str]) -> list[tuple]:
    return [place(ln) + (ln.split("cloexec=")[1].split()[0],) if " at=" in ln else (ln,) for ln in lines]


MUTANTS = [
    ("tmpdir not read", '"TMPDIR="', '"XTMPDIR="'),
    ("tmpdir relative", "if (t && t[0] == '/') { c[n].dir = t;", "if (t) { c[n].dir = t;"),
    ("preflight skipped", "*have < need ? -ENOSPC_", "false ? -ENOSPC_"),
    ("roomiest not kept", "(!best || have > best_have)", "(!best)"),
    ("archive folder named file", "c[n].dir = adir; c[n].allow_named = false;", "c[n].dir = adir; c[n].allow_named = true;"),
    ("name kept", "if (os_is_err(os_unlinkat(dfd, name, 0))) {", "if (false && os_is_err(os_unlinkat(dfd, name, 0))) {"),
    ("no cloexec", "O_TMPFILE | O_RDWR | O_CLOEXEC", "O_TMPFILE | O_RDWR"),
    ("named no cloexec", "O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC", "O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW"),
    ("private folder missing", "tmp_ensure_dir(priv, sizeof priv) == 0", "false"),
    ("archive folder missing", "c[n].dir = adir; c[n].allow_named = false; n++;", ""),
    ("nobody has room: gives up", "if (best) last = open_in(best->dir, 0, best->allow_named, &have);", ""),
    ("unknown space blocks", "? a : UINT64_MAX;", "? a : 0;"),
]


def test_mutants(w: Path, base: list[tuple]) -> None:
    survivors: list[str] = []
    text = (ROOT / "src/fs/arc_temp.c").read_text()

    def job(i: int, name: str, old: str, new: str):
        def go() -> None:
            assert old in text and old != new, f"mutation anchor vanished: {name}"
            md = w / f"m{i}"
            md.mkdir()
            patched = md / "arc_temp.c"
            patched.write_text(text.replace(old, new, 1))
            srcs = [str(patched) if c.endswith("arc_temp.c") else c for c in B.NEWSRC]
            try:
                a = B.build(md / "a", srcs=srcs)
                b = B.build(md / "b", srcs=srcs, cflags=["-DARC_TEMP_NO_TMPFILE"])
                same = norm(scenarios(a, b, w)) == base
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError):
                same = False
            if same:
                survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {sorted(survivors)}"
    print(f"[PASS] TP5. {len(MUTANTS)}/{len(MUTANTS)} mutants of the scratch-file choice are noticed")


def main() -> None:
    with H.workdir() as t:
        w = Path(t).resolve()
        exe = B.build(w / "x86", srcs=B.NEWSRC)
        test_choice(exe, w)
        test_preflight(exe, w)
        test_fallback(exe, w)
        test_aarch64(exe, w)
        notmp = B.build(w / "notmp", srcs=B.NEWSRC, cflags=["-DARC_TEMP_NO_TMPFILE"])
        test_named_fallback(notmp, w)
        test_mutants(w, norm(scenarios(exe, notmp, w)))
    print("ALL ARC TEMP TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
