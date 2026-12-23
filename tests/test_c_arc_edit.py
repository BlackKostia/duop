#!/usr/bin/env python3
"""src/fs/arc_edit.c (+ arc_pack.c edit hook, arc_pack_out.c replace mode): changing an existing archive (docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 7).

ED1 delete in tar / tar.gz / tar.zst / zip: a folder with everything below it, a file, several entries; the rest is exactly as it was (order, data,
    modes, times, link targets); a hard link whose target leaves becomes a file with its data; the archive keeps its permissions
ED2 rename: a folder (its members and the hard links into it follow), a file moved into a new folder; a taken name (-EEXIST), a name inside itself
    or with ".." (-EINVAL) change nothing
ED3 add files and folders from disk at the top and into a folder: names the archive holds are kept (not replaced) and counted, a folder that exists
    is not written twice
ED4 refusals leave the archive byte for byte and no temporary file: a .tar.xz / .deb (-EROFS), a cut tar (-EBADMSG), an encrypted zip member
    (-EOPNOTSUPP), nothing matched (-ENOENT), the archive behind a symlink (-ELOOP)
ED5 the archive changed between reading and replacing: -ESTALE, the other writer's version stays;  ED6 a zip member stored uncompressed (an EPUB's
    mimetype) stays stored and first;  ED7 SIGKILL at any moment of a rewrite: the archive is the old one or the complete new one
ED8 aarch64 (qemu-user) writes the same bytes;  ED9 mutation check (tests/arc_edit_mut.py)
"""

import io
import os
import signal
import shutil
import subprocess
import sys
import tarfile
import time
import zipfile
from pathlib import Path

import arcpack_support as S
import arcunp_support as U
import c_harness as H

DEL, REN, ADD = 1, 2, 3
SRCS = ["tests/harness/arcedit_cli.c", "src/fs/arc_edit.c", *[s for s in S.SRCS if s != "tests/harness/arcpack_cli.c"], *U.SRCS_ENGINE]
MT = 1_700_000_000
FILES = [("top/", None, 0o755, ""), ("top/a.txt", b"alpha\n" * 50, 0o640, ""), ("top/sub/", None, 0o750, ""), ("top/sub/b.bin", bytes(range(256)) * 9, 0o644, ""),
         ("top/sub/c.txt", b"gamma\n", 0o600, ""), ("top/link", None, 0o777, "a.txt"), ("top/subway.txt", b"not below sub\n", 0o644, ""),
         ("keep.txt", b"keep me\n" * 3, 0o644, "")]


def build(work: Path, arch: str = "x86_64", srcs: list[str] | None = None) -> Path:
    return S.build(work, arch, list(dict.fromkeys(srcs or SRCS)))


def make(path: Path, kind: str, hard: bool = True) -> None:
    """The sample archive: kind tar / tgz / tzst / zip."""
    if kind == "zip":
        with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
            for name, data, mode, link in FILES:
                zi = zipfile.ZipInfo(name, (2023, 11, 14, 22, 13, 20))
                zi.external_attr = ((0o120000 if link else 0o040000 if data is None else 0o100000) | mode) << 16
                z.writestr(zi, link.encode() if link else data or b"", zipfile.ZIP_DEFLATED if data else zipfile.ZIP_STORED)
        return
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w") as t:
        for name, data, mode, link in FILES + ([("top/hard", None, 0o640, "=top/a.txt")] if hard else []):
            ti = tarfile.TarInfo(name)
            ti.mode, ti.mtime = mode, MT
            if link.startswith("="):
                ti.type, ti.linkname = tarfile.LNKTYPE, link[1:]
            elif link:
                ti.type, ti.linkname = tarfile.SYMTYPE, link
            elif data is None:
                ti.type = tarfile.DIRTYPE
            else:
                ti.size = len(data)
            t.addfile(ti, io.BytesIO(data) if data else None)
    raw = buf.getvalue()
    if kind == "tgz":
        import gzip
        raw = gzip.compress(raw, mtime=0)
    elif kind == "tzst":
        raw = subprocess.run(["zstd", "-q", "-c"], input=raw, capture_output=True, check=True).stdout
    path.write_bytes(raw)


