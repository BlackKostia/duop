#!/usr/bin/env python3
"""src/fs/arc_7z.c + arc_7z_hdr.c + arc_7z_dec.c: .7z archives in the archive layer (docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 5) - read only:
the folders are decoded into the temporary file of the archive, the members point into it with the CRC-32 of the header.

SZ1 archives of 7-Zip with LZMA2, LZMA, Copy, Deflate, Deflate64, BZip2, BCJ / Delta / ARM64 / SPARC filters, solid and not, a plain header,
    -mx=9: names, folders, sizes, modes, times, symlink targets equal `7z l -slt` and the source tree, every member's bytes have its CRC
SZ2 PPMd and BCJ2 folders: the members are listed as unsupported; an encrypted archive: listed as encrypted; nothing decoded for them
SZ3 hand-made archives: anti items left out, empty files and folders, surrogate pairs and lone surrogates, CRCs missing or the folder's own,
    Unix attributes (FIFO: special), ignored properties, an empty archive
SZ4 damage: a cut archive, a bad start header / next header CRC, a header that lies about sizes - errors, never a fault
SZ5 1500 mutants on a guard page: no fault, no member outside the decoded data;  SZ6 the virtual folder and unpack / test equal 7-Zip
SZ7 qemu-aarch64 equals x86_64;  SZ8 mutation check (tests/sz_mut.py)
"""

import os
import random
import shutil
import subprocess
import sys
import zlib
from pathlib import Path

import arcunp_support as US
import c_harness as H
import sz_craft as C
import sz_support as S
import test_c_arc_vfs as V
from test_c_arc_detect import kids

ROOT = H.ROOT
SRCS = ["tests/harness/arcparse_cli.c", "src/fs/arc_7z.c", "src/fs/arc_7z_hdr.c", "src/fs/arc_7z_dec.c", "src/fs/arc_7z_key.c", "src/fs/arc_crypt.c", "src/fs/arc_temp.c", "src/core/secret.c",
        "src/core/aes.c", "src/core/crypto_sha1.c", "src/fs/arc_index.c", "src/fs/arc_source.c",
        "src/fs/lzma_dec.c", "src/fs/lzma2_dec.c", "src/fs/lzma_alone.c", "src/fs/xz_filter.c", "src/fs/xz_dec.c", "src/fs/inflate_stream.c",
        "src/fs/bzip2_dec.c", "src/fs/gzip_dec.c", "src/fs/zstd_dec.c", "src/fs/zstd_fse.c", "src/fs/zstd_huf.c", "src/fs/zstd_seq.c",
        "src/core/hash.c", "src/core/hash_crc64.c", "src/core/hash_xxh.c", "src/core/string.c", "src/core/string_path.c", "src/core/utf8.c",
        "src/core/memory.c", "src/core/syscall.c", "src/core/try_rt.c", "src/core/mem_prims.c", "src/core/tmpfile.c"]
DIR, SYM, ENC, SPECIAL, TRUNC, CRCF = 1, 2, 8, 32, 64, 256
NONE = 0xFFFF


def build(work: Path, arch: str = "x86_64", srcs: list[str] | None = None) -> Path:
    work.mkdir(parents=True, exist_ok=True)
    return H.build(arch, work, srcs or SRCS, cflags=["-I", str(ROOT / "tests/harness"), "-DWITH_7Z"])


def parse(exe: Path, paths: list[Path], arch: str = "x86_64", timeout: int = 300) -> list[list[str]]:
    res = H.run(arch, exe, [], "".join(f"S {p}\n" for p in paths).encode(), timeout=timeout)
    assert res.returncode == 0, res.stderr[-300:]
    blocks: list[list[str]] = []
    for line in res.stdout.decode().splitlines():
        if line.startswith("S "):
            blocks.append([line])
        else:
            blocks[-1].append(line)
    assert len(blocks) == len(paths), (len(blocks), len(paths))
    return blocks


def head(blk: list[str]) -> dict[str, int]:
    return {k: int(v) for k, v in (t.split("=") for t in blk[0].split()[1:] if "=" in t and t.split("=")[1].lstrip("-").isdigit())}


