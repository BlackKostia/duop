#!/usr/bin/env python3
"""src/fs/arc_oci.c: the whiteouts of a container image layer (docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 5) - ".wh.<name>" is shown as <name>, a whiteout (a character device in the
folder listing, never extracted, never created by an unpack); ".wh..wh..opq" keeps its name; other ".wh..wh.*" names, folders, links and look-alikes are left alone.

OC1 a layer with whiteouts at every depth, an opaque marker, aufs bookkeeping, look-alike names (a folder, a link, a longer name, a bare ".wh."): the index equals the model
OC2 the same layer as .tar, .tar.gz, .tar.zst, .tar.xz in the virtual folder: whiteouts are character devices of size 0, others unchanged; extracting a whiteout is refused,
    an ordinary member extracts;  OC3 an unpack leaves no whiteout and no file of the layer's other members out
OC4 aarch64 (qemu-user) equals x86_64;  OC5 mutation check
"""

import gzip
import io
import lzma
import os
import shutil
import subprocess
import sys
import tarfile
import zlib
from pathlib import Path

import arcunp_support as US
import c_harness as H
import test_c_arc_vfs as V
from test_c_arc_detect import kids
from test_c_arc_tar import lines, parse as tar_parse, want_line

ROOT = H.ROOT
SRC = "src/fs/arc_oci.c"
SRCS = ["tests/harness/arcparse_cli.c", "src/fs/arc_tar.c", SRC, "src/fs/arc_index.c", "src/core/hash.c", "src/core/string.c", "src/core/utf8.c",
        "src/core/memory.c", "src/core/syscall.c", "src/core/try_rt.c", "src/core/mem_prims.c"]
WHITEOUT, SPECIAL, SYM, DIR = 128, 32, 2, 1
S_IFCHR = 0o020000

# (name in the tar, kind, data) and what the index must make of it: (shown name, flags)
LAYER = [
    ("bin/", "dir", b"", "bin/", DIR),
    ("bin/sh", "file", b"#!shell\n", "bin/sh", 0),
    ("etc/", "dir", b"", "etc/", DIR),
    ("etc/passwd", "file", b"root:x:0:0\n", "etc/passwd", 0),
    ("etc/.wh.shadow", "file", b"", "etc/shadow", WHITEOUT | SPECIAL),
    (".wh.removed.txt", "file", b"", "removed.txt", WHITEOUT | SPECIAL),
    ("var/cache/.wh..wh..opq", "file", b"", "var/cache/.wh..wh..opq", WHITEOUT | SPECIAL),
    ("deep/er/est/.wh.gone", "file", b"", "deep/er/est/gone", WHITEOUT | SPECIAL),
    (".wh..wh.plnk/", "dir", b"", ".wh..wh.plnk/", DIR),
    (".wh..wh.plnk/1.1", "file", b"aufs hard link store", ".wh..wh.plnk/1.1", 0),
    (".wh..wh.orph/note", "file", b"x", ".wh..wh.orph/note", 0),
    (".wh..wh.aufs", "file", b"aufs", ".wh..wh.aufs", 0),
    ("a/.wh.", "file", b"bare prefix", "a/.wh.", 0),
    ("dir.wh.x", "file", b"not a prefix", "dir.wh.x", 0),
    (".wh.adir/", "dir", b"", ".wh.adir/", DIR),
    (".wh.alink", "symlink", b"target", ".wh.alink", SYM),
    ("x/.wh.with-data", "file", b"whiteouts have no data", "x/with-data", WHITEOUT | SPECIAL),
    ("x/.wh.é", "file", b"", "x/é", WHITEOUT | SPECIAL),
]