def members(path: Path) -> list[tuple]:
    """(name, kind, mode, data or link target) in archive order."""
    if path.suffix == ".zip":
        with zipfile.ZipFile(path) as z:
            assert z.testzip() is None
            out = []
            for i in z.infolist():
                mode = i.external_attr >> 16
                kind = "dir" if i.is_dir() else "sym" if (mode & 0o170000) == 0o120000 else "file"
                out.append((i.filename.rstrip("/"), kind, mode & 0o7777, z.read(i) if kind != "dir" else b""))
            return out
    with S.open_tar(path) as t:
        out = []
        for m in t:
            kind = "dir" if m.isdir() else "sym" if m.issym() else "hard" if m.islnk() else "file"
            out.append((m.name, kind, m.mode & 0o7777, m.linkname if m.issym() or m.islnk() else (t.extractfile(m).read() if m.isfile() else b"")))
        return out


def run(exe: Path, lines: list[str], arch: str = "x86_64") -> list[dict]:
    res = H.run(arch, exe, [], ("\n".join(lines) + "\n").encode(), timeout=300)
    assert res.returncode == 0, res.stderr[-300:]
    return [{k: int(v) for k, v in (t.split("=") for t in ln.split()[1:])} for ln in res.stdout.decode().splitlines() if ln.startswith("E ")]


def edit(exe: Path, archive: Path, op: int, to: str, folder: str, *entries: str, level: int = 6) -> dict:
    return run(exe, ["\t".join(["E", str(archive), str(op), str(level), to, folder, *entries])])[0]


EXT = {"tar": ".tar", "tgz": ".tar.gz", "tzst": ".tar.zst", "zip": ".zip"}
QUIET = False                                                              # the mutation check runs the checks without their messages


def ok(msg: str) -> None:
    if not QUIET:
        print(msg)


def test_delete(exe: Path, w: Path) -> None:
    for kind in ("tar", "tgz", "tzst", "zip"):
        a = w / f"d{EXT[kind]}"
        make(a, kind)
        os.chmod(a, 0o600)
        before = members(a)
        r = edit(exe, a, DEL, "-", "top/", "sub")
        assert r["rc"] == 0 and r["removed"] == 3, (kind, r)
        after = members(a)
        assert after == [m for m in before if m[0] != "top/sub" and not m[0].startswith("top/sub/")], (kind, after)
        assert os.stat(a).st_mode & 0o777 == 0o600, "the archive keeps its permissions"
        assert not [p for p in w.iterdir() if "duop-part" in p.name]
        if kind != "zip":
            r = edit(exe, a, DEL, "-", "top/", "a.txt")
            got = {m[0]: m for m in members(a)}
            assert r["rc"] == 0 and "top/a.txt" not in got and got["top/hard"][1:] == ("file", 0o640, b"alpha\n" * 50), (kind, got.get("top/hard"))
        r = edit(exe, a, DEL, "-", "", "keep.txt", "top")
        assert r["rc"] == 0 and members(a) == [], (kind, r, members(a))
    dup = io.BytesIO()
    with tarfile.open(fileobj=dup, mode="w") as t:                       # the same name twice: the later one is what counts
        for name, data in (("dup.txt", b"first"), ("other.txt", b"o"), ("dup.txt", b"second")):
            ti = tarfile.TarInfo(name)
            ti.size = len(data)
            t.addfile(ti, io.BytesIO(data))
    (w / "dup.tar").write_bytes(dup.getvalue())
    assert edit(exe, w / "dup.tar", DEL, "-", "", "other.txt")["rc"] == 0 and members(w / "dup.tar") == [("dup.txt", "file", 0o644, b"second")]
    ok("[PASS] ED1. delete a folder, a file, several entries in tar / tar.gz / tar.zst / zip; the rest is exact; a hard link keeps its data")


