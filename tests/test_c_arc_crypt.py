#!/usr/bin/env python3
"""src/fs/arc_crypt.c, src/core/secret.c: the encrypted members of a zip on the unpack engine (archives made by 7z and Info-ZIP zip).

CZ1 the traditional cipher and AES-128 / 192 / 256 with every packing 7z has, empty and one-byte files, an encrypted symlink, UTF-8 passwords
CZ2 no password / a wrong one: with somebody to ask nothing is written at all; without, only the encrypted members are left out
CZ3 the traditional cipher passes one wrong password in 256: the CRC-32 finds it, it is called a wrong password, no file appears
CZ4 AES: any changed byte of the data or the MAC is found before a byte is unpacked; AE-1 also checks the CRC-32; members with other passwords
CZ5 a member above 64 MiB goes through a nameless temporary file;  CZ6 damaged headers never crash or give wrong data
CZ7 aarch64 equals x86_64;  CZ8 mutants
"""

import os
import random
import resource
import shutil
import struct
import subprocess
import sys
from pathlib import Path

import c_harness as H
from arcunp_support import ROOT, SRCS_ENGINE, U, actual, build, kv, no_residue, run

ENOKEY, EKEYREJECTED, EBADMSG = -126, -129, -74
PW = "pass-Word1"
CRYPT, EXTRACT, UNPACK, SECRET = "src/fs/arc_crypt.c", "src/fs/arc_extract.c", "src/fs/arc_unpack.c", "src/core/secret.c"


def tree(d: Path) -> dict[str, bytes]:
    d.mkdir(parents=True)
    rng = random.Random(7)
    files = {"a.txt": b"hello\n", "one": b"x", "zero": b"", "text.txt": b"".join(b"line %d\n" % i for i in range(30000)), "noise.bin": rng.randbytes(200001)}
    for n, b in files.items():
        (d / n).write_bytes(b)
    return files


def seven(out: Path, src: Path, pw: str, *opts: str) -> Path:
    subprocess.run(["7z", "a", "-tzip", f"-p{pw}", *opts, str(out), *(str(p) for p in sorted(src.iterdir()))], check=True, capture_output=True)
    return out


def corpus(t: Path) -> tuple[dict[str, bytes], dict[str, Path]]:
    files = tree(t / "src")
    zips = {}
    for enc in ("ZipCrypto", "AES128", "AES192", "AES256"):
        for mm in ("Copy", "Deflate", "Deflate64", "BZip2", "LZMA") if enc != "AES192" else ("Deflate",):
            zips[f"{enc}-{mm}"] = seven(t / f"{enc}-{mm}.zip", t / "src", PW, f"-mem={enc}", f"-mm={mm}")
    if shutil.which("zip"):
        subprocess.run(["zip", "-q", "-P", PW, "iz.zip", *files], cwd=t / "src", check=True)
        zips["info-zip"] = (t / "src/iz.zip").rename(t / "iz.zip")
    return files, zips


def unpack(exe: Path, z: Path, dst: Path, pw: str = "-", ask: int = 1, arch: str = "x86_64") -> dict[str, int]:
    line = run(exe, f"W {pw}\nA {ask}\n{U(z, dst)}", arch)[-1]
    return kv(line)


def same(dst: Path, files: dict[str, bytes], what: str) -> None:
    got = {p.name: p.read_bytes() for p in dst.iterdir()}
    assert got == files, f"{what}: {sorted(got)}"


def members(z: bytes) -> list[tuple[str, int, int, int]]:
    """(name, local header, data, size of the data) by the central directory"""
    out, p = [], struct.unpack_from("<I", z, z.rfind(b"PK\5\6") + 16)[0]
    while z[p:p + 4] == b"PK\1\2":
        comp, nl, xl, cl, lho = (struct.unpack_from(f, z, p + o)[0] for f, o in (("<I", 20), ("<H", 28), ("<H", 30), ("<H", 32), ("<I", 42)))
        a, b = struct.unpack_from("<HH", z, lho + 26)
        out.append((z[p + 46:p + 46 + nl].decode(), lho, lho + 30 + a + b, comp))
        p += 46 + nl + xl + cl
    return out


def test_good(exe: Path, t: Path, files: dict[str, bytes], zips: dict[str, Path], arch: str = "x86_64") -> None:
    for name, z in zips.items():
        dst = t / f"good-{arch}-{name}"
        dst.mkdir()
        r = unpack(exe, z, dst, PW, arch=arch)
        assert (r["rc"], r["files"], r["skipped"]) == (0, len(files), 0), (name, r)
        same(dst, files, name)
        r = kv(run(exe, f"W {PW}\nA 1\nT {z}\n", arch)[-1])
        assert (r["rc"], r["files"], r["skipped"]) == (0, len(files), 0), (name, r)