def entries(blk: list[str]) -> dict[str, dict]:
    out = {}
    for ln in blk[1:]:
        f = ln.split()
        out[bytes.fromhex(f[0]).decode(errors="surrogateescape")] = dict(flags=int(f[1]), size=int(f[2]), off=int(f[4]), mtime=int(f[5]), mode=int(f[6]), method=int(f[7]),
                                                 crc=int(f[8]), link=bytes.fromhex(f[9]).decode(errors="surrogateescape") if f[9] != "-" else None,
                                                 data=int(f[10][5:]) if f[10] != "data=-" else None)
    return out


def test_real(exe: Path, work: Path) -> dict[str, Path]:
    src = work / "src"
    src.mkdir()
    files = S.source_tree(src)
    paths = {k: work / f"{k}.7z" for k in S.VARIANTS}
    for k, (sw, _) in S.VARIANTS.items():
        S.make(src, paths[k], sw)
    checked = 0
    for (k, (_, want)), blk in zip(S.VARIANTS.items(), parse(exe, list(paths.values()))):
        h, ent, ref = head(blk), entries(blk), S.slt(paths[k], "secret" if want == "encrypted" else None)
        assert h["rc"] == 0 and h["dec"] == 0 and h["dmg"] == 0, (k, blk[0])
        assert {n.rstrip("/") for n in ent} == set(ref), (k, sorted({n.rstrip("/") for n in ent} ^ set(ref))[:5])
        data_files = [n for n in files if files[n]]
        for name, r in ref.items():
            e = ent.get(name) or ent[name + "/"]
            assert bool(e["flags"] & DIR) == r["Attributes"].startswith("D"), (k, name)
            if e["flags"] & DIR:
                continue
            if want != "ok" and int(r["Size"]):
                assert e["method"] == (0 if want == "encrypted" else NONE) and bool(e["flags"] & ENC) == (want == "encrypted"), (k, name, e)
                continue
            if name == "link":
                assert e["flags"] & SYM and e["link"] == os.readlink(src / "link"), (k, e)
                continue
            assert e["size"] == int(r["Size"]) and (not r["CRC"] or e["data"] == int(r["CRC"], 16) == e["crc"]), (k, name, e, r["CRC"])
            assert e["mode"] == (src / name).stat().st_mode & 0o7777 and e["mtime"] == S.T0, (k, name, e)
            checked += 1
        if want != "ok":
            assert h[{"unsupported": "uns", "encrypted": "enc"}[want]] == len(data_files) + 1 and h["len"] == 0, (k, blk[0])
    print(f"[PASS] SZ1. {sum(1 for _, w in S.VARIANTS.values() if w == "ok")} archives of 7-Zip (LZMA2, LZMA with odd lc / lp / pb, Copy, Deflate, Deflate64, BZip2, "
          f"BCJ, Delta, ARM64, SPARC, non-solid, plain header, -mx=9): {checked} members equal 7z l -slt and the source tree, bytes match their CRC")
    print("[PASS] SZ2. PPMd and BCJ2 members listed as unsupported, an encrypted archive's as encrypted, nothing decoded for them")
    return paths


def crafted() -> dict[str, bytes]:
    T = S.T0
    unix = lambda mode: 0x8000 | (mode << 16)                                                      # noqa: E731
    base = [dict(name="a.txt", data=b"alpha", mtime=T, attrib=unix(0o100640)), dict(name="dir", kind="dir", attrib=0x10),
            dict(name="dir/b.bin", data=bytes(range(200)), mtime=T + 5), dict(name="gone.txt", kind="anti"), dict(name="zero", kind="empty"),
            dict(name="emoji-\U0001F600.txt", data=b"smile", attrib=unix(0o100755)), dict(name="pipe", kind="empty", attrib=unix(0o010644)),
            dict(name="ln", data=b"a.txt", attrib=unix(0o120777)), dict(name="ro.txt", data=b"read only", attrib=0x01)]
    lone = [dict(name="x", raw_name="lo\ud800ne".encode("utf-16-le", "surrogatepass") + b"\0\0", data=b"lone")]
    return {"basic": C.archive(base), "some_crc": C.archive(base, crc="some"), "no_crc": C.archive(base, crc="none"),
            "folder_crc": C.archive([dict(name="one", data=b"only member")], folder_crc=True), "lone": C.archive(lone),
            "props": C.archive(base, header_extra=b"\x02" + C.num(0x22) + C.num(3) + b"abc\x00", files_extra=C.prop(0x19, bytes(6)) + C.prop(0x12, b"\x00" + bytes(1))),
            "only_empty": C.archive([dict(name="d", kind="dir"), dict(name="d/e", kind="empty")]), "empty": C.empty_archive(), "mixed": C.mixed()}