def test_rename(exe: Path, w: Path) -> None:
    for kind in ("tar", "zip"):
        a = w / f"r{EXT[kind]}"
        make(a, kind)
        before = {m[0]: m for m in members(a)}
        r = edit(exe, a, REN, "moved", "top/", "sub")
        got = {m[0]: m for m in members(a)}
        assert r["rc"] == 0 and r["renamed"] == 3 and "top/sub" not in got and got["top/moved/b.bin"][1:] == before["top/sub/b.bin"][1:], (kind, r, sorted(got))
        r = edit(exe, a, REN, "z/a2.txt", "top/", "a.txt")
        got = {m[0]: m for m in members(a)}
        assert r["rc"] == 0 and got["top/z/a2.txt"][3] == b"alpha\n" * 50, (kind, sorted(got))
        if kind == "tar":
            assert got["top/hard"][1:] == ("hard", 0o640, "top/z/a2.txt"), got["top/hard"]
        if kind == "zip":                                                  # a folder that exists only through the names below it
            with zipfile.ZipFile(w / "imp.zip", "w") as z:
                z.writestr("imp/x.txt", b"x")
                z.writestr("y.txt", b"y")
            assert edit(exe, w / "imp.zip", REN, "imp", "", "y.txt")["rc"] == -17
        snap = a.read_bytes()
        for to, entry, err in (("keep.txt", "top", -17), ("top/inner", "top", -22), ("../out", "keep.txt", -22), ("ok", "nothere", -2)):
            r = edit(exe, a, REN, to, "", entry)
            assert r["rc"] == err and a.read_bytes() == snap, (kind, to, entry, r)
    ok("[PASS] ED2. rename a folder (links follow) and move a file into a new folder; taken / inside itself / '..' / missing change nothing")


def test_add(exe: Path, w: Path) -> None:
    src = w / "disk"
    for name, data in {"new.txt": b"new\n", "top/a.txt": b"would replace\n", "top/fresh.txt": b"fresh\n", "dir2/x.txt": b"x\n"}.items():
        p = src / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
    for kind in ("tzst", "zip"):
        a = w / f"a{EXT[kind]}"
        make(a, kind)
        r = edit(exe, a, ADD, "", str(src), "new.txt", "top", "dir2")
        got = {m[0]: m for m in members(a)}
        assert r["rc"] == 0 and r["existing"] == 1 and got["top/a.txt"][3] == b"alpha\n" * 50 and got["top/fresh.txt"][3] == b"fresh\n", (kind, r)
        assert got["new.txt"][3] == b"new\n" and got["dir2/x.txt"][3] == b"x\n" and [m[0] for m in members(a)].count("top") == 1, (kind, sorted(got))
        r = edit(exe, a, ADD, "top/sub/", str(src), "new.txt")
        assert r["rc"] == 0 and {m[0]: m for m in members(a)}["top/sub/new.txt"][3] == b"new\n", (kind, r)
    ok("[PASS] ED3. add files and folders at the top and into a folder; names the archive holds are kept and counted; no folder twice")


