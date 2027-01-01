#!/usr/bin/env python3
"""src/fs/arc_open_bg.c + arc_open_task.c + arc_limits.c (docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 3): a compressed archive is unpacked into an
unlinked temporary file by the TaskWorker and entered when the worker is done - the UI never waits for the decoder - and the limits of the
archive layer come from duoprc (arc_open_max_mb, arc_mem_limit_mb, arc_bomb_ratio).

OB1 begin -> worker -> finish enters exactly what the synchronous open enters (tar.gz / tar.xz / tar.bz2 / tar.zst, plain .gz, an empty .gz),
    the worker reports every unpacked byte as progress and names the archive; plain tar / zip / non-archives / unsupported formats are decided at once
OB2 Esc: a cancelled worker leaves nothing entered (-ECANCELED), the temporary descriptor is closed; abort closes it too
OB3 limits: arc_open_max_mb refuses a bigger unpack (-EFBIG, "too large" = 5); a broken stream is "not readable" (4); a full disk is -ENOSPC
OB4 a pane that went somewhere else while the worker ran is left alone (0), also an archive pane
OB5 arc_limits_set: defaults, clamping, and what arc_mem_limit_mb does to an xz dictionary / a zstd window
OB6 aarch64 (qemu-user) gives the x86_64 output;  OB7 mutation check
"""

import gzip
import lzma
import shutil
import os
import subprocess
import sys
from pathlib import Path

import c_harness as H
import test_c_arc_vfs as V
from archive_fixtures import Expect, tar_bytes, zip_bytes
from test_c_arc_detect import ENTRIES, kids
from xz_support import xz

ROOT = H.ROOT
NEWSRC = ["src/fs/arc_open_bg.c", "src/fs/arc_open_task.c", "src/fs/arc_points.c", "src/fs/arc_open_index.c", "src/fs/arc_limits.c", "src/fs/arc_preview.c", "src/fs/arc_temp.c", "src/core/string_format.c"]
EBADMSG, EINVAL, EFBIG, ENOSPC, ECANCELED = -74, -22, -27, -28, -125
BIG = tar_bytes([Expect("zeros.bin", data=bytes(3 << 20)), Expect("t.txt", data=b"text")])      # 3 MiB unpacked, a few KiB packed


def bz(data: bytes) -> bytes:
    import bz2
    return bz2.compress(data, 1)


def build(work: Path, arch: str = "x86_64", srcs: list[str] | None = None, cflags: list[str] | None = None, vfs: list[str] | None = None,
          new: list[str] | None = None) -> Path:
    work.mkdir(parents=True, exist_ok=True)
    inc = ["-I", str(ROOT / f"include/os/linux/{arch}"), "-I", str(ROOT / "include")]
    uring = work / "pal_uring.o"
    subprocess.run([*H.ARCHS[arch]["as_"], *inc, str(ROOT / f"src/os/linux/{arch}/pal_uring.s"), "-o", str(uring)], check=True, capture_output=True)
    stub = work / "stubs.c"
    stub.write_text('#include "duop_task.h"\n#include "duop_tui.h"\nconst LangStrings *i18n_get(void) { return &lang_en_table; }\n'
                    'int g_task_parent_pid; TaskShared *g_task_shm;\n')
    allsrc = ["tests/harness/arcopen_cli.c", str(stub), *(vfs or V.VFS), *(srcs or NEWSRC), *(new or V.NEW), *V.MODS, *[c for c in V.CORE if c not in V.MODS]]
    return H.build(arch, work, list(dict.fromkeys(allsrc)), [uring], cflags=["-I", str(ROOT / "tests/harness"), "-I", str(ROOT / "build"), *(cflags or [])])


def fixtures(d: Path) -> None:
    d.mkdir(parents=True, exist_ok=True)
    tar = tar_bytes(ENTRIES)
    files = {"a.tar.gz": gzip.compress(tar, 6, mtime=0), "b.tar.xz": xz(tar), "c.tar.bz2": bz(tar), "e.gz": gzip.compress(b"plain payload\n" * 50, 6, mtime=1_600_000_000),
             "empty.gz": gzip.compress(b"", 6, mtime=0), "plain.tar": tar, "plain.zip": zip_bytes(ENTRIES), "note.txt": b"just text\n" * 40,
             "x.rar": b"Rar!\x1a\x07\x01\x00" + bytes(60), "big.tar.gz": gzip.compress(BIG, 6, mtime=0), "bad.tar.gz": gzip.compress(tar, 6, mtime=0)[:20] + b"\xff" * 200,
             "cut.tar.xz": xz(tar)[:-30], "dict.tar.xz": lzma.compress(tar, format=lzma.FORMAT_XZ, check=lzma.CHECK_CRC32,
                                                                      filters=[{"id": lzma.FILTER_LZMA2, "preset": 1, "dict_size": 64 << 20}])}
    if shutil.which("zstd"):
        files["d.tar.zst"] = subprocess.run(["zstd", "-q", "-c", "-3"], input=tar, capture_output=True, check=True).stdout
        files["wide.tar.zst"] = subprocess.run(["zstd", "-q", "-c", "-3", "--long=27"], input=tar, capture_output=True, check=True).stdout
    for n, b in files.items():
        (d / n).write_bytes(b)
    (d / "other").mkdir(exist_ok=True)


