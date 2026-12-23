#!/usr/bin/env python3
"""src/fs/arc_7z_key.c: encrypted .7z archives on the unpack engine (archives of 7-Zip, and hand-made ones for what it never writes).

SA1 AES below every codec, solid and not, with a filter, stored, names encrypted too; passwords in UTF-8, beyond the BMP, 200 characters
SA2 no password / a wrong one: with somebody to ask nothing is written; without, only the encrypted files are left out, but encrypted names
    cannot be listed at all;  plain and encrypted folders in one archive;  folders with different passwords
SA3 key parameters against a model (hashlib + openssl): 2^0 .. 2^19 rounds, no hashing (63), salts and IVs of every length; malformed ones and
    too much work are refused
SA4 any changed byte is an error, never wrong data;  SA5 more than 64 MiB packed;  SA6 damaged archives, every shortage of memory
SA7 aarch64 equals x86_64;  SA8 mutants
"""

import hashlib
import random
import resource
import shutil
import subprocess
import sys
import zlib
from pathlib import Path

import c_harness as H
import sz_craft as C
from arcunp_support import ROOT, SRCS_ENGINE, U, build, kv, no_residue, run
from test_c_arc_crypt import EKEYREJECTED, ENOKEY, PW, same, tree, unpack

EINVAL, EOPNOTSUPP = -22, -95
KEY, DEC, SZ, SECRET = "src/fs/arc_7z_key.c", "src/fs/arc_7z_dec.c", "src/fs/arc_7z.c", "src/core/secret.c"
VARIANTS = {"lzma2": ["-m0=LZMA2"], "lzma": ["-m0=LZMA"], "copy": ["-m0=Copy"], "bzip2": ["-m0=BZip2"], "deflate": ["-m0=Deflate"], "bcj": ["-m0=BCJ", "-m1=LZMA"],
            "each": ["-ms=off"], "names": ["-mhe=on"], "names-copy": ["-mhe=on", "-m0=Copy"], "names-raw": ["-mhe=on", "-mhc=off", "-m0=BZip2"]}


def seven(out: Path, src: Path, pw: str | None, *opts: str) -> Path:
    subprocess.run(["7z", "a", *([f"-p{pw}"] if pw else []), *opts, str(out), *(str(p) for p in sorted(src.iterdir()))], check=True, capture_output=True)
    return out


def check(exe: Path, z: Path, pw: str = PW, ask: int = 1, arch: str = "x86_64") -> dict[str, int]:
    return kv(run(exe, f"W {pw}\nA {ask}\nT {z}\n", arch)[-1])


def test_good(exe: Path, t: Path, files: dict[str, bytes], arcs: dict[str, Path], arch: str = "x86_64") -> None:
    for name, z in arcs.items():
        dst = t / f"good-{arch}-{name}"
        dst.mkdir()
        r = unpack(exe, z, dst, PW, arch=arch)
        assert (r["rc"], r["files"], r["skipped"]) == (0, len(files), 0), (name, r)
        same(dst, files, name)


def test_passwords(exe: Path, t: Path) -> None:
    (t / "one").mkdir()
    (t / "one/f").write_bytes(b"data" * 99)
    for i, pw in enumerate(("пароль", "p😀q", "x" * 200, "日本語-é")):
        z = seven(t / f"pw{i}.7z", t / "one", pw, "-mhe=on")
        assert check(exe, z, pw)["files"] == 1 and check(exe, z, pw + "x")["rc"] == EKEYREJECTED, pw


