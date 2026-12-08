#!/usr/bin/env python3
"""The archive commands of the command line (src/app/cli_arc.c): `duop l|t|x|a ARCHIVE ...` without the terminal UI, in the full and the headless build.

CA1 l: one line per member in name order - type and permissions, size, date, name (a folder ends in '/', a link shows its target) - for tar, tar.zst
    and zip; exit 0
CA2 t: a good archive "OK" (exit 0); a damaged member is named and counted (exit 1); not an archive, a missing file: an error on stderr (exit 2)
CA3 x: the whole archive into a folder (made when missing), exactly; again: nothing replaced, "kept" counted (exit 1); named members only; the
    current folder by default; an unsafe member ("..") is skipped, never written outside
CA4 a: -C base, a level, --exclude: the archive holds exactly the names minus the patterns (tar --zstd / zstd -t accept it); an existing archive is
    not replaced (exit 2); an absolute or escaping name, no names, an unknown extension: usage (exit 64)
CA5 Ctrl+C during x and a: exit 130, nothing left behind - no temporary file, no archive, no partial file under a real name
CA6 --lang uk (after the command) / LANG=uk_UA: the summary in Ukrainian (the headless build: HL7 of tests/test_headless.py, which builds it)
"""

import io
import os
import shutil
import signal
import subprocess
import sys
import tarfile
import tempfile
import time
import zipfile
from pathlib import Path

import c_harness as H

ROOT = H.ROOT
DUOP = ROOT / "duop"
ENV = {"PATH": "/usr/bin:/bin", "LANG": "C"}


def duop(*args, cwd=None, binary: Path = DUOP, arch: str = "x86_64", env=None) -> subprocess.CompletedProcess:
    return subprocess.run([*H.ARCHS[arch]["run"], str(binary), *map(str, args)], capture_output=True, cwd=cwd, env={**ENV, **(env or {})}, timeout=120)


def sample_tar(path: Path) -> None:
    with tarfile.open(path, "w") as t:
        def add(name, data=b"", kind=tarfile.REGTYPE, mode=0o644, link=""):
            ti = tarfile.TarInfo(name)
            ti.type, ti.mode, ti.size, ti.mtime, ti.linkname = kind, mode, len(data), 1700000000, link
            t.addfile(ti, io.BytesIO(data) if data else None)
        add("top/", kind=tarfile.DIRTYPE, mode=0o755)
        add("top/a.txt", b"alpha\n")
        add("top/run.sh", b"#!/bin/sh\n", mode=0o755)
        add("top/sub/", kind=tarfile.DIRTYPE, mode=0o750)
        add("top/sub/b.bin", bytes(range(256)) * 4)
        add("top/link", kind=tarfile.SYMTYPE, mode=0o777, link="a.txt")
        add("top/hard", kind=tarfile.LNKTYPE, link="top/a.txt")


def test_list(work: Path) -> None:
    sample_tar(work / "s.tar")
    want = ["drwxr-xr-x 0 2023-11-14 22:13 top/", "-rw-r--r-- 6 2023-11-14 22:13 top/a.txt", "hrw-r--r-- 0 2023-11-14 22:13 top/hard -> top/a.txt",
            "lrwxrwxrwx 0 2023-11-14 22:13 top/link -> a.txt", "-rwxr-xr-x 10 2023-11-14 22:13 top/run.sh", "drwxr-x--- 0 2023-11-14 22:13 top/sub/",
            "-rw-r--r-- 1024 2023-11-14 22:13 top/sub/b.bin"]
    r = duop("l", work / "s.tar", env={"TZ": "UTC"})
    assert r.returncode == 0 and [" ".join(ln.split()) for ln in r.stdout.decode().splitlines()] == want, (r.returncode, r.stdout.decode(), r.stderr)
    subprocess.run(["zstd", "-q", "-f", str(work / "s.tar"), "-o", str(work / "s.tar.zst")], check=True)
    assert duop("l", work / "s.tar.zst", env={"TZ": "UTC"}).stdout == r.stdout, "a .tar.zst lists like the .tar"
    with zipfile.ZipFile(work / "z.zip", "w") as z:
        z.writestr("d/", b"")
        z.writestr("d/f.txt", b"zip data")
    zl = duop("l", work / "z.zip").stdout.decode().splitlines()
    assert len(zl) == 2 and zl[0].endswith(" d/") and zl[1].split()[1] == "8" and zl[1].endswith(" d/f.txt"), zl
    print("[PASS] CA1. l lists every member in name order: type and permissions, size, date, name, link targets (tar, tar.zst, zip)")


