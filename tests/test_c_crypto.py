#!/usr/bin/env python3
"""src/core/crypto_sha1.c (SHA-1, HMAC-SHA1, PBKDF2) and src/core/aes.c (AES in bit slices).

CR1 vectors of the standards: FIPS 180-4, RFC 2202, RFC 6070, FIPS 197 (all S-box entries through SP 800-38A blocks), SP 800-38A CBC
CR2 random data against hashlib, hmac and openssl: every length around the block borders, any split, all three key sizes, wrong key sizes
CR3 secrets: contexts are wiped, the comparison sees every byte, aes.o reads no table;  CR4 qemu-aarch64;  CR5 mutants;  CR6 speed (reported)
"""

import hashlib
import hmac
import random
import shutil
import subprocess
import sys
from pathlib import Path

import c_harness as H

ROOT = H.ROOT
SRCS = {"SHA": "src/core/crypto_sha1.c", "AES": "src/core/aes.c"}
CORE = ["src/core/string.c", "src/core/mem_prims.c"]

A8 = "2b7e151628aed2a6abf7158809cf4f3c"
A24 = "8e73b0f7da0e6452c810f32b809079e562f8ead2522c6b7b"
A32 = "603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4"
PLAIN = "6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e5130c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710"
IV = "000102030405060708090a0b0c0d0e0f"
SEQ = bytes(range(32)).hex()
FIPS197 = "00112233445566778899aabbccddeeff"
VECTORS = [  # script line, the answer
    ("S 616263 1", "a9993e364706816aba3e25717850c26c9cd0d89d"),
    ("S - 0", "da39a3ee5e6b4b0d3255bfef95601890afd80709"),
    ("S " + b"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq".hex() + " 5", "84983e441c3bd26ebaae4aa1f95129e5e54670f1"),
    ("H " + "0b" * 20 + " " + b"Hi There".hex() + " 0", "b617318655057264e28bc0b6fb378c8ef146be00"),
    ("H " + b"Jefe".hex() + " " + b"what do ya want for nothing?".hex() + " 9", "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79"),
    ("H " + "aa" * 80 + " " + b"Test Using Larger Than Block-Size Key - Hash Key First".hex() + " 3", "aa4ae5e15272d00e95705637ce8a3b55ed402112"),
    ("P 70617373776f7264 73616c74 1 20", "0c60c80f961f0e71f3a9b524af6012062fe037a6"),
    ("P 70617373776f7264 73616c74 2 20", "ea6c014dc72d6f8ccd1ed92ace1d41f0d8de8957"),
    ("P 70617373776f7264 73616c74 4096 20", "4b007901b765489abead49d926f721d065a429c1"),
    ("P " + b"passwordPASSWORDpassword".hex() + " " + b"saltSALTsaltSALTsaltSALTsaltSALTsalt".hex() + " 4096 25", "3d2eec4fe41c849b80c8d83662c0e44a8b291a964cf2f07038"),
    (f"E {SEQ[:32]} {FIPS197 * 4}", "69c4e0d86a7b0430d8cdb78070b4c55a" * 4),
    (f"E {SEQ[:48]} {FIPS197 * 4}", "dda97ca4864cdfe06eaf70a0ec0d7191" * 4),
    (f"E {SEQ} {FIPS197 * 4}", "8ea2b7ca516745bfeafc49904b496089" * 4),
    (f"E {A8} {PLAIN}", "3ad77bb40d7a3660a89ecaf32466ef97f5d3d58503b9699de785895a96fdbaaf43b1cd7f598ece23881b00e3ed0306887b0c785e27e8ad3f8223207104725dd4"),
    (f"E {A24} {PLAIN}", "bd334f1d6e45f25ff712a214571fa5cc974104846d0ad3ad7734ecb3ecee4eefef7afd2270e2e60adce0ba2face6444e9a4b41ba738d6c72fb16691603c18e0e"),
    (f"E {A32} {PLAIN}", "f3eed1bdb5d2a03c064b5a7e3db181f8591ccb10d410ed26dc5ba74a31362870b6ed21b99ca6f4f9f153e7b1beafed1d23304b7a39f9f3ff067d8d8f9e24ecc7"),
    (f"C {A8} {IV} 7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b273bed6b8e3c1743b7116e69e222295163ff1caa1681fac09120eca307586e1a7 1",
     PLAIN + "\n3ff1caa1681fac09120eca307586e1a7"),
    (f"C {A32} {IV} f58c4c04d6e5f1ba779eabfb5f7bfbd69cfc4e967edb808d679f777bc6702c7d39f23369a9d9bacfa530e26304231461b2eb05e2c39be9fcda6c19078c6a9d1b 4",
     PLAIN + "\nb2eb05e2c39be9fcda6c19078c6a9d1b"),
    ("Q 0011 0011", "01"), ("E 00112233 " + "00" * 64, "bad key"), ("R " + "00" * 17 + " 00 0", "bad key"),
]