def lines(exe: Path, script: str, arch: str = "x86_64") -> list[str]:
    return V.run(exe, script, arch)


def tail(line: str) -> str:
    return line[line.index(" path="):] if " path=" in line else line


def test_equal_to_sync(exe: Path, d: Path) -> None:
    names = ["a.tar.gz", "b.tar.xz", "c.tar.bz2", "e.gz", "empty.gz", *(["d.tar.zst"] if (d / "d.tar.zst").exists() else [])]
    for n in names:
        out = lines(exe, f"N {d}\nE {n}\nU\nB {n}\nW\nF\n")
        e, b, w, f = out[1], out[3], out[4], out[5]
        assert e.startswith("E r=1 "), (n, e[:90])
        assert b.startswith("B r=7 fd=1 type="), (n, b)
        assert w.startswith("W rc=0 done=") and w.endswith(f" name={n}"), (n, w)
        assert f.startswith("F r=1 fd=0 ") and tail(f) == tail(e), (n, f[:120], e[:120])
        unpacked = {"e.gz": len(b"plain payload\n" * 50), "empty.gz": 0}.get(n, len(tar_bytes(ENTRIES)))
        assert int(w.split("done=")[1].split()[0]) == unpacked, (n, w)
    assert kids(lines(exe, f"N {d}\nB e.gz\nW\nF\n")[3]) == {b"e": ("f", 700)}
    print(f"[PASS] OB1. begin / worker / finish enters what the synchronous open enters ({len(names)} archives), with exact progress and the archive named")
    out = lines(exe, f"N {d}\nB plain.tar\nU\nB plain.zip\nU\nB note.txt\nB x.rar\nB nothing\n")
    assert out[1].startswith("B r=1 fd=0 ") and out[3].startswith("B r=1 fd=0 "), (out[1], out[3])       # nothing to unpack: entered at once
    assert out[5].startswith("B r=0 fd=0 ") and out[6].startswith("B r=6 fd=0 ") and out[7].startswith("B r=0 fd=0 "), out[5:]
    print("[PASS] OB1b. plain tar / zip are entered at once, a text file is not an archive (0), rar is not supported (6), no entry is 0")


def test_cancel_and_abort(exe: Path, d: Path) -> None:
    out = lines(exe, f"N {d}\nB a.tar.gz\nW c\nF\nL\nB a.tar.gz\nA\nB a.tar.gz\nW\nA\n")
    assert out[2] == f"W rc={ECANCELED} done=0 phase=2 name=a.tar.gz" and out[3].startswith(f"F r={ECANCELED} fd=0 ") and " vm=0 " in out[3], out[2:4]
    assert " vm=0 " in out[4], out[4]                                                                 # the pane is still the folder
    assert out[6] == "A fd=0" and out[9] == "A fd=0", out[6:]
    print("[PASS] OB2. a cancelled worker enters nothing (-ECANCELED), abort and finish both close the temporary descriptor")


def test_errors(exe: Path, d: Path) -> None:
    out = lines(exe, f"N {d}\nT 1 0 0\nB big.tar.gz\nW\nF\nT 4 0 0\nB big.tar.gz\nW\nF\nT 0 0 0\n"
                     f"B bad.tar.gz\nW\nF\nB cut.tar.xz\nW\nF\nB a.tar.gz\nD\nW\nF\n")
    assert out[3] == f"W rc={EFBIG} done=1048576 phase=2 name=big.tar.gz" and out[4].startswith("F r=5 fd=0 "), out[3:5]
    assert out[7].startswith("W rc=0 ") and out[8].startswith("F r=1 fd=0 "), out[7:9]
    assert out[11].startswith("W rc=-") and out[12].startswith("F r=4 fd=0 "), out[11:13]
    assert out[14].startswith("W rc=-") and out[15].startswith("F r=4 fd=0 "), out[14:16]
    assert out[18].startswith(f"W rc={ENOSPC} ") and out[19].startswith(f"F r={ENOSPC} fd=0 "), out[18:20]
    print("[PASS] OB3. arc_open_max_mb stops the unpack at the limit (-EFBIG, 5), a broken stream is 4, a full disk is -ENOSPC")