def test_refused(exe: Path, t: Path, files: dict[str, bytes], arcs: dict[str, Path]) -> None:
    dst = t / "refused"
    for name, z in arcs.items():
        for pw, want in (("-", ENOKEY), ("wrong", EKEYREJECTED)):
            r = unpack(exe, z, dst, pw)
            assert r["rc"] == want and not dst.exists(), (name, pw, r)
            r = check(exe, z, pw, ask=0)
            if name.startswith("names"):
                assert r["rc"] == want, (name, pw, r)
            else:                                                      # the empty file has no data to encrypt
                assert (r["rc"], r["files"], r["skipped"]) == (0, 1, len(files) - 1), (name, pw, r)
    d = t / "mix"
    for sub, body in (("a", "open"), ("b", "locked b"), ("c", "locked c"), ("d", "locked d")):
        (d / sub).mkdir(parents=True)
        (d / sub / f"{sub}.txt").write_text(body)
    z = t / "mix.7z"
    seven(z, d / "b", "pb")
    seven(z, d / "a", None)
    dst = t / "mixed"
    dst.mkdir()
    r = unpack(exe, z, dst, "-", ask=0)
    assert (r["rc"], r["files"], r["skipped"], r["err"]) == (0, 1, 1, ENOKEY), r
    same(dst, {"a.txt": b"open"}, "mixed")
    r = unpack(exe, z, dst, "pb")
    assert (r["rc"], r["files"], r["skipped"]) == (0, 2, 0), r
    same(dst, {"a.txt": b"open", "b.txt": b"locked b"}, "mixed")
    seven(z, d / "c", "pc")
    seven(z, d / "d", "pb")
    dst = t / "mixed2"
    dst.mkdir()
    r = unpack(exe, z, dst, "pb")
    assert (r["rc"], r["files"], r["skipped"]) == (0, 3, 1), r
    same(dst, {"a.txt": b"open", "b.txt": b"locked b", "d.txt": b"locked d"}, "two passwords")
    no_residue(dst, "two passwords")


def craft(files: list[bytes], pw: str, cycles: int, salt: bytes = b"", iv: bytes = b"", props: bytes | None = None, crc: bool = True, cut: int = 0) -> bytes:
    """one stored folder below AES, the key from a model of its own"""
    raw = pw.encode("utf-16-le")
    if cycles == 63:
        key = (salt + raw + bytes(32))[:32]
    else:
        sha = hashlib.sha256()
        for i in range(1 << min(cycles, 20)):
            sha.update(salt + raw + i.to_bytes(8, "little"))
        key = sha.digest()
    if props is None:
        props = bytes([cycles]) if not salt and not iv else bytes([cycles | (0x80 if salt else 0) | (0x40 if iv else 0),
                                                                   (len(salt) - 1 if salt else 0) << 4 | (len(iv) - 1 if iv else 0)]) + salt + iv
    data = b"".join(files)
    pack = subprocess.run(["openssl", "enc", "-aes-256-cbc", "-nopad", "-K", key.hex(), "-iv", iv.ljust(16, b"\0").hex()],
                          input=data + bytes(-len(data) % 16), capture_output=True, check=True).stdout
    pack = pack[:len(pack) - cut]
    h = b"\x01\x04\x06" + C.num(0) + C.num(1) + b"\x09" + C.num(len(pack)) + b"\x00"
    h += b"\x07\x0b" + C.num(1) + b"\x00" + C.num(1) + b"\x24\x06\xf1\x07\x01" + C.num(len(props)) + props + b"\x0c" + C.num(len(data)) + b"\x00"
    h += b"\x08\x0d" + C.num(len(files)) + (b"\x09" + b"".join(C.num(len(f)) for f in files[:-1]) if len(files) > 1 else b"")
    if crc:
        h += b"\x0a\x01" + b"".join(zlib.crc32(f).to_bytes(4, "little") for f in files)
    h += b"\x00\x00\x05" + C.files_info([dict(name=f"f{i}", data=f) for i, f in enumerate(files)]) + b"\x00"
    return C.wrap(pack, h)


