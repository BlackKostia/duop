#!/usr/bin/env python3
"""Archives inside archives (src/fs/archive_vfs.c): Enter on a member whose name says "archive" extracts it next to the private temp folder
(a folder of its own, the member's own name, so the pane title reads naturally and the worker can open it for F5 / unpack), opens it as a
virtual folder over the outer one, and ".." at its root returns to the outer archive with the cursor on the member. Two levels deep at most.

NE1 a .tar.gz in a .zip: entered, its members extract with their bytes, ".." returns to the zip on the member, ".." again leaves the zip
NE2 a .tar.xz in a .deb (ar): data.tar.xz of a package is browsed
NE3 three levels (zip in zip in zip): the first two open, the third is not entered (r=0: shown as a file); a member that is not an archive
    (r=0), a damaged inner archive (r=4, the outer folder stays), an inner name that says archive but holds text (r=4, as it is on disk)
NE4 the temporary folders of nested archives are gone after ".." and when the program quits while two levels deep (arc_nest_cleanup_all)
NE7 an inner archive whose size passes ARC_OPEN_TGZ_MAX (the zip says 600 MiB) is not extracted: r=5, the zip stays, nothing is left
NE5 qemu-aarch64 gives the x86_64 output;  NE6 mutation check of the nested part of archive_vfs.c
"""

import gzip
import io
import os
import struct
import subprocess
import sys
import tarfile
import tempfile
import zlib
from pathlib import Path

import c_harness as H
import test_c_arc_vfs as V
from archive_fixtures import Expect, tar_bytes, zip_bytes
from test_c_arc_detect import kids

INNER = [Expect("in/a.txt", data=b"alpha nested\n"), Expect("b.bin", data=bytes(range(256)) * 10)]


def txz(entries: list[Expect]) -> bytes:
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:xz") as t:
        for e in entries:
            ti = tarfile.TarInfo(e.name)
            ti.size, ti.mtime = len(e.data), 1700000000
            t.addfile(ti, io.BytesIO(e.data))
    return buf.getvalue()


def ar(members: dict[str, bytes]) -> bytes:
    out = b"!<arch>\n"
    for n, d in members.items():
        out += f"{n:<16}{1700000000:<12}{0:<6}{0:<6}{0o100644:<8o}{len(d):<10}".encode() + b"`\n" + d + (b"\n" if len(d) % 2 else b"")
    return out


def claim_size(z: bytes, size: int) -> bytes:
    """The zip with the uncompressed size of its one member set to `size` in both headers: the index believes it, the data stays small."""
    b = bytearray(z)
    b[22:26] = struct.pack("<I", size)                                             # local header
    cd = b.index(b"PK\x01\x02")
    b[cd + 24:cd + 28] = struct.pack("<I", size)                                   # central directory
    return bytes(b)


def tree(d: Path) -> None:
    tgz = gzip.compress(tar_bytes(INNER), 6, mtime=0)
    lvl4 = zip_bytes([Expect("deepest.txt", data=b"four down")])
    lvl3 = zip_bytes([Expect("level4.zip", data=lvl4)])
    lvl2 = zip_bytes([Expect("level3.zip", data=lvl3)])
    (d / "outer.zip").write_bytes(zip_bytes([Expect("inner.tar.gz", data=tgz), Expect("notes.txt", data=b"just text"), Expect("level2.zip", data=lvl2),
                                             Expect("bad.tar.gz", data=b"\x1f\x8b\x08\x00 broken" * 20), Expect("fake.zip", data=b"plain words"),
                                             Expect("zip.dat", data=lvl4)]))
    (d / "pkg.deb").write_bytes(ar({"debian-binary": b"2.0\n", "control.tar.xz": txz([Expect("control", data=b"Package: x\n")]),
                                    "data.tar.xz": txz([Expect("usr/bin/tool", data=b"#!/bin/sh\n")])}))
    (d / "huge.zip").write_bytes(claim_size(zip_bytes([Expect("big.tar.gz", data=gzip.compress(tar_bytes(INNER), 6, mtime=0))]), 600 << 20))


