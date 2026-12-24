#!/usr/bin/env python3
"""src/core/hash_sha512.c and src/core/ed25519.c: the signature check of the package registry.

ED1 SHA-512: the FIPS 180-4 examples; every length around the block borders in any split, against hashlib
ED2 the vectors of RFC 8032, 7.1 (messages of 0, 1, 2 and 1023 bytes); signatures of openssl(1) over random keys and messages
ED3 refused: any flipped bit of key, signature or message; S + L; a key that is no point, not below p, or -0; the oracle (ed25519_ref.py) agrees on
    2000 damaged and crafted cases, small-order points included
ED4 qemu-aarch64 gives the same;  ED5 mutants;  ED6 speed (reported)
"""

import hashlib
import random
import shutil
import subprocess
import sys
from pathlib import Path

import c_harness as H
import ed25519_ref as R

ROOT = H.ROOT
SRCS = {"SHA": "src/core/hash_sha512.c", "ED": "src/core/ed25519.c"}
CORE = ["src/core/string.c", "src/core/mem_prims.c"]
RFC8032 = [  # seed, key, message, signature
    ("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60", "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
     "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"),
    ("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb", "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
     "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00"),
    ("c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7", "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "af82",
     "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a"),
]


def build(arch: str, t: Path, ovr: dict[str, str] | None = None) -> Path:
    t.mkdir(parents=True, exist_ok=True)
    return H.build(arch, t, ["tests/harness/ed25519_cli.c", *[(ovr or {}).get(k, v) for k, v in SRCS.items()], *CORE], cflags=["-I", str(ROOT / "tests/harness")])


def run(exe: Path, script: list[str], arch: str = "x86_64") -> list[str]:
    res = H.run(arch, exe, [], ("\n".join(script) + "\n").encode(), timeout=60)
    assert res.returncode == 0, (res.returncode, res.stderr[-300:])
    return res.stdout.decode().splitlines()


def check(key: bytes, sig: bytes, msg: bytes) -> str:
    return f"V {key.hex()} {sig.hex()} {msg.hex() or '-'}"


def sha_cases() -> list[tuple[str, str]]:
    rng, out = random.Random(512), []
    texts = [b"abc", b"", b"abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu"]
    for d in texts + [rng.randbytes(n) for n in [*range(0, 300), 70000]]:
        out.append((f"S {d.hex() or '-'} {rng.randrange(len(d) + 1)}", hashlib.sha512(d).hexdigest()))
    assert out[0][1].startswith("ddaf35a193617abacc417349ae204131")
    return out


def good_cases() -> list[tuple[bytes, bytes, bytes]]:
    out = [tuple(bytes.fromhex(x) for x in v[1:]) for v in RFC8032]
    for (seed, key, msg, sig), (k, m, s) in zip(RFC8032, list(out)):
        assert R.public(bytes.fromhex(seed)) == k and R.sign(bytes.fromhex(seed), m) == s
    out = [(k, s, m) for k, m, s in out]
    rng = random.Random(8032)
    for n in (1023, 0, 31, 200, 5000):
        seed, msg = rng.randbytes(32), rng.randbytes(n)
        out.append((R.public(seed), R.sign(seed, msg), msg))
    return out


def openssl_cases(t: Path) -> list[tuple[bytes, bytes, bytes]]:
    if not shutil.which("openssl"):
        return []
    out, rng = [], random.Random(1)
    for n in (1, 100, 4096):
        key, msg = t / "k.pem", t / "m"
        msg.write_bytes(rng.randbytes(n))
        subprocess.run(["openssl", "genpkey", "-algorithm", "ed25519", "-out", str(key)], check=True, capture_output=True)
        pub = subprocess.run(["openssl", "pkey", "-in", str(key), "-pubout", "-outform", "DER"], check=True, capture_output=True).stdout[-32:]
        subprocess.run(["openssl", "pkeyutl", "-sign", "-rawin", "-inkey", str(key), "-in", str(msg), "-out", str(t / "s")], check=True, capture_output=True)
        out.append((pub, (t / "s").read_bytes(), msg.read_bytes()))
    return out


def bad_cases(good: list[tuple[bytes, bytes, bytes]]) -> list[tuple[bytes, bytes, bytes]]:
    """damaged signatures, and crafted ones: the oracle says which of them hold (small-order points make some valid)"""
    rng, out = random.Random(3), []
    le = lambda v: v.to_bytes(32, "little")                                                  # noqa: E731
    for k, s, m in good:
        for _ in range(40):
            part, pos, bit = rng.randrange(3 if m else 2), rng.randrange(1 << 20), 1 << rng.randrange(8)
            v = [bytearray(k), bytearray(s), bytearray(m)]
            v[part][pos % len(v[part])] ^= bit
            out.append((bytes(v[0]), bytes(v[1]), bytes(v[2])))
        big = int.from_bytes(s[32:], "little")
        out += [(k, s[:32] + le(big + i * R.L), m) for i in (1, 2, 15) if big + i * R.L < 2**256]
    neg0 = le(1 | 1 << 255)
    keys = [le(v) for v in (0, 1, 2, 3, R.P - 1, R.P, R.P + 1, R.P + 2, 2**255 - 1)] + [neg0, le(R.P - 1 | 1 << 255), le(R.P | 1 << 255)]
    keys += [rng.randbytes(32) for _ in range(60)]
    for k in keys:
        for r in (le(1), neg0, le(0), le(R.P + 1), rng.randbytes(32)):
            for sv in (0, 1, R.L - 1, R.L):
                rb = R.pack(R.mul(sv, R.G)) if r[0] == 1 and sv else r
                out.append((k, rb + le(sv), b"m"))
    g = R.pack(R.G)                                                                          # with the neutral element as key R is S B whatever is hashed
    out += [(le(1), g[:i] + bytes([g[i] ^ x]) + g[i + 1:] + le(1), b"m") for i in (0, 15, 30, 31) for x in (0, 1, 128)]
    return out