def test_parameters(exe: Path, t: Path) -> None:
    rnd = random.Random(3)
    z, bodies = t / "craft.7z", [b"first file", rnd.randbytes(70000), b"x"]
    want = {f"f{i}": b for i, b in enumerate(bodies)}
    cases = [(c, b"", b"") for c in (0, 1, 5, 6, 7, 10, 19, 63)]
    cases += [(rnd.choice((3, 6, 9, 63)), rnd.randbytes(s), rnd.randbytes(i)) for s, i in ((1, 0), (0, 1), (16, 16), (7, 3), (8, 16), (16, 0), (0, 16))]
    for i, (cycles, salt, iv) in enumerate(cases):
        z.write_bytes(craft(bodies, "pä", cycles, salt, iv))
        dst = t / f"craft{i}"
        dst.mkdir()
        r = unpack(exe, z, dst, "pä")
        assert (r["rc"], r["files"]) == (0, 3), (cycles, salt, iv, r)
        same(dst, want, f"{cycles} {salt!r} {iv!r}")
        assert check(exe, z, "pa")["rc"] == EKEYREJECTED, (cycles, salt, iv)
    bad = {"cycles 25": (dict(cycles=25), EOPNOTSUPP), "cycles 62": (dict(cycles=62), EOPNOTSUPP), "2^24 outside a worker": (dict(cycles=24, salt=bytes(16)), EOPNOTSUPP),
           "no props": (dict(cycles=1, props=b""), EKEYREJECTED), "one byte": (dict(cycles=1, props=b"\xc1"), EKEYREJECTED),
           "too short": (dict(cycles=1, props=b"\xc1\xff" + bytes(31)), EKEYREJECTED), "too long": (dict(cycles=1, props=b"\xc1\x00" + bytes(3)), EKEYREJECTED),
           "a byte left": (dict(cycles=1, salt=b"ab", iv=b"cd", props=b"\xc1\x11abcdx"), EKEYREJECTED),
           "half a block": (dict(cycles=1, cut=8), EKEYREJECTED), "a block short": (dict(cycles=1, cut=16), EKEYREJECTED)}
    for what, (kw, err) in bad.items():
        z.write_bytes(craft(bodies, "pä", **kw))
        r = check(exe, z, "pä")
        assert r["rc"] == err, (what, r)
        assert check(exe, z, "pä", ask=0)["rc"] in (0, EINVAL), what
    z.write_bytes(craft([b"no sum"], "pä", 4, crc=False))               # nothing to judge the password by
    assert check(exe, z, "pä")["files"] == 1


def test_tamper(exe: Path, t: Path, files: dict[str, bytes], arcs: dict[str, Path]) -> None:
    rnd, q, dst = random.Random(11), t / "tamper.7z", t / "tamper"
    for name in ("copy", "lzma2", "names", "each"):
        b = arcs[name].read_bytes()
        end = 32 + int.from_bytes(b[12:20], "little")
        for at in [32, end - 1, *(rnd.randrange(32, end) for _ in range(12))]:
            c = bytearray(b)
            c[at] ^= 1 << rnd.randrange(8)
            q.write_bytes(c)
            shutil.rmtree(dst, ignore_errors=True)
            r = unpack(exe, q, dst, PW)
            assert r["rc"] or r["skipped"] or r["files"] == len(files), (name, at, r)
            if dst.exists():
                no_residue(dst, "tamper")
                for p in dst.iterdir():
                    assert p.read_bytes() == files[p.name], (name, at, p.name)


def test_large(exe: Path, t: Path) -> None:
    (t / "big").mkdir()
    body = random.Random(1).randbytes(70 << 20)
    (t / "big/big.bin").write_bytes(body)
    z = seven(t / "big.7z", t / "big", PW, "-mx=1", "-m0=LZMA2")
    dst = t / "big-out"
    dst.mkdir()
    assert unpack(exe, z, dst, PW)["files"] == 1 and (dst / "big.bin").read_bytes() == body
    for p in (z, dst / "big.bin", t / "big/big.bin"):
        p.unlink()


def test_fuzz(exe: Path, t: Path, files: dict[str, bytes], arcs: dict[str, Path]) -> None:
    rnd, imgs = random.Random(5), [arcs[k].read_bytes() for k in ("each", "names")] + [craft([b"abc", bytes(5000)], PW, 6, b"salt", bytes(range(9)))]
    for lap in range(8):
        paths = []
        for j in range(100):
            b = bytearray(imgs[j % 3])
            off, size = int.from_bytes(b[12:20], "little") + 32, int.from_bytes(b[20:28], "little")
            for _ in range(rnd.randrange(1, 4)):
                b[off + rnd.randrange(size)] = rnd.randrange(256)       # the header, its sums made right again
            b[28:32] = zlib.crc32(bytes(b[off:off + size])).to_bytes(4, "little")
            b[8:12] = zlib.crc32(bytes(b[12:32])).to_bytes(4, "little")
            paths.append(t / f"fz{j}.7z")
            paths[-1].write_bytes(b)
        out = run(exe, f"W {PW}\nA {lap & 1}\n" + "".join(f"T {p}\n" for p in paths))
        assert len(out) == len(paths), out[-1:]