def test_refusals(exe: Path, w: Path) -> None:
    import lzma
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w") as t:
        ti = tarfile.TarInfo("f.txt")
        ti.size = 3000
        t.addfile(ti, io.BytesIO(b"abc" * 1000))
    cases = {"x.tar.xz": lzma.compress(raw.getvalue()), "p.deb": b"!<arch>\ndebian-binary   0           0     0     100644  4         `\n2.0\n",
             "cut.tar": raw.getvalue()[:1500]}                                  # the archive ends inside the member's data
    make(w / "enc.zip", "zip")
    b = bytearray((w / "enc.zip").read_bytes())
    for sig in (b"PK\x03\x04", b"PK\x01\x02"):                              # the "encrypted" flag on every member
        i = 0
        while (i := b.find(sig, i)) >= 0:
            b[i + (6 if sig == b"PK\x03\x04" else 8)] |= 1
            i += 4
    cases["enc.zip"] = bytes(b)
    junk = io.BytesIO()
    with tarfile.open(fileobj=junk, mode="w") as t:
        ti = tarfile.TarInfo("fifo")
        ti.type = tarfile.FIFOTYPE
        t.addfile(ti)
        ti = tarfile.TarInfo("f.txt")
        ti.size = 3
        t.addfile(ti, io.BytesIO(b"abc"))
    cases["fifo.tar"] = junk.getvalue()
    cases["garbage.tar"] = raw.getvalue()[:512 + 3072] + b"\x01" * 512                 # a whole member, then a block that is no header
    zb = io.BytesIO()
    with zipfile.ZipFile(zb, "w") as z:
        z.writestr("f.txt", b"ppmd? no", zipfile.ZIP_STORED)
    pm = bytearray(zb.getvalue())
    for sig, off in ((b"PK\x03\x04", 8), (b"PK\x01\x02", 10)):            # method 98 (PPMd): not one we decode
        i = pm.find(sig)
        pm[i + off] = 98
    cases["ppmd.zip"] = bytes(pm)
    want = {"x.tar.xz": -30, "p.deb": -30, "cut.tar": -74, "enc.zip": -95, "fifo.tar": -95, "garbage.tar": -74, "ppmd.zip": -95}
    for name, data in cases.items():
        (w / name).write_bytes(data)
        r = edit(exe, w / name, DEL, "-", "", "f.txt" if name not in ("enc.zip", "fifo.tar") else "keep.txt" if name == "enc.zip" else "f.txt")
        assert r["rc"] == want[name] and (w / name).read_bytes() == data, (name, r)
    make(w / "ok.tar", "tar")
    snap = (w / "ok.tar").read_bytes()
    assert edit(exe, w / "ok.tar", DEL, "-", "", "absent")["rc"] == -2 and (w / "ok.tar").read_bytes() == snap
    os.symlink("ok.tar", w / "via.tar")
    assert edit(exe, w / "via.tar", DEL, "-", "", "keep.txt")["rc"] == -40 and (w / "ok.tar").read_bytes() == snap and (w / "via.tar").is_symlink()
    assert not [p for p in w.iterdir() if "duop-part" in p.name], list(w.iterdir())
    ok("[PASS] ED4. .tar.xz / .deb (-EROFS), a cut tar (-EBADMSG), encrypted members (-EOPNOTSUPP), no match, a symlink: unchanged, nothing left")


def test_stale_and_stored(exe: Path, w: Path) -> None:
    make(w / "s.tar", "tar")
    res = run(exe, ["S", "\t".join(["E", str(w / "s.tar"), "1", "6", "-", "", "keep.txt"])])
    assert res[0]["rc"] == -116 and (w / "s.tar").read_bytes()[:1] == b"x" and not [p for p in w.iterdir() if "duop-part" in p.name], res
    ok("[PASS] ED5. the archive changed before the rename: -ESTALE, the other writer's version stays, nothing left")
    with zipfile.ZipFile(w / "book.epub", "w") as z:
        z.writestr(zipfile.ZipInfo("mimetype"), b"application/epub+zip", zipfile.ZIP_STORED)
        z.writestr("OEBPS/a.xhtml", b"<html>" * 300, zipfile.ZIP_DEFLATED)
        z.writestr("OEBPS/drop.css", b"p{}" * 100, zipfile.ZIP_DEFLATED)
    b = bytearray((w / "book.epub").read_bytes())
    cd = b.find(b"PK\x01\x02")                                          # mimetype as an MS-DOS zip writes it: no Unix permissions at all
    b[cd + 5] = 0
    b[cd + 38:cd + 42] = bytes(4)
    (w / "book.epub").write_bytes(bytes(b))
    assert edit(exe, w / "book.epub", DEL, "-", "OEBPS/", "drop.css")["rc"] == 0
    with zipfile.ZipFile(w / "book.epub") as z:
        infos = z.infolist()
        assert infos[0].filename == "mimetype" and infos[0].compress_type == zipfile.ZIP_STORED and infos[1].compress_type == zipfile.ZIP_DEFLATED, infos
        assert (infos[0].external_attr >> 16) & 0o777 == 0o644, "a member without Unix permissions reads (and stays) 0644"
    ok("[PASS] ED6. a stored member (an EPUB's mimetype) stays stored and first; the others stay compressed")


