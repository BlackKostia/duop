#!/usr/bin/env python3
"""src/fs/arc_preview.c (docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 3): the text the F9 preview pane shows for an archive - an info line (format, files,
folders, packed -> unpacked and the ratio), the zip methods / encrypted members / damage, the zip comment, then the members with their sizes. It never
decompresses a zip or a plain tar; a compressed tar is unpacked for its first 8 MiB only and says so.

PV1 zip: info line, methods, comment, members with sizes; ".." members are not listed; names with control bytes are made harmless
PV2 tar: folders without size, symlink targets, name order;  the same members in tar.gz / tar.xz / tar.bz2 / tar.zst show the same listing
PV3 a plain .gz is one member; an archive that unpacks past the preview budget says "only the beginning was read"
PV4 a full buffer: the listing stops with "more entries: N" and the counts add up; the buffer is never overrun; a tiny buffer gives nothing
PV5 damaged tar, encrypted zip members, several zip methods are reported
PV6 text, garbage named .zip, a 7z, a missing file and a FIFO are not archives (-1, nothing blocks)
PV7 aarch64 (qemu-user) gives the x86_64 text;  PV8 mutation check
"""

import bz2
import gzip
import os
import re
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

import c_harness as H
import test_c_arc_open_bg as B
import test_c_arc_vfs as V
from test_c_arc_ar import Ar
from archive_fixtures import Expect, many_entries, tar_bytes, zip_bytes, zip_encrypted_flag
from xz_support import xz

ROOT = H.ROOT
ENTRIES = [Expect("a.txt", data=b"AAA"), Expect("docs/", "dir"), Expect("docs/guide.md", data=b"# guide\n" * 100), Expect("link", "symlink", link="docs/guide.md"),
           Expect("sub/b.txt", data=b"BBB")]


def preview(exe: Path, path: Path, cap: int | None = None, arch: str = "x86_64") -> tuple[int, bool, list[str]]:
    """(bytes, guard intact, text lines) of the preview of path."""
    out = V.run(exe, f"{'Q' if cap else 'P'} {path}{f' {cap}' if cap else ''}\n", arch)
    head = out[0]
    n = int(head.split("n=")[1].split()[0])
    text = [V.unesc(ln[2:]).decode("utf-8", "replace") for ln in out[1:] if ln.startswith("| ")]
    return n, "guard=ok" in head, text[:-1] if text and text[-1] == "" else text                      # the text ends with a newline


def entries(lines: list[str]) -> list[str]:
    """the member lines: after the empty line that ends the header part"""
    return lines[lines.index("") + 1:] if "" in lines else []


def odd_method_zip() -> bytes:
    """A stored zip whose members claim method 6 (imploded): they are listed, with the method shown as '?'."""
    z = bytearray(zip_bytes([Expect("i1", data=b"implode"), Expect("i2", data=b"more")], zipfile.ZIP_STORED))
    for sig, off in ((b"PK\x03\x04", 8), (b"PK\x01\x02", 10)):
        i = 0
        while (i := z.find(sig, i)) >= 0:
            z[i + off] = 6
            i += 4
    return bytes(z)