def test_no_memory(exe: Path, t: Path, files: dict[str, bytes], arcs: dict[str, Path]) -> None:
    ends = set()
    for kib in range(17400, 26000, 100):
        dst = t / f"mem{kib}"
        r = subprocess.run([str(exe)], input=f"W {PW}\nA 1\n{U(arcs['names'], dst)}".encode(), capture_output=True, timeout=30,
                           preexec_fn=lambda n=kib << 10: resource.setrlimit(resource.RLIMIT_AS, (n, n)))
        if not r.stdout.strip():                                       # too little even for the harness
            continue
        assert r.returncode == 0, (kib, r)
        k = kv(r.stdout.decode().splitlines()[-1]) if b"rc=" in r.stdout else {"rc": -12}
        ends.add(k["rc"])
        for p in dst.iterdir() if dst.exists() else ():
            assert p.read_bytes() == files[p.name], (kib, p.name)
    assert -12 in ends and 0 in ends and EKEYREJECTED not in ends, ends


MUTANTS = [
    ("work bound", SECRET, "g_worker ? UINT64_MAX : 256ull << 20", "g_worker ? UINT64_MAX : 256ull << 40"),
    ("no hashing", KEY, "__builtin_memcpy(key, buf, KEY_LEN);", "__builtin_memcpy(key, buf + 1, KEY_LEN);"),
    ("key reuse ignores salt", KEY, " && !__builtin_memcmp(k->salt, salt, salt_len)) return 0;", ") return 0;"),
    ("surrogates", KEY, "if (c >= 0x10000) {", "if (c >= 0x110000) {"),
    ("props length", KEY, "if (c->props_len != 2 + salt_len + iv_len) return -EINVAL;", ""),
    ("iv", KEY, "        __builtin_memcpy(iv, c->props + 2 + salt_len, iv_len);\n", ""),
    ("padding", KEY, "out = usize - at < got ? (size_t)(usize - at) : got;", "out = got;"),
    ("pack length", KEY, "if ((n & (AES_BLOCK - 1)) || n < usize || n - usize >= AES_BLOCK) return -EINVAL;", "if (n < usize) n = usize;"),
    ("probe blind", KEY, "return ~b->crc == *b->want ? PROBE_FITS : -EBADMSG;", "return PROBE_FITS;"),
    ("rejected as damaged", KEY, "r == -EINVAL || r == -EBADMSG || r == -EFBIG ? -EKEYREJECTED : r;", "r;"),
    ("encrypted first", SZ, "next[SZ_LOCKED] += sz_folder_size(&s.folders[i]);", "next[0] += 0;"),
    ("ask ignored", SZ, "!only_key || g_secret_ask", "!only_key"),
    ("nothing filled", SZ, "r = fill(s, f, got, sink);", "r = max_out ? -EBADMSG : fill(s, f, got, sink);"),
    ("filled short", SZ, "uint64_t left = sz_folder_size(f) - got;", "uint64_t left = 0 * got;"),
    ("fill without sums", SZ, "        if (!s->sub_has_crc[first + i]) return -EBADMSG;\n", "        (void)s->sub_has_crc[first + i];\n"),
    ("header not kept", SZ, "if (!r && s.hdr_locked) {", "if (!r && s.hdr_locked && !max_out) {"),
    ("stored below a filter", DEC, "ch->stored = ch->aes && (", "ch->stored = ch->aes && false && ("),
]