def layer_tar() -> tuple[bytes, list[str]]:
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.PAX_FORMAT) as tf:
        for name, kind, data, _, _ in LAYER:
            ti = tarfile.TarInfo(name.rstrip("/"))
            ti.mtime = 1700000000
            if kind == "dir":
                ti.type, ti.mode = tarfile.DIRTYPE, 0o755
            elif kind == "symlink":
                ti.type, ti.linkname, ti.mode = tarfile.SYMTYPE, data.decode(), 0o777
            else:
                ti.size, ti.mode = len(data), 0o644
            tf.addfile(ti, io.BytesIO(data) if kind == "file" else None)
    raw = buf.getvalue()
    want = []
    with tarfile.open(fileobj=io.BytesIO(raw)) as tf:
        for ti, (_, kind, data, shown, flags) in zip(tf, LAYER):
            if kind == "symlink":
                want.append(want_line(shown.encode(), SYM, 0, ti.offset_data, 1700000000, 0o777, link=data))
            else:
                want.append(want_line(shown.encode(), flags if flags & WHITEOUT or kind == "dir" else 0, 0 if flags & WHITEOUT or kind == "dir" else len(data), ti.offset_data, 1700000000,
                                      0o755 if kind == "dir" else 0o644))
    return raw, lines(want)


def build(work: Path, arch: str = "x86_64", srcs: list[str] | None = None) -> Path:
    work.mkdir(parents=True, exist_ok=True)
    return H.build(arch, work, srcs or SRCS, cflags=["-I", str(ROOT / "tests/harness"), "-DWITH_TAR", "-DWITH_OCI"])


def test_index(exe: Path, work: Path) -> tuple[Path, list[str]]:
    raw, want = layer_tar()
    p = work / "layer.tar"
    p.write_bytes(raw)
    blk = tar_parse(exe, [p], kind="O")[0]
    assert blk[0].startswith("O rc=0 ") and " dmg=0 " in blk[0], blk[0]
    assert blk[1:] == want, [(a, b) for a, b in zip(blk[1:], want) if a != b][:3]
    print(f"[PASS] OC1. a layer of {len(LAYER)} members: {sum(1 for m in LAYER if m[4] & WHITEOUT)} whiteouts renamed and flagged, the opaque marker and all look-alikes untouched")
    return p, want


def make_layers(d: Path, raw: bytes) -> None:
    d.mkdir()
    (d / "layer.tar").write_bytes(raw)
    (d / "layer.tar.gz").write_bytes(gzip.compress(raw, 6, mtime=0))
    (d / "layer.tar.xz").write_bytes(lzma.compress(raw, format=lzma.FORMAT_XZ))
    if shutil.which("zstd"):
        (d / "layer.tar.zst").write_bytes(subprocess.run(["zstd", "-q", "-c"], input=raw, capture_output=True, check=True).stdout)


def test_vfs(exe: Path, work: Path, raw: bytes) -> Path:
    d = work / "vfs"
    make_layers(d, raw)
    names = sorted(os.listdir(d))
    script = f"N {d}\n"
    for n in names:
        script += f"E {n}\nM removed.txt\nX removed.txt\nX .wh..wh.plnk\nE etc\nM shadow\nX shadow\nX passwd\nM passwd\nU\nU\n"
    out = V.run(exe, script)[1:]
    for k, n in enumerate(names):
        o = out[k * 11:(k + 1) * 11]
        assert o[0].startswith("E r=1 ") and kids(o[0])[b"removed.txt"] == ("f", 0) and b".wh.removed.txt" not in kids(o[0]), (n, o[0][:200])
        assert int(o[1].split("=")[1]) & 0o170000 == S_IFCHR and int(o[5].split("=")[1]) & 0o170000 == S_IFCHR and int(o[8].split("=")[1]) & 0o170000 == 0o100000, (n, o[1], o[5], o[8])
        assert o[2] == "X r=-22" and o[3].startswith("X r=-"), (n, o[2:4])                      # a whiteout is refused; so is a folder
        assert o[4].startswith("E r=1 ") and kids(o[4])[b"shadow"] == ("f", 0) and kids(o[4])[b"passwd"] == ("f", 11), (n, o[4][:160])
        assert o[6] == "X r=-22" and o[7] == f"X r=0 len=11 crc={zlib.crc32(b'root:x:0:0' + chr(10).encode())}", (n, o[6:8])
    print(f"[PASS] OC2. {len(names)} layers (tar, gz, xz, zst): whiteouts list as character devices of size 0, are refused by F3 and extract nothing; ordinary members extract")
    return d