def test_test(work: Path) -> None:
    sample_tar(work / "t.tar")
    r = duop("t", work / "t.tar")
    assert r.returncode == 0 and b"OK" in r.stdout, (r.returncode, r.stdout, r.stderr)
    with zipfile.ZipFile(work / "bad.zip", "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("good.txt", b"fine " * 100)
        z.writestr("broken.txt", b"will break " * 200)
    b = bytearray((work / "bad.zip").read_bytes())
    i = b.index(b"broken.txt") + len(b"broken.txt") + 20                          # inside the deflate data of the second member
    b[i] ^= 0xFF
    (work / "bad.zip").write_bytes(bytes(b))
    r = duop("t", work / "bad.zip")
    assert r.returncode == 1 and b"1" in r.stdout and b"broken.txt" in r.stdout + r.stderr, (r.returncode, r.stdout, r.stderr)
    (work / "plain.txt").write_bytes(b"not an archive\n" * 10)
    for p in (work / "plain.txt", work / "missing.tar"):
        r = duop("t", p)
        assert r.returncode == 2 and r.stdout == b"" and str(p.name).encode() in r.stderr, (p, r.returncode, r.stderr)
    print("[PASS] CA2. t: OK and exit 0 for a good archive, the damaged member named and exit 1, errors on stderr and exit 2")


def tree_of(d: Path) -> dict[str, bytes | str]:
    out = {}
    for p in sorted(d.rglob("*")):
        rel = p.relative_to(d).as_posix()
        out[rel] = ("->" + os.readlink(p)) if p.is_symlink() else (p.read_bytes() if p.is_file() else "dir")
    return out


def test_extract(work: Path) -> None:
    sample_tar(work / "x.tar")
    r = duop("x", work / "x.tar", work / "out")
    assert r.returncode == 0, (r.stdout, r.stderr)
    got = tree_of(work / "out")
    assert got["top/a.txt"] == b"alpha\n" and got["top/hard"] == b"alpha\n" and got["top/link"] == "->a.txt" and got["top/sub/b.bin"] == bytes(range(256)) * 4, got
    assert os.stat(work / "out/top/run.sh").st_mode & 0o100, "the mode comes along"
    (work / "out/top/a.txt").write_bytes(b"mine\n")
    r = duop("x", work / "x.tar", work / "out")
    assert r.returncode == 1 and (work / "out/top/a.txt").read_bytes() == b"mine\n" and b"Kept" in r.stdout, (r.returncode, r.stdout)
    r = duop("x", work / "x.tar", work / "one", "top/sub/b.bin")
    assert r.returncode == 0 and set(tree_of(work / "one")) == {"top", "top/sub", "top/sub/b.bin"}, tree_of(work / "one")
    (work / "cwd").mkdir()
    assert duop("x", work / "x.tar", cwd=work / "cwd").returncode == 0 and (work / "cwd/top/a.txt").is_file()
    with tarfile.open(work / "evil.tar", "w") as t:
        ti = tarfile.TarInfo("../escape.txt")
        ti.size = 4
        t.addfile(ti, io.BytesIO(b"evil"))
        ti = tarfile.TarInfo("ok.txt")
        ti.size = 2
        t.addfile(ti, io.BytesIO(b"ok"))
    (work / "ev").mkdir()
    r = duop("x", work / "evil.tar", work / "ev")
    assert r.returncode == 1 and not (work / "escape.txt").exists() and (work / "ev/ok.txt").read_bytes() == b"ok" and b"Skipped" in r.stdout, (r.returncode, r.stdout)
    print("[PASS] CA3. x unpacks exactly, keeps what is there (exit 1), takes named members, defaults to the current folder, skips '..'")


def test_create(work: Path) -> None:
    base = work / "base"
    for name, data in {"proj/a.c": b"int a;\n", "proj/b.o": b"\x7fELF", "proj/.git/HEAD": b"ref", "proj/doc/readme": b"read me\n" * 50, "other.txt": b"o"}.items():
        p = base / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
    out = work / "p.tar.zst"
    r = duop("a", out, "-C", base, "-1", "--exclude", "*.o", "--exclude=.git", "proj", "other.txt")
    assert r.returncode == 0 and out.is_file(), (r.returncode, r.stdout, r.stderr)
    subprocess.run(["zstd", "-tq", str(out)], check=True)
    names = subprocess.run(["tar", "--zstd", "-tf", str(out)], check=True, capture_output=True, text=True).stdout.split()
    assert sorted(n.rstrip("/") for n in names) == ["other.txt", "proj", "proj/a.c", "proj/doc", "proj/doc/readme"], names
    assert b"Left out by the patterns: 2" in r.stdout, f"the summary counts what was left out: {r.stdout}"
    r = duop("a", out, "-C", base, "proj")
    assert r.returncode == 2 and b"exists" in r.stderr, (r.returncode, r.stderr)
    (work / "cwd").mkdir(exist_ok=True)
    (work / "cwd/f.txt").write_bytes(b"f")
    assert duop("a", "z.zip", "f.txt", cwd=work / "cwd").returncode == 0 and zipfile.ZipFile(work / "cwd/z.zip").read("f.txt") == b"f"
    for args in (["a", work / "q.tar", "/etc/hostname"], ["a", work / "q.tar", "-C", base, "../base/other.txt"], ["a", work / "q.tar"],
                 ["a", work / "q.rar", "-C", base, "other.txt"], ["a", work / "q.tar", "-C", base, "-x", "other.txt"]):
        r = duop(*args)
        assert r.returncode == 64 and not (work / "q.tar").exists() and not (work / "q.rar").exists(), (args, r.returncode, r.stderr)
    print("[PASS] CA4. a: -C, level and --exclude make exactly the expected archive; an existing one is kept (exit 2); bad names / options are usage (64)")


def interrupted(args: list, cwd: Path, watch: Path) -> int:
    """Starts duop, sends SIGINT as soon as it has begun writing below watch (or after 2 s), returns its exit status."""
    p = subprocess.Popen([str(DUOP), *map(str, args)], cwd=cwd, env=ENV, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    end = time.monotonic() + 2
    while time.monotonic() < end and p.poll() is None and not any(watch.iterdir()):
        time.sleep(0.005)
    time.sleep(0.05)
    p.send_signal(signal.SIGINT)
    p.communicate(timeout=60)
    return p.returncode


def test_interrupt(work: Path) -> None:
    with tarfile.open(work / "many.tar", "w") as t:                         # 20000 small members: unpacking takes a while
        for i in range(20000):
            ti = tarfile.TarInfo(f"many/d{i // 1000:02}/f{i:05}.txt")
            data = b"%05d " % i * 170
            ti.size = len(data)
            t.addfile(ti, io.BytesIO(data))
    (work / "dst").mkdir()
    rc = interrupted(["x", work / "many.tar", work / "dst"], work, work / "dst")
    left = [p.name for p in (work / "dst").rglob("*") if "duop" in p.name]
    bad = [p for p in (work / "dst").rglob("*.txt") if p.read_bytes() != b"%05d " % int(p.stem[1:]) * 170]
    assert rc == 130 and not left and not bad, (rc, left[:5], bad[:5])
    assert sum(1 for _ in (work / "dst").rglob("*.txt")) < 20000, "the unpack stopped early"
    (work / "src").mkdir()
    subprocess.run(["tar", "-xf", str(work / "many.tar"), "-C", str(work / "src")], check=True)
    (work / "out").mkdir()
    rc = interrupted(["a", work / "out" / "big.tar.zst", "-C", work / "src", "many"], work, work / "out")
    assert rc == 130 and list((work / "out").iterdir()) == [], (rc, list((work / "out").iterdir()))
    print("[PASS] CA5. Ctrl+C during x and a: exit 130, no temporary file, no archive, no partial file")


def test_ukrainian(work: Path) -> None:
    sample_tar(work / "u.tar")
    r = duop("x", work / "u.tar", work / "uo", "--lang", "uk")
    r2 = duop("x", work / "u.tar", work / "uo2", env={"LANG": "uk_UA.UTF-8"})
    assert r.returncode == 0 and "Розпаковано".encode() in r.stdout and "Розпаковано".encode() in r2.stdout, (r.stdout, r2.stdout)
    print("[PASS] CA6. --lang uk / LANG=uk_UA: the summary is in Ukrainian")


def main() -> None:
    assert DUOP.is_file(), "build ./duop first (make test depends on it): the test does not run make, other tests may be building meanwhile"
    work = Path(tempfile.mkdtemp(prefix="cli_arc_"))
    try:
        for i, t in enumerate((test_list, test_test, test_extract, test_create, test_interrupt, test_ukrainian)):
            d = work / f"t{i}"
            d.mkdir()
            t(d)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print("ALL CLI ARCHIVE TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