def test_stale(exe: Path, d: Path) -> None:
    out = lines(exe, f"N {d}\nB a.tar.gz\nW\nN {d}/other\nF\nN {d}\nB a.tar.gz\nW\nE b.tar.xz\nF\nL\n")
    assert out[4].startswith("F r=0 fd=0 ") and f"path={d}/other" in out[4] and " vm=0 " in out[4], out[4]
    assert out[9].startswith("F r=0 fd=0 ") and " vm=2 " in out[9] and "path=" in out[9], out[9]       # the pane entered another archive meanwhile: untouched
    print("[PASS] OB4. a pane that left the folder (or entered another archive) meanwhile is left alone")


def test_limits(exe: Path, d: Path) -> None:
    out = lines(exe, "T 0 0 0\nT 64 8 50\nT 5000000 5000 2000000\nT 1 1 1\n")
    assert out[0] == f"T open={1024 << 20} xz={256 << 20} zstd={128 << 20} ratio=1000", out[0]
    assert out[1] == f"T open={64 << 20} xz={8 << 20} zstd={8 << 20} ratio=50", out[1]
    assert out[2] == f"T open={1 << 40} xz={2048 << 20} zstd={2048 << 20} ratio=1000000", out[2]
    assert out[3] == f"T open={1 << 20} xz={1 << 20} zstd={1 << 20} ratio=10", out[3]
    out = lines(exe, f"N {d}\nE dict.tar.xz\nU\nT 0 8 0\nE dict.tar.xz\nB dict.tar.xz\nW\nF\nT 0 0 0\nE dict.tar.xz\n")
    assert out[1].startswith("E r=1 ") and out[4].startswith("E r=4 ") and out[6] == "W rc=-95 done=0 phase=2 name=dict.tar.xz" and out[7].startswith("F r=4 "), out[1:8]
    assert out[9].startswith("E r=1 "), out[9]
    if (d / "wide.tar.zst").exists():
        out = lines(exe, f"N {d}\nE wide.tar.zst\nU\nT 0 64 0\nE wide.tar.zst\nT 0 0 0\nE d.tar.zst\n")
        assert out[1].startswith("E r=1 ") and out[4].startswith("E r=4 ") and out[6].startswith("E r=1 "), out[1:7]
    print("[PASS] OB5. arc_limits_set: defaults, clamping, and arc_mem_limit_mb refuses an xz dictionary / a zstd window above it")


def script_all(d: Path) -> str:
    return (f"N {d}\nB a.tar.gz\nW\nF\nU\nB b.tar.xz\nW c\nF\nB c.tar.bz2\nW\nN {d}/other\nF\nN {d}\nT 1 0 0\nB big.tar.gz\nW\nF\nT 0 0 0\nB bad.tar.gz\nW\nF\n"
            f"B e.gz\nW\nF\nT 0 8 0\nE dict.tar.xz\n")


def test_aarch64(exe: Path, d: Path) -> None:
    if not H.available("aarch64"):
        print("[SKIP] OB6. no aarch64 toolchain / qemu")
        return
    arm = build(d.parent / "arm", "aarch64")
    assert lines(arm, script_all(d), "aarch64") == lines(exe, script_all(d)), "aarch64 differs"
    print("[PASS] OB6. aarch64 (qemu-user) gives the x86_64 output")


# Not mutated, being behaviourally equal: the empty-tar check of arc_source_adopt (the tar parser refuses an empty archive as well) and the
# virtual_mode test of arc_enter_begin (inside an archive arc_detect_file finds nothing and arc_enter_model gets the same call).
MUT_EXTRA = ("N {d}\nT 0 0 0\nB a.tar.gz\nD\nW\nF\nB plain.tar\nU\nB x.rar\nT 5000000 5000 2000000\nT 1 1 1\nT 0 0 0\n"
             "T 0 8 0\nE dict.tar.xz\nB dict.tar.xz\nW\nF\nT 0 64 0\nE wide.tar.zst\nT 0 0 0\nE dict.tar.xz\nU\n")