def build(arch: str, t: Path, ovr: dict[str, str] | None = None) -> Path:
    t.mkdir(parents=True, exist_ok=True)
    return H.build(arch, t, ["tests/harness/crypto_cli.c", *[(ovr or {}).get(k, v) for k, v in SRCS.items()], *CORE], cflags=["-I", str(ROOT / "tests/harness")])


def run(exe: Path, script: list[str], arch: str = "x86_64") -> list[str]:
    res = H.run(arch, exe, [], ("\n".join(script) + "\n").encode(), timeout=60)
    assert res.returncode == 0, (res.returncode, res.stderr[-300:])
    return res.stdout.decode().splitlines()


def openssl(mode: str, key: bytes, data: bytes, iv: bytes = b"") -> bytes:
    cmd = ["openssl", "enc", f"-aes-{len(key) * 8}-{mode}", "-K", key.hex(), "-nopad", *(["-iv", iv.hex()] if iv else [])]
    return subprocess.run(cmd, input=data, capture_output=True, check=True).stdout


def random_cases() -> list[tuple[str, str]]:
    rng, out = random.Random(39), []
    for n in [*range(0, 200), 1000, 65537]:
        d = rng.randbytes(n)
        out.append((f"S {d.hex() or '-'} {rng.randrange(n + 1)}", hashlib.sha1(d).hexdigest()))
    for n in (0, 1, 19, 20, 63, 64, 65, 128, 300):
        k, d = rng.randbytes(n), rng.randbytes(rng.randrange(1, 300))
        out.append((f"H {k.hex() or '-'} {d.hex()} {rng.randrange(len(d))}", hmac.new(k, d, "sha1").hexdigest()))
    for bits in (16, 24, 32):                                          # WinZip: two keys and two check bytes from 1000 rounds
        pw, salt, n = rng.randbytes(rng.randrange(1, 90)), rng.randbytes(bits // 2), 2 * bits + 2
        out.append((f"P {pw.hex()} {salt.hex()} 1000 {n}", hashlib.pbkdf2_hmac("sha1", pw, salt, 1000, n).hex()))
    for bits in (16, 24, 32) * 4 if shutil.which("openssl") else ():
        k, d, iv, n = rng.randbytes(bits), rng.randbytes(64), rng.randbytes(16), rng.randrange(1, 12)
        enc = openssl("ecb", k, d)
        out += [(f"E {k.hex()} {d.hex()}", enc.hex()), (f"D {k.hex()} {enc.hex()}", d.hex())]
        d = rng.randbytes(16 * n)
        enc = openssl("cbc", k, d, iv)
        out.append((f"C {k.hex()} {iv.hex()} {enc.hex()} {rng.randrange(n + 1)}", d.hex() + "\n" + enc[-16:].hex()))
        d = rng.randbytes(rng.randrange(1, 6000))
        ks = openssl("ecb", k, b"".join(i.to_bytes(16, "little") for i in range(1, len(d) // 16 + 2)))
        out.append((f"R {k.hex()} {d.hex()} {rng.randrange(len(d))}", bytes(x ^ y for x, y in zip(d, ks)).hex()))
    base = rng.randbytes(20)
    for i in range(20):
        out.append((f"Q {base.hex()} {bytes(b ^ (1 << i % 8 if i == j else 0) for j, b in enumerate(base)).hex()}", "00"))
    return out


def check(exe: Path, cases: list[tuple[str, str]], arch: str = "x86_64") -> None:
    got, want = run(exe, [c[0] for c in cases], arch), [ln for c in cases for ln in c[1].split("\n")]
    for g, w in zip(got, want):
        assert g == w, f"got {g[:80]}, want {w[:80]}"
    assert len(got) == len(want), (len(got), len(want))


def test_no_tables(t: Path) -> None:
    """an S-box table is 256 bytes of constants: the object file must have no room for one"""
    obj = t / "aes.o"
    subprocess.run(["gcc", "-std=gnu2x", "-Os", "-ffreestanding", "-funsigned-char", "-I", str(ROOT / "include"), "-c", str(ROOT / SRCS["AES"]), "-o", str(obj)], check=True)
    out = subprocess.run(["size", "-A", str(obj)], capture_output=True, text=True, check=True).stdout
    room = sum(int(ln.split()[1]) for ln in out.splitlines() if ln.startswith((".rodata", ".data", ".bss")))
    assert room < 256, out


MUTANTS = [
    ("SHA", "round constant", "0x8F1BBCDC", "0x8F1BBCDD"), ("SHA", "padding border", "s->used > SHA1_BLOCK - 8", "s->used > SHA1_BLOCK - 7"),
    ("SHA", "length", "(uint32_t)(bits >> 32)", "1"), ("SHA", "long key", "if (n > SHA1_BLOCK) {", "if (n >= SHA1_BLOCK) {"),
    ("SHA", "outer pad", "0x36 ^ 0x5C", "0x5C"), ("SHA", "one round less", "uint32_t i = 1; i < rounds", "uint32_t i = 2; i < rounds"),
    ("SHA", "same block", "put_be32(num, block);", "put_be32(num, 1);"), ("SHA", "last byte ignored", "size_t i = 0; i < n; i++) {\n        diff", "size_t i = 1; i < n; i++) {\n        diff"),
    ("SHA", "not wiped", "    secret_wipe(s, sizeof *s);\n", ""),
    ("AES", "sbox", "t38 = t27 ^ t36", "t38 = t27 ^ t35"), ("AES", "sbox not", "t55 ^ ~t67", "t55 ^ t67"), ("AES", "unmap", "q[4] = g ^ b ^ d;", "q[4] = g ^ b ^ e;"),
    ("AES", "192 as 256", "nk == 8 && i % nk == 4", "nk >= 6 && i % nk == 4"), ("AES", "256 middle", "} else if (nk == 8 && i % nk == 4) {", "} else if (0) {"),
    ("AES", "rcon wraps", "(rcon >> 7) * 0x11B", "(rcon >> 8) * 0x11B"), ("AES", "last mix", "if (r < a->rounds) mix_columns(q);", "mix_columns(q);"),
    ("AES", "iv not kept", "os_mem_copy_fast(iv, in + n - AES_BLOCK, AES_BLOCK);", "os_mem_copy_fast(iv, in, AES_BLOCK);"),
    ("AES", "counter from 0", "c->next = 1;", "c->next = 0;"), ("AES", "key size", "if (n != 16 && n != 24 && n != 32) return false;", "if (n < 16) return false;"),
]


def test_mutants(t: Path, cases: list[tuple[str, str]]) -> None:
    survivors: list[str] = []

    def job(i: int, key: str, name: str, old: str, new: str):
        def go() -> None:
            src = (ROOT / SRCS[key]).read_text()
            assert src.count(old) == 1, f"mutation anchor: {name}"
            d = t / f"m{i}"
            d.mkdir()
            (d / Path(SRCS[key]).name).write_text(src.replace(old, new))
            try:
                check(build("x86_64", d, {key: str(d / Path(SRCS[key]).name)}), cases)
            except (AssertionError, subprocess.TimeoutExpired):
                return
            survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {survivors}"
    print(f"[PASS] CR5. {len(MUTANTS)}/{len(MUTANTS)} mutants are noticed")


def main() -> int:
    with H.workdir() as w:
        t = Path(w).resolve()
        exe = build("x86_64", t / "x86")
        check(exe, VECTORS)
        print(f"[PASS] CR1. {len(VECTORS)} vectors of FIPS 180-4, RFC 2202, RFC 6070, FIPS 197 and SP 800-38A")
        cases = VECTORS + random_cases()
        check(exe, cases)
        print(f"[PASS] CR2. {len(cases) - len(VECTORS)} random cases against hashlib, hmac and openssl")
        test_no_tables(t)
        print("[PASS] CR3. contexts are wiped, the comparison sees every byte, no table lookups")
        if H.available("aarch64"):
            check(build("aarch64", t / "arm"), cases, "aarch64")
            print("[PASS] CR4. the same under qemu-aarch64")
        else:
            print("[SKIP] CR4: aarch64 toolchain / qemu-user missing")
        test_mutants(t, cases)
        cbc, ctr, kdf = (max(1, int(x)) for x in run(exe, ["T c 64", "T r 64", "T p 100000"]))
        print(f"[INFO] CR6. AES-256: CBC back {64000 // cbc} MiB/s, CTR {64000 // ctr} MiB/s; PBKDF2 {100000 // kdf} rounds/ms")
    print("ALL C CRYPTO TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