def test_odd(exe: Path, t: Path) -> None:
    """two folders with the same password, other salts;  a second folder without sums that breaks off"""
    one, two = craft([b"first"], "pw", 5, b"salt-one"), craft([b"second one"], "pw", 5, b"salt-two")
    def parts(b: bytes) -> tuple[bytes, bytes]:
        off = 32 + int.from_bytes(b[12:20], "little")
        h = b[off:]
        return b[32:off], h[h.index(b"\x07\x0b") + 5:h.index(b"\x0c")]
    (p1, c1), (p2, c2) = parts(one), parts(two)
    def join(pack2: bytes, size2: int, sums: bool) -> bytes:
        h = b"\x01\x04\x06" + C.num(0) + C.num(2) + b"\x09" + C.num(len(p1)) + C.num(len(pack2)) + b"\x00"
        h += b"\x07\x0b" + C.num(2) + b"\x00" + C.num(1) + c1 + C.num(1) + c2 + b"\x0c" + C.num(5) + C.num(size2) + b"\x00"
        sum1, sum2 = zlib.crc32(b"first").to_bytes(4, "little"), zlib.crc32(b"second one").to_bytes(4, "little")
        h += b"\x08\x0a" + (b"\x01" + sum1 + sum2 if sums else b"\x00\x80" + sum1) + b"\x00\x00"
        return C.wrap(p1 + pack2, h + b"\x05" + C.files_info([dict(name="a", data=b"first"), dict(name="b", data=b"second one")]) + b"\x00")
    z = t / "odd.7z"
    z.write_bytes(join(p2, 10, True))
    assert check(exe, z, "pw")["files"] == 2
    z.write_bytes(join(p2[:8], 10, True))
    r = check(exe, z, "pw")
    assert (r["rc"], r["files"], r["skipped"]) == (0, 1, 1), r
    z.write_bytes(join(p2[:8], 10, False))
    assert check(exe, z, "pw")["rc"] < 0


def test_mutants(t: Path, files: dict[str, bytes], arcs: dict[str, Path]) -> None:
    few = {k: arcs[k] for k in ("copy", "each", "names", "names-raw")}
    survivors: list[str] = []

    def job(i: int, name: str, path: str, old: str, new: str):
        def go() -> None:
            text = (ROOT / path).read_text()
            assert old in text, f"mutation anchor vanished: {name}"
            d = t / f"m{i}"
            d.mkdir()
            src = d / Path(path).name
            src.write_text(text.replace(old, new))
            exe = build(d / "b", engine=[str(src) if s == path else s for s in SRCS_ENGINE])
            try:
                test_odd(exe, d)
                test_parameters(exe, d)
                test_refused(exe, d, files, few)
                test_good(exe, d, files, few)
                test_passwords(exe, d)
            except (AssertionError, FileNotFoundError, subprocess.TimeoutExpired):
                return
            survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {survivors}"
    print(f"[PASS] SA8. {len(MUTANTS)}/{len(MUTANTS)} mutants are noticed")


def main() -> int:
    if not shutil.which("7z") or not shutil.which("openssl"):
        print("[SKIP] 7z or openssl is missing")
        return 0
    with H.workdir() as w:
        t = Path(w).resolve()
        exe = build(t / "b")
        files = tree(t / "src")
        arcs = {k: seven(t / f"{k}.7z", t / "src", PW, *o) for k, o in VARIANTS.items()}
        H.parallel([lambda: test_good(exe, t, files, arcs), lambda: test_passwords(exe, t), lambda: test_refused(exe, t, files, arcs), lambda: test_odd(exe, t),
                    lambda: test_parameters(exe, t), lambda: test_tamper(exe, t, files, arcs), lambda: test_large(exe, t),
                    lambda: test_fuzz(exe, t, files, arcs), lambda: test_no_memory(exe, t, files, arcs)])
        print(f"[PASS] SA1. {len(arcs)} encrypted archives, four odd passwords")
        print("[PASS] SA2. no password or a wrong one: nothing written, or only the encrypted files left out; several passwords in one archive")
        print("[PASS] SA3. rounds, salts and IVs; malformed parameters and too much work are refused")
        print("[PASS] SA4. changed bytes never give wrong data")
        print("[PASS] SA5, SA6. 70 MiB packed; 800 damaged headers; every shortage of memory")
        if H.available("aarch64"):
            arm = build(t / "arm", "aarch64")
            test_good(arm, t, files, {k: arcs[k] for k in ("lzma2", "copy", "names")}, "aarch64")
            print("[PASS] SA7. the same under qemu-aarch64")
        else:
            print("[SKIP] SA7: aarch64 toolchain / qemu-user missing")
        test_mutants(t, files, arcs)
    print("ALL ENCRYPTED 7Z TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