# (name, source file, anchor, replacement): each must change what the script of script_all (or the checks above) prints
MUTANTS = [
    ("cancel ignored", "arc_job.c", "if (fs_progress_cancelled()) return -ECANCELED;", ""),
    ("progress not counted", "arc_job.c", "if (j->shm) j->shm->done_bytes = base + w.len;", ""),
    ("cap ignored", "arc_open_task.c", ".max = g_arc_open_max,", ".max = CODEC_UNLIMITED,"),
    ("write error swallowed", "arc_job.c", "if (e < 0) return e;\n    r->n", "if (e < 0) return 0;\n    r->n"),
    ("phase not RUN", "arc_open_task.c", "shm->phase = TASK_PHASE_RUN;", ""),
    ("archive not named", "arc_open_task.c", "fs_progress_begin(job->src_dir);", ""),
    ("stale pane entered", "arc_open_bg.c", "if (m->virtual_mode != 0 || str_cmp(m->path, o->dir) != 0) {", "if (false) {"),
    ("fd kept on failure", "arc_open_bg.c", "if (result != 0) {\n        close_fd(o);", "if (result != 0) {"),
    ("fd kept for a stale pane", "arc_open_bg.c", "        close_fd(o);\n        return 0;", "        return 0;"),
    ("too big as unreadable", "archive_vfs.c", "return r == -EFBIG ? 5 :", "return r == -EFBIG ? 4 :"),
    ("opnotsupp as errno", "arc_open_bg.c", " || r == -EOPNOTSUPP || r == -EFBIG", " || r == -EFBIG"),
    ("errno swallowed", "arc_open_bg.c", "arc_open_code(r) : (int)r;", "arc_open_code(r) : 4;"),
    ("plain archive in background", "arc_open_bg.c", " || !arc_decoder_of(type)) return arc_enter_model", ") return arc_enter_model"),
    ("open limit unclamped", "arc_limits.c", "clamp32(open_max_mb, 1, 1u << 20)", "open_max_mb"),
    ("open default lost", "arc_limits.c", ": ARC_OPEN_MAX_MB) << 20", ": 1) << 20"),
    ("mem limit unclamped", "arc_limits.c", "clamp32(mem_limit_mb, 1, 2048)", "mem_limit_mb"),
    ("xz limit not set", "arc_limits.c", "g_xz_dict_max = (uint32_t)bytes;", ""),
    ("zstd limit not set", "arc_limits.c", "g_zstd_window_max = bytes;", ""),
    ("mem default lost", "arc_limits.c", "g_xz_dict_max = XZ_DICT_MAX;", ""),
    ("ratio unclamped", "arc_limits.c", "clamp32(bomb_ratio, 10, 1000000)", "bomb_ratio"),
    ("xz dictionary limit", "xz_dec.c", "h->dict > g_xz_dict_max ? -EOPNOTSUPP : 0", "0"),
    ("zstd window limit", "zstd_dec.c", "if (f->window > g_zstd_window_max) return -EOPNOTSUPP;", ""),
]


def test_mutants(w: Path, d: Path) -> None:
    base = lines(build(w / "mbase"), script_all(d) + MUT_EXTRA.format(d=d))
    survivors: list[str] = []

    def job(i: int, name: str, fn: str, old: str, new: str):
        def go() -> None:
            src = next(c for c in [*NEWSRC, *V.VFS, *V.NEW] if c.endswith("/" + fn))
            text = (ROOT / src).read_text()
            assert old in text and old != new, f"mutation anchor vanished: {name}"
            md = w / f"m{i}"
            md.mkdir()
            patched = md / fn
            patched.write_text(text.replace(old, new, 1))
            old_v, old_n, old_s = V.VFS[:], V.NEW[:], NEWSRC[:]
            try:
                exe = build(md, srcs=[str(patched) if c == src else c for c in NEWSRC], vfs=[str(patched) if c == src else c for c in V.VFS],
                            new=[str(patched) if c == src else c for c in V.NEW])
                same = lines(exe, script_all(d) + MUT_EXTRA.format(d=d)) == base
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError):
                same = False
            if same:
                survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {sorted(survivors)}"
    print(f"[PASS] OB7. {len(MUTANTS)}/{len(MUTANTS)} mutants of the background open and the limits are noticed")


def main() -> None:
    os.environ["XDG_CACHE_HOME"] = "/nonexistent/duop-no-cache"         # every open here goes through the worker: no index cache (tests/test_c_arc_cache.py)
    with H.workdir() as t:
        w = Path(t).resolve()
        d = w / "d"
        fixtures(d)
        exe = build(w / "x86")
        test_equal_to_sync(exe, d)
        test_cancel_and_abort(exe, d)
        test_errors(exe, d)
        test_stale(exe, d)
        test_limits(exe, d)
        test_aarch64(exe, d)
        test_mutants(w, d)
    print("ALL C ARC OPEN-IN-BACKGROUND TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