def run(exe: Path, script: str, arch: str = "x86_64") -> list[str]:
    res = subprocess.run([*H.ARCHS[arch]["run"], str(exe)], input=("T\n" + script).encode(), capture_output=True, timeout=300,
                         env={"PATH": "/usr/bin:/bin"})
    assert res.returncode == 0, res.stderr[-300:]
    lines = res.stdout.decode(errors="backslashreplace").splitlines()
    tmp = Path(lines[0][len("T dir="):]) if lines and lines[0].startswith("T dir=") else None
    left = sorted(p.name for p in tmp.glob("nest*")) if tmp and tmp.is_dir() else []          # after the process ended
    return lines[1:] + [f"left={left}"]


SCRIPT_1 = ("E outer.zip\nE inner.tar.gz\nO\nE in\nX a.txt\nU\nX b.bin\nU\nU\n")
SCRIPT_2 = ("E pkg.deb\nE data.tar.xz\nE usr\nE bin\nX tool\nU\nU\nU\nU\n")
SCRIPT_4 = "E huge.zip\nE big.tar.gz\nK\nL\n"
SCRIPT_3 = ("E outer.zip\nE notes.txt\nE bad.tar.gz\nE fake.zip\nE zip.dat\nE level2.zip\nE level3.zip\nE level4.zip\nL\nK\nF\nK\n")


def scenario(exe: Path, d: Path, tmp: Path, arch: str = "x86_64") -> list[list[str]]:
    outs = []
    for s in (SCRIPT_1, SCRIPT_2, SCRIPT_3, SCRIPT_4):
        outs.append(run(exe, f"N {d}\n" + s, arch))
    return outs


def check(outs: list[list[str]], d: Path, quiet: bool = False) -> None:
    say = (lambda *_: None) if quiet else print                                    # noqa: E731
    o = outs[0]
    assert o[1].startswith("E r=1 ") and o[2].startswith("E r=1 ") and set(kids(o[2])) == {b"in", b"b.bin"}, o[1:3]
    assert "/inner.tar.gz " in o[2] and o[3] == f"O orig={d}" and o[4].startswith("E r=1 "), (o[2][:120], o[3], o[4][:80])
    assert o[5] == f"X r=0 len=13 crc={zlib.crc32(b'alpha nested' + bytes([10]))}", o[5]
    assert o[7] == f"X r=0 len=2560 crc={zlib.crc32(bytes(range(256)) * 10)}", o[7]
    up = o[8]                                                                      # ".." at the inner root: back in the zip, on the member
    assert up.startswith("U r=") and "outer.zip" in up and b"inner.tar.gz" in kids(up), up[:160]
    names = [n for n in kids(up)]
    assert int(up.split()[1][2:]) == sorted(names).index(b"inner.tar.gz") + 1, (up[:120], names)
    assert o[9].startswith("U r=") and " vm=0 " in o[9] and o[-1] == "left=[]", (o[9][:80], o[-1])
    say("[PASS] NE1. a .tar.gz in a .zip is entered, its members extract exactly, '..' returns to the zip on the member, '..' again leaves it")
    o = outs[1]
    assert o[2].startswith("E r=1 ") and set(kids(o[2])) == {b"usr"} and o[5] == f"X r=0 len=10 crc={zlib.crc32(b'#!/bin/sh' + bytes([10]))}", o[1:6]
    assert o[-1] == "left=[]", o[-1]
    say("[PASS] NE2. data.tar.xz of a .deb is browsed as a folder")
    o = outs[2]
    assert o[2].startswith("E r=0 ") and o[3].startswith("E r=4 ") and "outer.zip" in o[3] and o[4].startswith("E r=4 ") and o[5].startswith("E r=0 "), o[2:6]
    assert o[6].startswith("E r=1 ") and set(kids(o[6])) == {b"level3.zip"} and o[7].startswith("E r=1 ") and set(kids(o[7])) == {b"level4.zip"}, o[6:8]
    assert o[8].startswith("E r=0 ") and o[9].startswith("L") and b"level4.zip" in kids(o[9]), o[8:10]           # a third level: shown as a file
    assert o[10:13] == ["K nest=2", "F", "K nest=0"], o[10:13]                    # leaving every archive at once removes both levels
    assert o[-1] == "left=[]", o[-1]                                               # the pane closed two levels deep: everything removed
    say("[PASS] NE3. two levels open, a third is not entered; text, a damaged inner archive, a fake one and a zip named .dat are not entered")
    say("[PASS] NE4. the temporary folders of nested archives are gone after '..' and when the program quits two levels deep")
    o = outs[3]
    assert o[1].startswith("E r=1 ") and o[2].startswith("E r=5 ") and "huge.zip" in o[2] and o[3] == "K nest=0", o[1:4]
    assert o[4].startswith("L") and b"big.tar.gz" in kids(o[4]) and o[-1] == "left=[]", (o[4][:80], o[-1])
    say("[PASS] NE7. an inner archive larger than the limit is not extracted: 'too large', the zip stays, nothing left behind")