def test_crafted(exe: Path, work: Path) -> dict[str, Path]:
    d = work / "crafted"
    d.mkdir()
    cases = crafted()
    paths = {k: d / f"{k}.7z" for k in cases}
    for k, b in cases.items():
        paths[k].write_bytes(b)
    res = dict(zip(cases, parse(exe, list(paths.values()))))
    for k in ("basic", "some_crc", "no_crc", "props"):
        h, e = head(res[k]), entries(res[k])
        assert h["rc"] == 0 and h["dec"] == 0 and "gone.txt" not in e and set(e) >= {"a.txt", "dir/", "dir/b.bin", "zero", "emoji-\U0001F600.txt", "pipe", "ln"}, (k, res[k][0], sorted(e))
        assert e["a.txt"]["mode"] == 0o640 and e["a.txt"]["mtime"] == S.T0 and e["dir/b.bin"]["mtime"] == S.T0 + 5 and e["ro.txt"]["mode"] == 0o444, (k, e["a.txt"])
        assert e["dir/b.bin"]["data"] == zlib.crc32(bytes(range(200))) and e["zero"]["size"] == 0 and e["pipe"]["flags"] & SPECIAL, (k, e)
        assert e["ln"]["flags"] & SYM and e["ln"]["link"] == "a.txt" and e["emoji-\U0001F600.txt"]["mode"] == 0o755, (k, e["ln"])
        has_crc = {"basic": True, "props": True, "no_crc": False}.get(k)
        if has_crc is not None:
            assert bool(e["a.txt"]["flags"] & CRCF) == has_crc, (k, e["a.txt"])
    assert entries(res["some_crc"])["a.txt"]["flags"] & CRCF and not entries(res["some_crc"])["dir/b.bin"]["flags"] & CRCF
    one = entries(res["folder_crc"])["one"]
    assert one["flags"] & CRCF and one["crc"] == zlib.crc32(b"only member"), one
    assert list(entries(res["lone"])) == ["lo�ne"], entries(res["lone"])
    assert set(entries(res["only_empty"])) == {"d/", "d/e"} and head(res["only_empty"])["len"] == 0
    mx = entries(res["mixed"])
    assert mx["ppmd.txt"]["method"] == NONE and mx["copy.txt"]["off"] == 0 and mx["copy.txt"]["data"] == zlib.crc32(b"copy data") and head(res["mixed"])["uns"] == 1, mx
    assert head(res["empty"]) == {"rc": 0, "dec": 0, "len": 0, "n": 0, "dmg": 0, "skip": 0, "uns": 0, "enc": 0, "ov": 0}, res["empty"][0]
    print(f"[PASS] SZ3. {len(cases)} hand-made archives: anti items out, empty files and folders, surrogates, CRCs missing / of the folder, "
          "Unix modes, FIFO special, symlink, read-only, ignored properties, an empty archive, an unsupported folder before a decoded one")
    return paths