def test_symlink(exe: Path, t: Path) -> None:
    if not shutil.which("zip"):
        return
    d = t / "ln"
    d.mkdir()
    (d / "file").write_text("data")
    (d / "link").symlink_to("file")
    subprocess.run(["zip", "-qy", "-P", "pw", "ln.zip", "file", "link"], cwd=d, check=True)
    subprocess.run(["zip", "-qy", "-P", "пароль", "utf.zip", "file"], cwd=d, check=True)
    r = unpack(exe, d / "utf.zip", d / "utf", "пароль")                # the bytes as typed
    assert r["files"] == 1, r
    r = unpack(exe, d / "ln.zip", d / "out", "pw")
    assert r["links"] == 1 and os.readlink(d / "out/link") == "file", r


def test_refused(exe: Path, t: Path, files: dict[str, bytes], zips: dict[str, Path]) -> None:
    for name in ("AES256-Deflate", "ZipCrypto-Deflate"):
        for pw, want in (("-", ENOKEY), ("wrong", EKEYREJECTED), (PW + "x", EKEYREJECTED)):
            dst = t / "refused"
            r = unpack(exe, zips[name], dst, pw)
            assert r["rc"] == want and not dst.exists(), (name, pw, r)
            r = kv(run(exe, f"W {pw}\nA 1\nT {zips[name]}\n")[-1])
            assert r["rc"] == want, (name, pw, r)
    z = t / "mixed.zip"                                                # plain and encrypted files, without anybody to ask
    shutil.copy(zips["AES256-Deflate"], z)
    (t / "plain").mkdir()
    (t / "plain/open.txt").write_text("open")
    subprocess.run(["7z", "a", "-tzip", str(z), str(t / "plain/open.txt")], check=True, capture_output=True)
    dst = t / "mixed"
    r = unpack(exe, z, dst, "-", ask=0)
    assert (r["rc"], r["files"], r["skipped"], r["err"]) == (0, 1, len(files), ENOKEY) and (dst / "open.txt").read_text() == "open", r
    r = unpack(exe, z, dst, PW)
    assert (r["rc"], r["files"], r["skipped"]) == (0, len(files) + 1, 0), r
    r = kv(run(exe, f"W {PW}\nW -\nA 1\nT {z}\n")[-1])                 # forgotten
    assert r["rc"] == ENOKEY, r


def test_weak_check(exe: Path, t: Path) -> None:
    (t / "weak").mkdir()
    (t / "weak/f.txt").write_text("the only file\n" * 50)
    for mm in ("Copy", "Deflate"):
        z = seven(t / f"weak-{mm}.zip", t / "weak", "right", "-mem=ZipCrypto", f"-mm={mm}")
        out = run(exe, "A 1\n" + "".join(f"W no{i}\nU {z} {t}/weak-out-{mm} 1 0 0 0 0 -\n" for i in range(2500)))
        rs = [kv(ln) for ln in out]
        assert all(r["rc"] == EKEYREJECTED and not r["files"] for r in rs), "a wrong password was accepted"
        late = sum(r["skipped"] for r in rs)
        assert late >= 1, "none of 2500 passwords passed the check byte: the test proves nothing"
        out_dir = t / f"weak-out-{mm}"
        assert not list(out_dir.iterdir()), "a wrong password left a file"