def fixtures(d: Path) -> None:
    d.mkdir(parents=True, exist_ok=True)
    tar = tar_bytes(ENTRIES)
    zp = zip_bytes([Expect("a.txt", data=b"AAA"), Expect("b/", "dir"), Expect("b/c.txt", data=b"C" * 5000)], comment=b"hello\nworld")
    mixed = d / "mixed.zip"
    with zipfile.ZipFile(mixed, "w") as zf:
        zf.writestr("s.txt", b"s" * 100, compress_type=zipfile.ZIP_STORED)
        zf.writestr("d.txt", b"d" * 100, compress_type=zipfile.ZIP_DEFLATED)
        zf.writestr("b.txt", b"b" * 100, compress_type=zipfile.ZIP_BZIP2)
        zf.writestr("l.txt", b"l" * 100, compress_type=zipfile.ZIP_LZMA)
    evil = tar_bytes([Expect("x\x1b[31m\ny.txt", data=b"1"), Expect("../up.txt", data=b"2"), Expect("ok.txt", data=b"3")])
    files = {"a.zip": zp, "a.tar": tar, "a.tar.gz": gzip.compress(tar, 6, mtime=0), "a.tar.xz": xz(tar), "a.tar.bz2": bz2.compress(tar, 1), "e.gz": gzip.compress(b"plain payload\n" * 50, 6, mtime=0),
             "evil.tar": evil, "enc.zip": zip_encrypted_flag([Expect("s1", data=b"secret"), Expect("s2", data=b"secret2")]), "cut.tar": tar[:2300],
             "big.tar.gz": gzip.compress(tar_bytes([Expect("zeros.bin", data=bytes(12 << 20)), Expect("after.txt", data=b"x")]), 1, mtime=0),
             "many.tar": tar_bytes([*many_entries(5000), *[Expect(f"zz/../u{i}", data=b"1") for i in range(30)]]), "odd.zip": odd_method_zip(), "long.tar": tar_bytes([Expect("n" * 300 + ".txt", data=b"1")]), "text.txt": b"just text\n" * 50, "junk.zip": os.urandom(400), "x.7z": b"7z\xbc\xaf\x27\x1c" + bytes(60)}
    if shutil.which("zstd"):
        files["a.tar.zst"] = subprocess.run(["zstd", "-q", "-c", "-3"], input=tar, capture_output=True, check=True).stdout
    deb, lib = Ar(), Ar()
    for name, size in ((b"debian-binary/", 4), (b"control.tar.xz/", 100), (b"data.tar.xz/", 5000)):
        deb.add(name, bytes(size))
    lib.add(b"x.o/", bytes(30))
    lib.add(b"y.o/", bytes(40))
    files["p.deb"], files["l.a"] = bytes(deb.buf), bytes(lib.buf)
    for n, b in files.items():
        (d / n).write_bytes(b)
    os.mkfifo(d / "pipe.zip")


def test_zip(exe: Path, d: Path) -> None:
    n, guard, lines = preview(exe, d / "a.zip")
    assert n > 0 and guard
    assert re.fullmatch(r"ZIP · files: 2 · folders: 1 · \d+ B → 4\.8 K \(\d+\.\d×\)", lines[0]), lines[0]
    assert lines[1] == "deflate" and lines[2] == "Comment: hello world", lines[1:3]
    assert entries(lines)[:3] == ["     3 B  a.txt", "          b/", "   4.8 K  b/c.txt"], lines
    n, _, lines = preview(exe, d / "evil.tar")
    assert [ln for ln in lines if "up.txt" in ln] == [] and any(ln.endswith("  ok.txt") for ln in lines), lines
    assert any(ln.endswith("  x?[31m?y.txt") for ln in lines) and all("\x1b" not in ln for ln in lines), lines                       # no escape sequence, no line break
    assert lines[0].startswith("TAR · files: 2 · "), lines[0]                                                                       # the ".." member is not counted
    print("[PASS] PV1. zip: info line, methods, comment, sizes; unsafe members are left out; names with control bytes are harmless")


def test_tar_family(exe: Path, d: Path) -> None:
    _, _, tar = preview(exe, d / "a.tar")
    assert tar[0].startswith("TAR · files: 4 · folders: 1 · "), tar[0]
    assert entries(tar) == ["     3 B  a.txt", "          docs/", "   800 B  docs/guide.md", "          link -> docs/guide.md", "     3 B  sub/b.txt"], entries(tar)
    names = [(".tar.gz", "TAR.GZ"), (".tar.xz", "TAR.XZ"), (".tar.bz2", "TAR.BZ2")] + ([(".tar.zst", "TAR.ZST")] if (d / "a.tar.zst").exists() else [])
    for ext, kind in names:
        _, guard, lines = preview(exe, d / f"a{ext}")
        assert guard and lines[0].startswith(f"{kind} · files: 4 · folders: 1 · ") and entries(lines) == entries(tar), (ext, lines[:3])
    _, _, lines = preview(exe, d / "long.tar")
    assert entries(lines) == ["     1 B  " + "n" * 240 + "…"], entries(lines)                                                      # a long name is cut
    print(f"[PASS] PV2. tar: folders, symlinks, name order; {len(names)} compressed variants list the same members")


def test_single_and_partial(exe: Path, d: Path) -> None:
    _, _, lines = preview(exe, d / "e.gz")
    assert lines[0].startswith("GZIP · files: 1 · folders: 0 · ") and entries(lines) == ["   700 B  e"], lines
    _, _, lines = preview(exe, d / "big.tar.gz")
    assert lines[0].startswith("TAR.GZ · files: 1 · ") and "only the beginning was read" in lines[1], lines[:3]
    assert any(ln.endswith("  zeros.bin") for ln in lines), lines
    print("[PASS] PV3. a plain .gz is one member; a tar.gz that unpacks past 8 MiB lists its beginning and says so")