def test_unpack(work: Path, d: Path) -> None:
    exe = US.build(work / "ux86")
    o = work / "o"
    o.mkdir()
    res = US.run(exe, US.U(d / "layer.tar", o, smart=0))
    assert US.kv(res[0])["rc"] == 0, res[0]
    made = sorted(str(p.relative_to(o)) for p in o.rglob("*"))
    assert "removed.txt" not in made and "etc/shadow" not in made and ".wh.removed.txt" not in made and "etc/passwd" in made and ".wh..wh.plnk/1.1" in made, made
    assert not any(".wh..wh..opq" in m or m.endswith("gone") or m.endswith("with-data") for m in made), made
    print("[PASS] OC3. an unpack of a layer creates the real members and no whiteout (the folders of whiteouts exist only through their other members)")


def test_aarch64(x86: Path, work: Path, p: Path, d: Path) -> None:
    if not H.available("aarch64"):
        print("[SKIP] OC4. aarch64 toolchain / qemu-user missing")
        return
    assert tar_parse(build(work / "a64", "aarch64"), [p], "aarch64", kind="O") == tar_parse(x86, [p], kind="O"), "aarch64 and x86_64 disagree"
    script = f"N {d}\nE layer.tar\nL\nM removed.txt\nU\n"
    assert V.run(V.build(work / "a64v", "aarch64"), script, "aarch64") == V.run(V.build(work / "x64v"), script), "aarch64 and x86_64 disagree on the folder"
    print("[PASS] OC4. a layer lists identically under qemu-aarch64")


MUTANTS = [
    ("symlinks skipped", "ARC_F_UNSAFE | ARC_F_SYMLINK | ARC_F_HARDLINK", "ARC_F_UNSAFE | ARC_F_HARDLINK"),
    ("base name", "if (*p == '/') base = p + 1;", "if (false) base = p + 1;"),
    ("prefix", "if (__builtin_memcmp(base, WH, WH_LEN) || !base[WH_LEN]) continue;", "if (__builtin_memcmp(base, WH, WH_LEN)) continue;"),
    ("bare prefix", "|| !base[WH_LEN]) continue;", ") continue;"),
    ("aufs names", "if (!__builtin_memcmp(base + WH_LEN, \".wh.\", 4)) {", "if (false) {"),
    ("opaque marker", "if (str_cmp(base + WH_LEN, \".wh..opq\")) continue;", ""),
    ("name shortened", "__builtin_memmove(base, base + WH_LEN, rest);", ""),
    ("name tail", "size_t rest = str_len(base + WH_LEN) + 1;", "size_t rest = str_len(base + WH_LEN);"),
    ("flags", "it->flags |= ARC_F_WHITEOUT | ARC_F_SPECIAL;", "it->flags |= ARC_F_SPECIAL;"),
    ("special", "it->flags |= ARC_F_WHITEOUT | ARC_F_SPECIAL;", "it->flags |= ARC_F_WHITEOUT;"),
    ("size", "it->size = it->comp_size = 0;", ""),
]


def test_mutants(work: Path, p: Path) -> None:
    text = (ROOT / SRC).read_text()
    for name, old, _ in MUTANTS:
        assert old in text, f"mutation anchor vanished: {name}"
    base = tar_parse(build(work / "mbase"), [p], kind="O")
    survivors: list[str] = []

    def job(i: int, name: str, old: str, new: str):
        def go() -> None:
            md = work / f"m{i}"
            md.mkdir()
            q = md / "arc_oci.c"
            q.write_text(text.replace(old, new, 1))
            try:
                exe = H.build("x86_64", md, [str(q) if s == SRC else s for s in SRCS], cflags=["-I", str(ROOT / "tests/harness"), "-DWITH_TAR", "-DWITH_OCI"])
                same = tar_parse(exe, [p], kind="O", timeout=30) == base
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError):
                same = False
            if same:
                survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {sorted(survivors)}"
    print(f"[PASS] OC5. {len(MUTANTS)}/{len(MUTANTS)} mutants of arc_oci.c are noticed")


def main() -> None:
    with H.workdir() as t:
        w = Path(t).resolve()
        exe = build(w / "x86")
        p, _ = test_index(exe, w)
        d = test_vfs(V.build(w / "vfs86"), w, p.read_bytes())
        test_unpack(w, d)
        test_aarch64(exe, w, p, d)
        test_mutants(w, p)
    print("ALL C ARC OCI TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