def test_damage(exe: Path, work: Path, real: dict[str, Path]) -> list[Path]:
    img = real["lzma2"].read_bytes()
    nh_off, nh_size = int.from_bytes(img[12:20], "little") + 32, int.from_bytes(img[20:28], "little")
    cases = {"cut_sig": img[:20], "cut_body": img[:len(img) // 2], "cut_header": img[:-3], "start_crc": img[:8] + bytes(4) + img[12:],
             "pack_flip": img[:100] + bytes([img[100] ^ 0xFF]) + img[101:]}
    start = img[12:28] + bytes(4)                                                                   # a wrong next-header CRC in a valid start header
    cases["next_crc"] = img[:8] + zlib.crc32(start).to_bytes(4, "little") + start + img[32:]
    hdr = bytearray(img)
    hdr[nh_off + nh_size // 2] ^= 0x55                                                              # inside the encoded header (its CRC fixed)
    hdr[28:32] = zlib.crc32(bytes(hdr[nh_off:nh_off + nh_size])).to_bytes(4, "little")
    hdr[8:12] = zlib.crc32(bytes(hdr[12:32])).to_bytes(4, "little")
    cases["header_flip"] = bytes(hdr)
    d = work / "damage"
    d.mkdir()
    out = []
    for i, (k, b) in enumerate(cases.items()):
        (d / f"{i}.7z").write_bytes(b)
        out.append(d / f"{i}.7z")
    for k, blk in zip(cases, parse(exe, out)):
        assert "fault" not in blk[0], (k, blk[0])
        h, e = head(blk), entries(blk)
        bad_data = any(x["flags"] & CRCF and x["data"] is not None and x["data"] != x["crc"] for x in e.values())
        assert h["rc"] < 0 or h["dec"] < 0 or bad_data, (k, blk[0])                                # refused, or caught by the member CRCs
    print(f"[PASS] SZ4. {len(cases)} damaged archives (cut, bad CRCs, a flipped byte in the data or the packed header): errors, never a fault")
    return out


def test_fuzz(exe: Path, work: Path, seeds: list[Path]) -> None:
    rnd = random.Random(0x7A7)
    imgs = [p.read_bytes() for p in seeds if p.stat().st_size < 400000]
    done, faults = 0, []
    for _ in range(30):
        batch = []
        for j in range(50):
            b = bytearray(rnd.choice(imgs))
            for _ in range(rnd.randrange(1, 9)):
                if not b:
                    break
                at = rnd.randrange(len(b)) if rnd.random() < 0.5 else max(0, len(b) - rnd.randrange(1, 400))
                b[at] = rnd.randrange(256)
            if rnd.random() < 0.3:
                b[8:12] = zlib.crc32(bytes(b[12:32])).to_bytes(4, "little")                         # keep the start header valid
                off, size = int.from_bytes(b[12:20], "little") + 32, int.from_bytes(b[20:28], "little")
                if off + size <= len(b):
                    b[28:32] = zlib.crc32(bytes(b[off:off + size])).to_bytes(4, "little")
                    b[8:12] = zlib.crc32(bytes(b[12:32])).to_bytes(4, "little")
            q = work / f"fz_{j}.7z"
            q.write_bytes(bytes(b))
            batch.append(q)
        for blk in parse(exe, batch):
            done += 1
            if "fault" in blk[0]:
                faults.append(blk[0])
                continue
            n = head(blk)["len"]
            for e in entries(blk).values():
                assert e["flags"] & (DIR | ENC | TRUNC) or e["method"] == NONE or e["size"] == 0 or e["off"] + e["size"] <= n, (blk[0], e)
    assert not faults, faults[:3]
    print(f"[PASS] SZ5. {done} mutated archives on a guard page: no fault, no member outside the decoded data")


def test_vfs_unpack(work: Path, real: dict[str, Path]) -> Path:
    d = work / "vfs"
    d.mkdir()
    shutil.copy(real["lzma2"], d / "disc.7z")
    shutil.copy(real["bcj"], d / "renamed.dat")
    shutil.copy(real["aes"], d / "secret.7z")
    exe = V.build(work / "vfs86")
    out = V.run(exe, f"N {d}\nE disc.7z\nX docs\nE docs\nX readme.txt\nU\nX big.bin\nU\nE renamed.dat\nX empty\nU\nE secret.7z\nX big.bin\nU\n")
    src = work / "src"
    assert out[1].startswith("E r=1 ") and set(kids(out[1])) >= {b"docs", b"big.bin", b"link", b"emptydir"}, out[1][:200]
    assert out[2].startswith("X r=-") and out[3].startswith("E r=1 "), out[2:4]
    assert out[4] == f"X r=0 len={(src / 'docs/readme.txt').stat().st_size} crc={zlib.crc32((src / 'docs/readme.txt').read_bytes())}", out[4]
    big = (src / "big.bin").read_bytes()
    assert out[6] == f"X r=0 len={len(big)} crc={zlib.crc32(big)}", out[6]
    assert out[8].startswith("E r=1 ") and out[9] == "X r=0 len=0 crc=0", out[8:10]
    assert out[11].startswith("E r=1 ") and out[12].startswith("X r=-126"), out[11:13]                    # encrypted: ENOKEY
    exe = US.build(work / "ux86")
    o = work / "uo"
    o.mkdir()
    ref = work / "uref"
    subprocess.run(["7z", "x", "-snl", "-bd", "-y", f"-o{ref}", str(real["delta"])], check=True, capture_output=True)
    res = US.run(exe, US.U(real["delta"], o, smart=0) + f"T {real['delta']}\nT {real['ppmd']}\n")
    assert US.kv(res[0])["rc"] == 0 and US.kv(res[1])["rc"] == 0, res

    def tree(root: Path) -> dict:
        return {str(p.relative_to(root)): ("l", os.readlink(p)) if p.is_symlink() else ("d", "") if p.is_dir() else ("f", p.read_bytes()) for p in sorted(root.rglob("*"))}

    assert tree(o) == tree(ref), sorted(set(tree(o)) ^ set(tree(ref)))[:5]
    t = US.kv(res[2])
    assert t["skipped"] > 100 and t["err"] == -95, res[2]                                                    # PPMd members: skipped, "not supported"
    print("[PASS] SZ6. the virtual folder enters a .7z (also renamed), members extract with their CRC, encrypted ones say so; "
          "unpack equals 7z x (files, folders, symlink); test passes, and skips unsupported members with -EOPNOTSUPP")
    return d


def test_aarch64(x86: Path, work: Path, paths: list[Path]) -> None:
    if not H.available("aarch64"):
        print("[SKIP] SZ7. aarch64 toolchain / qemu-user missing")
        return
    assert parse(build(work / "a64", "aarch64"), paths, "aarch64") == parse(x86, paths), "aarch64 and x86_64 disagree"
    print(f"[PASS] SZ7. {len(paths)} archives parse and decode identically under qemu-aarch64")


def test_mutants(work: Path, paths: list[Path]) -> None:
    from sz_mut import MUTANTS
    texts: dict[str, str] = {}
    for name, f, old, _new in MUTANTS:
        texts.setdefault(f, (ROOT / f).read_text())
        assert old in texts[f], f"mutation anchor vanished: {name} in {f}"
    base = parse(build(work / "mbase"), paths)
    survivors: list[str] = []

    def job(i: int, name: str, f: str, old: str, new: str):
        def go() -> None:
            md = work / f"m{i}"
            md.mkdir()
            q = md / Path(f).name
            q.write_text(texts[f].replace(old, new, 1))
            try:
                same = parse(build(md, srcs=[str(q) if s == f else s for s in SRCS]), paths, timeout=120) == base
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError):
                same = False
            if same:
                survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {sorted(survivors)}"
    print(f"[PASS] SZ8. {len(MUTANTS)}/{len(MUTANTS)} mutants of arc_7z.c / arc_7z_hdr.c / arc_7z_dec.c are noticed")


def main() -> int:
    if not shutil.which("7z"):
        print("[SKIP] 7z (7-Zip) is not installed")
        return 0
    with H.workdir() as t:
        w = Path(t).resolve()
        exe = build(w / "x86")
        real = test_real(exe, w)
        crafted_paths = test_crafted(exe, w)
        damage = test_damage(exe, w, real)
        small = list(crafted_paths.values()) + damage + [real[k] for k in ("lzma2", "copy", "bzip2", "delta", "plainhdr", "nonsolid", "aes")]
        test_fuzz(exe, w, small)
        test_vfs_unpack(w, real)
        every = list(crafted_paths.values()) + damage + list(real.values())
        test_aarch64(exe, w, every)
        test_mutants(w, every)
    print("ALL C ARC 7Z TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