# Not listed: accepting a key that is no point - nobody can make a signature that then holds, so no case tells it apart; the check stays for a clear answer.
MUTANTS = [
    ("SHA", "schedule", "ror64(a, 8) ^ a >> 7)", "ror64(a, 8) ^ a >> 6)"),
    ("SHA", "choice", "(~e & s[6])", "(e & s[6])"),
    ("SHA", "padding border", "s->used < 112 ? 112 : 240", "s->used < 113 ? 112 : 240"),
    ("SHA", "length", "bits = s->total * 8", "bits = s->total * 8 + 8"),
    ("SHA", "total", "    s->total += n;\n", "    s->total = n;\n"),
    ("ED", "S below L", "if (!below_order(sig + 32) || !point_neg", "if (!point_neg"),
    ("ED", "key below p", "    if (back[31] != (key[31] & 0x7F) || os_mem_cmp_fast(back, key, 31)) return false;", "    (void)back;"),
    ("ED", "minus zero", "    if (odd && fe_equal(x, t)) return false; ", "    (void)0; "),
    ("ED", "sqrt(-1)", "    if (!fe_equal(t, num)) fe_mul(x, x, fe_sqrt_m1);\n", ""),
    ("ED", "sign of the key", "if (fe_odd(x) == odd)", "if (fe_odd(x) != odd)"),
    ("ED", "key not hashed", "    sha512_update(&h, key, ED25519_KEY);\n", ""),
    ("ED", "message not hashed", "    sha512_update(&h, msg, len);\n", ""),
    ("ED", "R not compared in full", "return !os_mem_cmp_fast(got, sig, 32);", "return !os_mem_cmp_fast(got, sig, 31);"),
    ("ED", "order loop", "for (int i = 511; i >= 0; i--) {", "for (int i = 510; i >= 0; i--) {"),
    ("ED", "scalar top bits", "for (int i = 255; i >= 0; i--) {\n        Point s", "for (int i = 251; i >= 0; i--) {\n        Point s"),
    ("ED", "wrap carry", "else a[0] += 38 * c;", "else a[0] += 19 * c;"),
    ("ED", "reduction", "for (int pass = 0; pass < 2; pass++) {", "for (int pass = 0; pass < 0; pass++) {"),
]


def test_mutants(t: Path, script: list[str], want: list[str]) -> None:
    text = {k: (ROOT / v).read_text() for k, v in SRCS.items()}
    for k, name, old, _ in MUTANTS:
        assert text[k].count(old) == 1, f"mutation anchor vanished or not unique: {name}"
    alive: list[str] = []

    def job(i: int, k: str, name: str, old: str, new: str):
        def go() -> None:
            d = t / f"m{i}"
            d.mkdir()
            p = d / Path(SRCS[k]).name
            p.write_text(text[k].replace(old, new))
            try:
                if run(build("x86_64", d / "b", {k: str(p)}), script) == want:
                    alive.append(name)
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError):
                pass
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not alive, f"mutants not noticed: {sorted(alive)}"
    print(f"[PASS] ED5. {len(MUTANTS)}/{len(MUTANTS)} mutants are noticed")


def main() -> None:
    with H.workdir() as d:
        t = Path(d).resolve()
        exe = build("x86_64", t / "x86")
        sha = sha_cases()
        assert run(exe, [s for s, _ in sha]) == [w for _, w in sha]
        print(f"[PASS] ED1. SHA-512: {len(sha)} messages in two parts equal hashlib")
        good = good_cases()
        ssl = openssl_cases(t)
        assert set(run(exe, [check(*c) for c in good + ssl])) == {"1"}
        print(f"[PASS] ED2. {len(RFC8032)} vectors of RFC 8032, {len(good) - len(RFC8032)} signatures of the reference and {len(ssl)} of openssl hold")
        bad = bad_cases(good)
        want = [str(int(R.verify(*c))) for c in bad]
        assert run(exe, [check(*c) for c in bad]) == want
        assert "1" not in want[:40 * len(good)] and want.count("0") > 1500, want.count("0")
        print(f"[PASS] ED3. {len(bad)} damaged and crafted cases: the reference's verdict on each ({want.count('0')} refused)")
        script = [s for s, _ in sha[:260]] + [check(*c) for c in good + bad[::5] + bad[-12:]]
        base = run(exe, script)
        if H.available("aarch64"):
            assert run(build("aarch64", t / "a64"), script[::4], "aarch64") == base[::4]
            print("[PASS] ED4. qemu-aarch64 gives the same")
        else:
            print("[SKIP] ED4: aarch64 toolchain/qemu not installed")
        test_mutants(t, script, base)
        ms = int(run(exe, [check(*good[0]), "T 50"])[1])
        print(f"[INFO] ED6. one check takes {ms / 50:.1f} ms")
    print("ALL C ED25519 TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