def test_budget(exe: Path, d: Path) -> None:
    n, guard, lines = preview(exe, d / "many.tar", cap=6000)
    assert 0 < n <= 6000 and guard, (n, guard)
    listed = len(entries(lines)) - 1
    m = re.fullmatch(r"… more entries: (\d+)", entries(lines)[-1])
    assert m and listed + int(m.group(1)) == 5000, (listed, entries(lines)[-1])
    n, guard, _ = preview(exe, d / "many.tar")
    assert n > 0 and guard
    n, guard, lines = preview(exe, d / "a.zip", cap=100)
    assert n == -1 and guard and lines == [], (n, lines)
    print("[PASS] PV4. a full buffer ends with 'more entries: N' (the counts add up), is never overrun, and a tiny buffer gives nothing")


def test_facts(exe: Path, d: Path) -> None:
    _, _, lines = preview(exe, d / "cut.tar")
    assert "damaged or incomplete" in lines[1], lines[:3]
    _, _, lines = preview(exe, d / "enc.zip")
    assert "encrypted: 2" in lines[1] and lines[0].startswith("ZIP · files: 2"), lines[:3]
    _, _, lines = preview(exe, d / "mixed.zip")
    assert lines[1] == "stored, deflate, bzip2, lzma", lines[:3]
    _, _, lines = preview(exe, d / "odd.zip")
    assert lines[1] == "?" and lines[0].startswith("ZIP · files: 2"), lines[:3]
    print("[PASS] PV5. damage, encrypted members and the zip methods are reported")


def test_ar(exe: Path, d: Path) -> None:
    _, _, lines = preview(exe, d / "p.deb")
    assert lines[0].startswith("DEB · files: 3 · folders: 0 · ") and entries(lines) == ["   100 B  control.tar.xz", "   4.8 K  data.tar.xz", "     4 B  debian-binary"], lines
    _, _, lines = preview(exe, d / "l.a")
    assert lines[0].startswith("AR · files: 2 · ") and entries(lines) == ["    30 B  x.o", "    40 B  y.o"], lines
    print("[PASS] PV10. .deb and .a: the info line names DEB (debian-binary present) or AR, the members are listed in name order")


def test_not_archives(exe: Path, d: Path) -> None:
    for name in ("text.txt", "junk.zip", "x.7z", "missing.tar", "pipe.zip"):
        n, guard, lines = preview(exe, d / name)
        assert n == -1 and guard and lines == [], (name, n)
    print("[PASS] PV6. text, garbage named .zip, a 7z, a missing file and a FIFO are not archives (-1) and nothing blocks")


def test_summary(exe: Path, d: Path) -> None:
    """the Properties dialog's lines are the preview's info line, facts line and zip comment"""
    names = ["a.zip", "a.tar", "a.tar.gz", "e.gz", "mixed.zip", "enc.zip", "cut.tar", "big.tar.gz", "odd.zip"]
    out = V.run(exe, "".join(f"S {d / n}\n" for n in names + ["text.txt", "junk.zip", "x.7z", "missing.tar"]))
    for n, line in zip(names, out):
        _, _, lines = preview(exe, d / n)
        facts = lines[1] if lines[1] != "" and not lines[1].startswith("Comment: ") else ""
        note = next((ln for ln in lines[1:3] if ln.startswith("Comment: ")), "")
        got = {k: v for k, v in (t.split("=", 1) for t in re.split(r" (?=info=|facts=|comment=)", line)[1:])}
        assert V.unesc(got["info"]).decode() == lines[0] and V.unesc(got["facts"]).decode() == facts and V.unesc(got["comment"]).decode() == note, (n, line, lines[:2])
        assert line.startswith("S r=1 "), line
    assert all(ln == "S r=0 info= facts= comment=" for ln in out[len(names):]), out[len(names):]
    print("[PASS] PV9. arc_summary_try: the info line, the line of facts and the zip comment of the preview, nothing for what is no archive")


def test_aarch64(exe: Path, d: Path) -> None:
    if not H.available("aarch64"):
        print("[PASS] PV7. [SKIP] no aarch64 toolchain / qemu")
        return
    arm = B.build(d.parent / "arm", "aarch64")
    for n in ("a.zip", "a.tar.xz", "evil.tar", "big.tar.gz", "cut.tar", "mixed.zip"):
        assert preview(arm, d / n, arch="aarch64") == preview(exe, d / n), n
    print("[PASS] PV7. aarch64 (qemu-user) gives the x86_64 text")