def test_tamper(exe: Path, t: Path, files: dict[str, bytes], zips: dict[str, Path]) -> None:
    z = zips["AES256-Deflate"].read_bytes()
    name, _, data, size = next(m for m in members(z) if m[0] == "text.txt")
    for i, at in enumerate((data + 18, data + size // 2, data + size - 11, data + size - 10, data + size - 1)):
        bad = t / f"tamper{i}.zip"
        bad.write_bytes(z[:at] + bytes([z[at] ^ 4]) + z[at + 1:])
        dst = t / f"tamper{i}"
        r = unpack(exe, bad, dst, PW)
        assert (r["rc"], r["files"], r["skipped"], r["err"]) == (0, len(files) - 1, 1, EBADMSG), (at, r)
        assert not (dst / name).exists()
        no_residue(dst, "tamper")
    base = zips["AES256-Copy"].read_bytes()                            # AE-1 / AE-2: whether the stored CRC-32 counts
    lho = next(m[1] for m in members(base) if m[0] == "a.txt")
    x = base.index(b"\x01\x99", lho + 30)                            # behind the date: that of 25 December has the same bytes
    cd = base.index(b"PK\1\2")
    while base[cd + 46:cd + 51] != b"a.txt":
        cd = base.index(b"PK\1\2", cd + 4)
    for ver, crc_ok in ((1, True), (1, False), (2, False)):
        b = bytearray(base)
        struct.pack_into("<H", b, x + 4, ver)
        struct.pack_into("<I", b, cd + 16, 0x363A3020 if crc_ok else 0xDEAD)
        (t / "ae.zip").write_bytes(b)
        r = kv(run(exe, f"W {PW}\nA 1\nT {t}/ae.zip\n")[-1])
        want = 0 if crc_ok or ver == 2 else 1
        assert r["skipped"] == want and r["err"] == (EBADMSG if want else 0), (ver, crc_ok, r)


def test_other_passwords(exe: Path, t: Path) -> None:
    z = t / "two.zip"
    for d, pw in (("p1", "first"), ("p2", "second")):
        (t / d).mkdir()
        (t / d / f"{d}.txt").write_text(d * 100)
        seven(z, t / d, pw, "-mem=AES256")
    dst = t / "two"
    r = unpack(exe, z, dst, "first")
    assert (r["rc"], r["files"], r["skipped"], r["err"]) == (0, 1, 1, EKEYREJECTED) and (dst / "p1.txt").exists(), r


def test_large(exe: Path, t: Path) -> None:
    d = t / "large"
    d.mkdir()
    blob = random.Random(5).randbytes(1 << 20)
    data = b"".join(blob[i:] + blob[:i] for i in range(66))
    (d / "big.bin").write_bytes(data)
    z = seven(t / "large.zip", d, PW, "-mem=AES128", "-mm=Deflate", "-mx=1")
    assert z.stat().st_size > 65 << 20
    r = unpack(exe, z, t / "large-out", PW)
    assert r["rc"] == 0 and r["files"] == 1 and (t / "large-out/big.bin").read_bytes() == data, r


def test_fuzz(exe: Path, t: Path, files: dict[str, bytes], zips: dict[str, Path]) -> None:
    rng = random.Random(40)
    d = t / "fz"
    d.mkdir()
    small = {}
    for name in ("AES256-Deflate", "ZipCrypto-Deflate"):
        (t / "fs").mkdir(exist_ok=True)
        (t / "fs/a.txt").write_bytes(b"fuzz me " * 40)
        small[name] = seven(t / f"fz-{name}.zip", t / "fs", PW, f"-mem={name.split('-')[0]}").read_bytes()
    script = f"W {PW}\nA 1\n"
    for i in range(1200):
        b = bytearray(small["AES256-Deflate" if i % 2 else "ZipCrypto-Deflate"])
        for _ in range(rng.choice((1, 1, 2, 5))):
            b[rng.randrange(len(b))] = rng.randrange(256)
        if i % 9 == 0:
            del b[rng.randrange(len(b)):]
        (d / f"{i}.zip").write_bytes(b)
        script += U(d / f"{i}.zip", t / f"fzo{i % 2}/{i}") + f"T {d}/{i}.zip\n"
    for k in (0, 1):
        (t / f"fzo{k}").mkdir()
    run(exe, script)
    for o in t.glob("fzo*/*/*"):
        if o.is_file() and not o.is_symlink() and o.stat().st_size:
            o.chmod(0o600)                                             # the damage may be in the mode
            assert o.read_bytes() == b"fuzz me " * 40, f"wrong data accepted: {o}"
    no_residue(t / "fzo1", "fuzz")


def test_no_memory(exe: Path, t: Path, zips: dict[str, Path]) -> None:
    """every allocation of the run fails once: an error or a skipped member, never a crash or a torn file"""
    z, ends = zips["AES256-LZMA"], set()
    for kib in range(17400, 24000, 60):                               # the harness itself needs 17.5 MiB
        dst = t / f"mem{kib}"
        r = subprocess.run([str(exe)], input=f"W {PW}\nA 1\n{U(z, dst)}".encode(), capture_output=True, timeout=20,
                           preexec_fn=lambda n=kib << 10: resource.setrlimit(resource.RLIMIT_AS, (n, n)))
        if not r.stdout.strip():                                       # too little even for the harness
            continue
        assert r.returncode == 0, (kib, r)
        k = kv(r.stdout.decode().splitlines()[-1]) if b"rc=" in r.stdout else {"rc": -12}
        ends.add(k["rc"])
        if dst.exists():
            no_residue(dst, "no memory")
            assert all(p.stat().st_size == (t / "src" / p.name).stat().st_size for p in dst.iterdir()), kib
    assert -12 in ends and 0 in ends, ends


MUTANTS = [
    (CRYPT, "check byte", "return ok ? 0 : -EKEYREJECTED;\n}\n\n/* ---- WinZip", "return ok || l ? 0 : -EKEYREJECTED;\n}\n\n/* ---- WinZip"),
    (CRYPT, "verifier", "secret_equal(dk + 2 * key, l->data + salt, 2) && ", ""), (CRYPT, "mac ignored", "secret_equal(mac, l->mac, MAC_LEN) ? 0 : -EBADMSG", "0"),
    (CRYPT, "mac cut", "enum { STEP = 1 << 16, MAC_LEN = 10", "enum { STEP = 1 << 16, MAC_LEN = 9"), (CRYPT, "crc of AE-1", "l->no_crc = ver == 2;", "l->no_crc = true;"),
    (CRYPT, "crc of AE-2", "l->no_crc = ver == 2;", "l->no_crc = false;"), (CRYPT, "salt size", "salt = key / 2;", "salt = 16;"),
    (CRYPT, "bit 3", "(load_le16(h + 6) & 8) && ", "0 && "), (CRYPT, "no password", "if (!pw) return -ENOKEY;", "if (!pw) return -EINVAL;"),
    (CRYPT, "never asks", "return r == -ENOKEY || r == -EKEYREJECTED ? r : 0;", "return r > 0;"),
    (EXTRACT, "weak password as damage", "if (weak && data && !t->err) r = -EKEYREJECTED;", "if (weak && data && !t->err) r = -EBADMSG;"), (EXTRACT, "AES damage as password", "bool weak = !l.aes,", "bool weak = true,"),
    (UNPACK, "judge", "!r->links && r->first_error == -EKEYREJECTED ? -EKEYREJECTED : rc", "!r->links && r->first_error == -EKEYREJECTED ? 0 : rc"),
    (UNPACK, "asks nobody", "if (!g_secret_ask) return 0;", ""), (SECRET, "not forgotten", "    g_len = 0;\n}", "}"),
]


def test_mutants(t: Path, files: dict[str, bytes], zips: dict[str, Path]) -> None:
    survivors: list[str] = []
    few = {k: zips[k] for k in ("ZipCrypto-Deflate", "AES128-Copy", "AES256-LZMA", *(k for k in ("info-zip",) if k in zips))}

    def job(i: int, path: str, name: str, old: str, new: str):
        def go() -> None:
            text = (ROOT / path).read_text()
            assert text.count(old) == 1, f"mutation anchor: {name}"
            d = t / f"m{i}"
            d.mkdir()
            src = d / Path(path).name
            src.write_text(text.replace(old, new))
            exe = build(d / "b", engine=[str(src) if s == path else s for s in SRCS_ENGINE])
            try:
                test_good(exe, d, files, few)
                test_refused(exe, d, files, zips)
                test_tamper(exe, d, files, zips)
                test_weak_check(exe, d)
            except (AssertionError, FileNotFoundError):
                return
            survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {survivors}"
    print(f"[PASS] CZ8. {len(MUTANTS)}/{len(MUTANTS)} mutants are noticed")


def main() -> int:
    if not shutil.which("7z"):
        print("[SKIP] 7z is missing")
        return 0
    with H.workdir() as w:
        t = Path(w).resolve()
        exe = build(t / "b")
        files, zips = corpus(t)
        test_good(exe, t, files, zips)
        test_symlink(exe, t)
        print(f"[PASS] CZ1. {len(zips)} encrypted archives unpack and test")
        test_refused(exe, t, files, zips)
        print("[PASS] CZ2. no password or a wrong one: nothing written; without anybody to ask only the encrypted files are left out")
        test_weak_check(exe, t)
        print("[PASS] CZ3. a wrong password that passes the check byte is still called wrong and leaves nothing")
        test_tamper(exe, t, files, zips)
        test_other_passwords(exe, t)
        print("[PASS] CZ4. changed data and MACs, AE-1 and AE-2, members with another password")
        test_large(exe, t)
        print("[PASS] CZ5. a member above 64 MiB")
        test_fuzz(exe, t, files, zips)
        test_no_memory(exe, t, zips)
        print("[PASS] CZ6. 1200 damaged archives; every shortage of memory")
        if H.available("aarch64"):
            test_good(build(t / "arm", "aarch64"), t, files, zips, "aarch64")
            print("[PASS] CZ7. the same under qemu-aarch64")
        else:
            print("[SKIP] CZ7: aarch64 toolchain / qemu-user missing")
        test_mutants(t, files, zips)
    print("ALL ENCRYPTED ZIP TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