def packed_bytes(path: Path) -> dict[str, tuple]:
    """zip: what a member is as it is stored: method, CRC-32, size and packed bytes"""
    raw, out = path.read_bytes(), {}
    with zipfile.ZipFile(path) as z:
        for i in z.infolist():
            at = i.header_offset + 30 + int.from_bytes(raw[i.header_offset + 26:i.header_offset + 28], "little") + int.from_bytes(raw[i.header_offset + 28:i.header_offset + 30], "little")
            out[i.filename] = (i.compress_type, i.CRC, i.file_size, raw[at:at + i.compress_size])
    return out


def test_zip_as_packed(exe: Path, w: Path) -> None:
    a, note = w / "m.zip", "made by hand\nсвій коментар".encode()
    text = b"".join(b"line %d of the text\n" % (i * 7919 % 1000) for i in range(4000))
    with zipfile.ZipFile(a, "w") as z:
        for name, method, level in (("d1.txt", zipfile.ZIP_DEFLATED, 1), ("d9.txt", zipfile.ZIP_DEFLATED, 9), ("lz.txt", zipfile.ZIP_LZMA, None),
                                    ("bz.txt", zipfile.ZIP_BZIP2, None), ("st.txt", zipfile.ZIP_STORED, None)):
            z.writestr(name, text, method, level)
        z.writestr("empty.txt", b"", zipfile.ZIP_DEFLATED)
        ln = zipfile.ZipInfo("ln")
        ln.external_attr = 0o120777 << 16
        z.writestr(ln, b"d1.txt" * 20, zipfile.ZIP_DEFLATED)
        z.writestr("gone.txt", text, zipfile.ZIP_DEFLATED)
        z.comment = note
    before = packed_bytes(a)
    (w / "new.txt").write_bytes(text)
    for op, to, arg, moved in ((DEL, "-", "gone.txt", None), (REN, "lzma.txt", "lz.txt", ("lz.txt", "lzma.txt"))):
        assert edit(exe, a, op, to, "", arg, level=0)["rc"] == 0
        before.pop("gone.txt", None)
        if moved:
            before[moved[1]] = before.pop(moved[0])
        assert packed_bytes(a) == before, f"operation {op}: every kept member keeps its method and its packed bytes"
        with zipfile.ZipFile(a) as z:
            assert z.testzip() is None and z.comment == note and all(z.read(n) == text for n in ("d1.txt", "bz.txt", "st.txt"))
        for tool in (["unzip", "-tqq", str(a)], ["7z", "t", str(a)]):
            if shutil.which(tool[0]):
                r = subprocess.run(tool, capture_output=True)
                assert r.returncode == 0 or (tool[0] == "unzip" and r.returncode == 81), (tool, r.stdout[-300:], r.stderr[-300:])
    assert edit(exe, a, ADD, "-", str(w), "new.txt")["rc"] == 0
    after = packed_bytes(a)
    assert after.pop("new.txt")[0] == zipfile.ZIP_DEFLATED and after == before
    with zipfile.ZipFile(a) as z:
        assert z.testzip() is None and z.comment == note and z.read("new.txt") == text
    ok("[PASS] ED10. zip: kept members keep their method and packed bytes (deflate, LZMA, bzip2, stored, a symlink), the comment stays")
    good = a.read_bytes()
    with zipfile.ZipFile(a) as z:
        at = z.getinfo("bz.txt").header_offset
    bad = bytearray(good)
    bad[at + 30 + 6 + 9 + 200] ^= 0x10
    st = bytearray(good)
    st[good.find(b"line 0 of", at + 60)] ^= 1                         # a stored member: only its CRC-32 tells
    sl = bytearray(good)
    sl[good.rfind(b"ln", 0, good.rfind(b"new.txt")) - 46 + 16] ^= 1      # the symlink's CRC-32 in the central directory
    for data, want in ((bad, (-74, -27)), (st, (-74,)), (sl, (-74,))):              # damaged bzip2 data may also decode to more than the member's size (-EFBIG)
        a.write_bytes(data)
        r = edit(exe, a, DEL, "-", "", "d1.txt")
        assert r["rc"] in want and a.read_bytes() == bytes(data), ("a damaged member is not taken over", r)
    ok("[PASS] ED11. zip: a member that does not decode or whose CRC-32 is wrong stops the edit, the archive is unchanged")