# Not mutated, being behaviourally equal: the cap given to the decoder and the check of the sink guard the same buffer (either one stops the unpack at 8 MiB).
MUTANTS = [
    ("unsafe members listed", "if (it->flags & ARC_F_UNSAFE) continue;\n        if (it->flags & ARC_F_DIR) {", "if (it->flags & ARC_F_DIR) {"),
    ("folders not counted", "st->dirs++;", ""),
    ("symlinks not files", "        st->files++;\n", ""),
    ("unpacked not summed", "st->unpacked += it->size;", ""),
    ("control bytes kept", "char c = (uint8_t)s[i] < 0x20 || s[i] == 0x7F ? '?' : s[i];", "char c = s[i];"),
    ("comment newline kept", "if ((uint8_t)c < 0x20 || c == 0x7F) c = ' ';", ""),
    ("ratio lost", "put(o, \"×)\");", "put(o, \")\");"),
    ("partial not said", "if (partial) part(&line, &first, ls->s[LS_arc_pv_partial]);", ""),
    ("damage said for partial", "if (info->damaged && !partial)", "if (info->damaged)"),
    ("encrypted not said", "part(&line, &first, ls->s[LS_arc_pv_enc]);", ""),
    ("methods not said", "if (first_method) part(&line, &first, name);", "if (first_method) first_method = first_method;"),
    ("methods not separated", "put(&line, \", \");", ""),
    ("unknown method not said", "k < NKNOWN ? (st->methods >> k) & 1u : st->other_method", "k < NKNOWN ? (st->methods >> k) & 1u : 0"),
    ("more not counted", "if (!(x->items[x->order[j]].flags & ARC_F_UNSAFE)) left++;", "left++;"),
    ("budget not kept", "if (o->cap - o->len < (int)(PV_TAIL + 2 * PV_NAME_MAX)) break;", ""),
    ("tiny buffer accepted", "if (max_len < 512) return -1;", ""),
    ("symlink target lost", "put(o, \" -> \");", ""),
    ("summary newline kept", "o->p[o->len > 0 ? o->len - 1 : 0] = 0;", "o->p[o->len] = 0;"),
    ("summary without comment", "        emit_comment(&oc, a->src.src.data, &a->info, ls);\n", ""),
    ("deb label", 'arc_idx_find(x, "debian-binary") ? "DEB" : "AR"', '"AR"'),
    ("name not cut", "for (size_t i = 0; i < n && i < max; i++) {", "for (size_t i = 0; i < n; i++) {"),
]


def test_mutants(w: Path, d: Path) -> None:
    script = "".join(f"P {d / n}\n" for n in ("a.zip", "a.tar", "evil.tar", "big.tar.gz", "cut.tar", "enc.zip", "mixed.zip", "e.gz", "long.tar", "odd.zip", "p.deb", "l.a")) + f"Q {d / 'many.tar'} 6000\nQ {d / 'a.zip'} 100\n" + "".join(f"S {d / n}\n" for n in ("a.zip", "mixed.zip", "a.tar", "text.txt"))
    base = V.run(B.build(w / "pbase"), script)
    survivors: list[str] = []

    def job(i: int, name: str, old: str, new: str):
        def go() -> None:
            text = (ROOT / "src/fs/arc_preview.c").read_text()
            assert old in text and old != new, f"mutation anchor vanished: {name}"
            md = w / f"pm{i}"
            md.mkdir()
            patched = md / "arc_preview.c"
            patched.write_text(text.replace(old, new, 1))
            try:
                exe = B.build(md, srcs=[str(patched) if c.endswith("arc_preview.c") else c for c in B.NEWSRC])
                same = V.run(exe, script, timeout=60) == base
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError):
                same = False
            if same:
                survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {sorted(survivors)}"
    print(f"[PASS] PV8. {len(MUTANTS)}/{len(MUTANTS)} mutants of the archive preview are noticed")


def main() -> None:
    with H.workdir() as t:
        w = Path(t).resolve()
        d = w / "d"
        fixtures(d)
        exe = B.build(w / "x86")
        test_zip(exe, d)
        test_tar_family(exe, d)
        test_single_and_partial(exe, d)
        test_budget(exe, d)
        test_facts(exe, d)
        test_ar(exe, d)
        test_not_archives(exe, d)
        test_summary(exe, d)
        test_aarch64(exe, d)
        test_mutants(w, d)
    print("ALL C ARC PREVIEW TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
