#!/usr/bin/env python3
"""A SIGKILL (power loss) while Duop unpacks or packs an archive must leave the disk consistent.

Both operations commit by atomic rename. The unpack worker streams each member into a temporary sibling
(.duop-part-*, O_EXCL), verifies its size and CRC, then renames it into place with RENAME_NOREPLACE -- so a crash
leaves either no member or a byte-complete one under its final name, never a truncated file and never an existing
file clobbered. The pack worker writes the whole archive to a .part sibling and renames it over the destination
only when it is finished -- so the destination is either absent or a complete, valid archive. In both cases the
source is never touched and nothing outside the destination changes; a crash leaves at most a harmless .part/.tmp.

This drives the faultlab crash kind (k:c:...): it SIGKILLs the worker at every write-path syscall of the op.

AU1 unpack under crash: the archive is intact, every committed member is byte-exact, the sweep spans extraction
AP1 pack under crash: the destination is absent or a valid archive, the source is intact, the sweep spans the rename
"""

from __future__ import annotations

import io
import os
import shutil
import sys
import tarfile
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools/faultlab"))
import campaign  # noqa: E402
import flab  # noqa: E402

ALT_F9, ALT_F5 = b"\x1b[20;3~", b"\x1b[15;3~"
MEMBERS = {"file1.txt": b"alpha-" * 500, "sub/file2.txt": b"bravo-" * 700}
WRITE_PATH = (257, 1, 74, 316, 263)   # openat write fsync renameat2 unlinkat
MAXK = 14


def _fixture(xpack: bool) -> tuple:
    base = Path(tempfile.mkdtemp(prefix="arccrash.", dir="/dev/shm"))
    left, right, home = base / "L", base / "R", base / "home"
    for d in (left, right, home):
        d.mkdir()
    (right / "keep.txt").write_text("r\n")
    if xpack:
        for name, data in MEMBERS.items():
            p = left / name
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(data)
    else:
        with tarfile.open(left / "box.tar", "w") as t:
            for name, data in MEMBERS.items():
                ti = tarfile.TarInfo(name)
                ti.size = len(data)
                t.addfile(ti, io.BytesIO(data))
    return base, left, right, home


def _session(base, left, right, home, rule):
    argv = [flab.FAULTLAB, "-o", str(base / "rep.txt")] + (["-r", rule] if rule else [])
    argv += ["--", flab.DUOP, str(left), str(right)]
    return flab.Session(argv, str(left), {"HOME": str(home)})


def unpack_run(rule: str) -> dict:
    base, left, right, home = _fixture(False)
    s = _session(base, left, right, home, rule)
    try:
        s.wait_for(lambda: s.on_screen("box.tar"), 3.0)
        s.send(flab.K_DOWN, 0.1)
        s.send(ALT_F9, 0.4)             # unpack dialog, prefilled with the right pane
        s.send(b"\r", 0.5)
        s.drain(0.6)
        s.send(flab.K_F10, 0.15)
        s.wait_exit(2.0)
        s.drain(0.1)
        tar_ok = (left / "box.tar").read_bytes() == (base_tar := _tar_bytes())
        keep_ok = (right / "keep.txt").read_text() == "r\n"
        committed = {p.name: p.read_bytes() for p in right.rglob("*")           # a .duop-part-* sibling left by a crash is harmless
                     if p.is_file() and p.name != "keep.txt" and not p.name.startswith(".duop-part")}
        want = {Path(k).name: v for k, v in MEMBERS.items()}
        bad = not tar_ok or not keep_ok or any(committed[n] != want[n] for n in committed if n in want) \
            or any(n not in want for n in committed)
        full = sum(1 for n in want if committed.get(n) == want[n])
        counts = flab.parse_report(base / "rep.txt")["counts"] if rule == "" else {}
        return {"rule": rule, "bad": bad, "state": "done" if full == len(want) else "partial", "counts": counts}
    finally:
        s.close()
        shutil.rmtree(base, ignore_errors=True)


def _tar_bytes() -> bytes:
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w") as t:
        for name, data in MEMBERS.items():
            ti = tarfile.TarInfo(name)
            ti.size = len(data)
            t.addfile(ti, io.BytesIO(data))
    return buf.getvalue()


def pack_run(rule: str) -> dict:
    base, left, right, home = _fixture(True)
    s = _session(base, left, right, home, rule)
    try:
        s.wait_for(lambda: s.on_screen("file1.txt"), 3.0)
        s.send(flab.K_DOWN, 0.1)       # cursor onto file1.txt
        s.send(ALT_F5, 0.4)            # pack dialog, prefilled ...file1.txt.tar.zst
        s.send(b"\x7f" * 7, 0.1)       # delete "tar.zst"
        s.send(b"zip", 0.2)            # -> file1.txt.zip (Python can validate it)
        s.send(b"\r", 0.6)
        s.drain(0.6)
        s.send(flab.K_F10, 0.15)
        s.wait_exit(2.0)
        s.drain(0.1)
        src_ok = (left / "file1.txt").read_bytes() == MEMBERS["file1.txt"] and (right / "keep.txt").read_text() == "r\n"
        zips = list(right.rglob("*.zip"))
        valid = None
        for z in zips:
            try:
                valid = zipfile.ZipFile(z).testzip() is None and bool(zipfile.ZipFile(z).namelist())
            except Exception:
                valid = False
        bad = not src_ok or valid is False
        counts = flab.parse_report(base / "rep.txt")["counts"] if rule == "" else {}
        return {"rule": rule, "bad": bad, "state": "done" if zips else "none", "counts": counts}
    finally:
        s.close()
        shutil.rmtree(base, ignore_errors=True)


def _plan(counts: dict) -> list[str]:
    jobs = []
    for nr in WRITE_PATH:
        cnt = counts.get("child", {}).get(nr, 0)
        for k in campaign.sample_k(cnt, MAXK) if cnt else []:
            jobs.append(f"k:c:{nr}:{k}:1:0:any")
    return jobs


def _sweep(run, label: str, span: set) -> None:
    base = run("")
    assert not base["bad"] and base["state"] in ("done",), ("clean run must succeed", label, base)
    plan = _plan(base["counts"])
    assert plan, ("no worker write-path syscalls counted", label)
    with campaign.ProcessPoolExecutor(min(6, os.cpu_count() or 2)) as pool:
        res = list(pool.map(run, plan))
    bad = [r["rule"] for r in res if r["bad"]]
    assert not bad, (label, bad)
    seen = {r["state"] for r in res}
    assert span <= seen, (label, "the sweep did not span the commit (saw %s)" % seen)
    print(f"[PASS] {label}. {len(res)} crash points: consistent, sweep spans the commit")


def main() -> int:
    if not shutil.which("gcc"):
        print("[SKIP] no gcc for the injector")
        return 0
    flab.ensure_faultlab()
    _sweep(unpack_run, "AU1 unpack", {"done", "partial"})
    _sweep(pack_run, "AP1 pack", {"done", "none"})
    print("ALL ARCHIVE CRASH-CONSISTENCY TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