def test_sigkill(exe: Path, w: Path) -> None:
    big = w / "big.tar.zst"
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w") as t:
        for i in range(40):
            data = os.urandom(512 << 10)
            ti = tarfile.TarInfo(f"f{i:02}.bin")
            ti.size = len(data)
            t.addfile(ti, io.BytesIO(data))
    old = subprocess.run(["zstd", "-q", "-1", "-c"], input=raw.getvalue(), capture_output=True, check=True).stdout
    names_old = [f"f{i:02}.bin" for i in range(40)]
    seen = set()
    for delay in (0.01, 0.04, 0.08, 0.12, 0.16, 0.2, 0.25, 0.3, 0.6, 1.5):
        big.write_bytes(old)
        line = "\t".join(["E", str(big), "1", "1", "-", "", "f07.bin"]) + "\n"
        p = subprocess.Popen([str(exe)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        p.stdin.write(line.encode())
        p.stdin.close()                                                    # the harness reads its whole script first
        time.sleep(delay)
        p.send_signal(signal.SIGKILL)
        p.wait()
        if big.read_bytes() == old:
            seen.add("old")
        else:
            got = [m[0] for m in members(big)]
            assert got == [n for n in names_old if n != "f07.bin"], f"after a kill at {delay}s the archive is neither the old nor the new one"
            seen.add("new")
        for q in w.iterdir():
            if "duop-part" in q.name:
                q.unlink()                                                 # a killed run may leave its temporary sibling: never the real name
    assert seen == {"old", "new"}, f"the kills must land both before and after the rename: {seen}"
    ok(f"[PASS] ED7. SIGKILL during a rewrite: the archive is always the old one or the complete new one ({sorted(seen)})")


def test_aarch64(work: Path) -> None:
    if not H.available("aarch64"):
        print("[SKIP] ED8. aarch64 toolchain / qemu-user missing")
        return
    x86, a64 = build(work / "e86"), build(work / "e64", "aarch64")
    for kind in ("tzst", "zip"):
        for exe, tag in ((x86, "x"), (a64, "y")):
            make(work / f"{tag}{EXT[kind]}", kind)
        edit(x86, work / f"x{EXT[kind]}", REN, "moved", "top/", "sub")
        run(a64, ["\t".join(["E", str(work / f"y{EXT[kind]}"), "2", "6", "moved", "top/", "sub"])], "aarch64")
        assert (work / f"x{EXT[kind]}").read_bytes() == (work / f"y{EXT[kind]}").read_bytes(), kind
    ok("[PASS] ED8. qemu-aarch64 writes the same bytes")


def main() -> None:
    with H.workdir() as t:
        w = Path(t).resolve()
        exe = build(w / "x86")
        for i, test in enumerate((test_delete, test_rename, test_add, test_refusals, test_stale_and_stored, test_zip_as_packed, test_sigkill)):
            d = w / f"t{i}"
            d.mkdir()
            test(exe, d)
        test_aarch64(w / "a64")
        from arc_edit_mut import test_mutants
        test_mutants(w)
    print("ALL C ARC EDIT TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
