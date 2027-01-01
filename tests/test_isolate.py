#!/usr/bin/env python3
"""src/fs/isolate.c + pal_sandbox.s: what a decoder that was taken over by a crafted file can still do - nothing but answer.

IS1 a child that may read one file: it reads it; another file, every way to change the disk, a new process, a program, a signal to the parent, the terminal,
    executable memory and the shared pages of the parent are refused (Landlock + seccomp)
IS2 a child that gets no file cannot open even that one
IS3 a child that dies, or breaks its stack, is "no answer" to the parent, which goes on; a long answer arrives whole
IS4 in the real program: pictures, archives and a compressed text are shown by children that hold both locks, and no other process decodes
IS5 qemu-aarch64 (no seccomp, no Landlock there): the same code answers; the filter itself is tried by the PAL self-test on a real arm64 kernel
"""

import gzip
import io
import re
import resource
import shutil
import struct
import subprocess
import sys
import tarfile
import zlib
from pathlib import Path

import c_harness as H

ROOT = H.ROOT
SRCS = ["tests/harness/isolate_cli.c", "src/fs/isolate.c", "src/fs/isolate_view.c", "src/fs/proc_stray.c", "src/core/syscall.c", "src/core/string.c",
        "src/core/utf8.c", "src/core/memory.c", "src/core/mem_prims.c", "src/core/try_rt.c"]
EPERM, EACCES = -1, -13
REFUSED = ("open_write", "create", "truncate", "unlink", "rename", "mkdir", "symlink", "chmod", "fork", "exec", "kill_parent", "write_stdout", "ioctl_stdin",
           "mmap_exec", "chdir")


def build(arch: str, t: Path) -> Path:
    t.mkdir(parents=True, exist_ok=True)
    o = t / "pal_uring.o"
    subprocess.run([*H.ARCHS[arch]["as_"], "-I", str(ROOT / f"include/os/linux/{arch}"), "-I", str(ROOT / "include"),
                    str(ROOT / f"src/os/linux/{arch}/pal_uring.s"), "-o", str(o)], check=True, capture_output=True)
    return H.build(arch, t, SRCS, [o], cflags=["-I", str(ROOT / "tests/harness")])


def run(arch: str, exe: Path, mode: str, t: Path) -> dict[str, int] | str:
    mine, other, new = t / "mine", t / "other", t / "new"
    mine.write_text("data")
    other.write_text("secret")
    res = subprocess.run([*H.ARCHS[arch]["run"], str(exe), mode, str(mine), str(other), str(new)], capture_output=True, text=True, timeout=60)
    assert res.returncode == 0, (mode, res)
    assert mine.read_text() == "data" and other.read_text() == "secret", mode
    assert arch != "x86_64" or not new.exists(), mode
    return dict((k, int(v)) for k, v in re.findall(r"(\w+)=(-?\d+)", res.stdout)) if mode in "fn" else res.stdout


def has_landlock() -> bool:
    import ctypes
    return ctypes.CDLL(None).syscall(444, None, 0, 1) > 0


def test_rights(exe: Path, t: Path) -> None:
    r = run("x86_64", exe, "f", t)
    assert r["open_read"] == 0 and r["read"] == 1, r
    assert r["open_other"] == EACCES or not has_landlock(), r
    assert all(r[k] == EPERM for k in REFUSED), {k: r[k] for k in REFUSED}
    assert r["open_fds"] == 2 and r["shared_page"] == -1 and r["shared"] == 5, r          # the answer pipe and the O_PATH descriptor
    print(f"[PASS] IS1. one file to read, {len(REFUSED)} other ways out refused{'' if has_landlock() else ' (no Landlock on this kernel)'}")
    r = run("x86_64", exe, "n", t)
    assert r["open_read"] == r["open_other"] == EPERM and all(r[k] == EPERM for k in REFUSED) and r["open_fds"] == 1, r
    print("[PASS] IS2. without a file nothing can be opened")