MUTANTS = [
    ("depth", "if (depth >= ARC_NEST_MAX || arc_type_by_name(name) <= 0) return 0;", "if (depth > ARC_NEST_MAX || arc_type_by_name(name) <= 0) return 0;"),
    ("by name", "if (depth >= ARC_NEST_MAX || arc_type_by_name(name) <= 0) return 0;", "if (depth >= ARC_NEST_MAX) return 0;"),
    ("leave", "    if (v->parent) return nest_leave(m, v);\n", "\n"),
    ("cleanup", "        nest_unlink(v->file, v->sub);                                   /* sub: scratch now */", ""),
    ("quit cleanup", "        if (v) nest_unlink(v->file, v->sub);", ""),
    ("chain", "        vfs_release(v);\n        v = outer;", "        vfs_release(v);\n        v = nullptr;\n        (void)outer;"),
    ("failed open kept", "    if (made && rc != 1 && rc != 3) nest_unlink(path, dir);", ""),
    ("outer restored", "        } else {\n            m->arc_ctx = outer;", "        } else {\n            (void)outer;"),
    ("too large", "it->size > ARC_OPEN_TGZ_MAX ? 5 : ", ""),
    ("real folder", "            (void)str_copy(v->orig, outer->orig, PATH_MAX);           /* unpack destinations stay relative to the real folder */", ""),
]


def test_mutants(w: Path, d: Path) -> None:
    src = (H.ROOT / "src/fs/archive_vfs.c").read_text()
    survivors = []

    def job(i: int, name: str, old: str, new: str):
        def go() -> None:
            assert old in src, f"mutation anchor vanished: {name}"
            p = w / f"m{i}" / "archive_vfs.c"
            p.parent.mkdir(parents=True)
            p.write_text(src.replace(old, new, 1))
            try:
                exe = V.build(w / f"mx{i}", vfs=[str(p) if v == "src/fs/archive_vfs.c" else v for v in V.VFS])
                outs = scenario(exe, d, w / f"mrun{i}")
                check(outs, d, quiet=True)                                          # every expectation still holds: the mutant survived
                survivors.append(name)
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError):
                pass
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {survivors}"
    print(f"[PASS] NE6. {len(MUTANTS)}/{len(MUTANTS)} mutants of the nested part of archive_vfs.c are noticed")


def main() -> int:
    with H.workdir() as w:
        w = Path(w).resolve()
        d = w / "d"
        d.mkdir()
        tree(d)
        exe = V.build(w / "x86")
        outs = scenario(exe, d, w / "run")
        check(outs, d)
        if H.available("aarch64"):
            a = scenario(V.build(w / "a64", "aarch64"), d, w / "run64", "aarch64")
            check(a, d, quiet=True)
            print("[PASS] NE5. qemu-aarch64 gives the x86_64 output")
        test_mutants(w, d)
    print("ALL C ARC NEST TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