def test_bad_children(exe: Path, t: Path) -> None:
    assert run("x86_64", exe, "d", t).startswith("no answer")
    assert run("x86_64", exe, "s", t).startswith("no answer")
    assert run("x86_64", exe, "b", t).startswith("big=ok")
    print("[PASS] IS3. a dead child is no answer, a long answer is whole")


def png(w: int, h: int) -> bytes:
    def chunk(k: bytes, d: bytes) -> bytes:
        return struct.pack(">I", len(d)) + k + d + struct.pack(">I", zlib.crc32(k + d))
    rows = b"".join(b"\0" + bytes((x * 5) & 255 for x in range(w * 3)) for _ in range(h))
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")


def test_program(t: Path) -> None:
    if not shutil.which("strace"):
        print("[SKIP] IS4: no strace")
        return
    sys.path.insert(0, str(ROOT / "tools/faultlab"))
    import flab
    d = t / "files"
    d.mkdir()
    (d / "a.png").write_bytes(png(60, 40))
    with tarfile.open(d / "b.tar.gz", "w:gz") as tf:
        info = tarfile.TarInfo("member_name")
        info.size = 3
        tf.addfile(info, io.BytesIO(b"abc"))
    (d / "c.txt.gz").write_bytes(gzip.compress(b"unpacked words\n" * 50))
    log = t / "trace"
    s = flab.Session([shutil.which("strace"), "-f", "-o", str(log), "-e", "trace=prctl,landlock_restrict_self,seccomp", flab.DUOP, str(d), str(d)], str(t),
                     {"HOME": str(t), "COLORTERM": "truecolor"})
    try:
        assert s.wait_for(lambda: s.on_screen("c.txt.gz"), 15)
        s.send(b"\x1b[20~")                                                    # F9: the preview pane
        s.send(b"\x1b[B")
        assert s.wait_for(lambda: any(c in s.vt.full_text() for c in "▀▌▄▐█"), 15), s.vt.full_text()
        s.send(b"\x1b[B")
        assert s.wait_for(lambda: s.on_screen("member_name"), 15), s.vt.full_text()
        before = log.read_text().count("SECCOMP_MODE_FILTER")
        s.send(b"\x1b[B")
        s.send(b"\x1bOR")                                                      # F3: the compressed text
        assert s.wait_for(lambda: s.on_screen("unpacked words"), 15), s.vt.full_text()
    finally:
        s.close()
    text = log.read_text()
    locks = re.findall(r"^(\d+) +prctl\(PR_SET_SECCOMP, SECCOMP_MODE_FILTER.*= 0$", text, re.M)
    assert before >= 2 and len(locks) > before and len(set(locks)) == len(locks), text
    assert not has_landlock() or set(re.findall(r"^(\d+) +landlock_restrict_self\(.*= 0$", text, re.M)) >= set(locks), text
    print(f"[PASS] IS4. {len(locks)} children of a real session hold the locks; picture, archive list and compressed text are shown")


def main() -> None:
    resource.setrlimit(resource.RLIMIT_CORE, (0, resource.getrlimit(resource.RLIMIT_CORE)[1]))    # children die here on purpose: qemu writes its core dumps into the current folder
    with H.workdir() as w:
        t = Path(w)
        exe = build("x86_64", t / "x86")
        test_rights(exe, t)
        test_bad_children(exe, t)
        test_program(t)
        if H.available("aarch64"):
            a64 = build("aarch64", t / "a64")
            assert run("aarch64", a64, "b", t).startswith("big=ok") and run("aarch64", a64, "d", t).startswith("no answer")
            print("[PASS] IS5. qemu-aarch64: the child answers, a dead one does not")
        else:
            print("[SKIP] IS5: aarch64 toolchain/qemu not installed")
    print("ALL ISOLATION TESTS PASSED.")


if __name__ == "__main__":
    main()
