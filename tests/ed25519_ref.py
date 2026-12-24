"""Ed25519 as RFC 8032 (section 6) describes it, in plain Python: the signer of the registry tests and the oracle of src/core/ed25519.c."""

import hashlib

P = 2**255 - 19
L = 2**252 + 27742317777372353535851937790883648493
D = -121665 * pow(121666, -1, P) % P
I = pow(2, (P - 1) // 4, P)


def recover_x(y: int, sign: int) -> int | None:
    if y >= P:
        return None
    x2 = (y * y - 1) * pow(D * y * y + 1, -1, P) % P
    x = pow(x2, (P + 3) // 8, P)
    if (x * x - x2) % P:
        x = x * I % P
    if (x * x - x2) % P or (x == 0 and sign):
        return None
    return P - x if x & 1 != sign else x


GY = 4 * pow(5, -1, P) % P
G = (recover_x(GY, 0), GY, 1, recover_x(GY, 0) * GY % P)


def add(p, q):
    a, b = (p[1] - p[0]) * (q[1] - q[0]) % P, (p[1] + p[0]) * (q[1] + q[0]) % P
    c, d = 2 * p[3] * q[3] * D % P, 2 * p[2] * q[2] % P
    e, f, g, h = b - a, d - c, d + c, b + a
    return e * f % P, g * h % P, f * g % P, e * h % P


def mul(s: int, p):
    q = (0, 1, 1, 0)
    while s:
        if s & 1:
            q = add(q, p)
        p, s = add(p, p), s >> 1
    return q


def pack(p) -> bytes:
    zi = pow(p[2], -1, P)
    x, y = p[0] * zi % P, p[1] * zi % P
    return (y | (x & 1) << 255).to_bytes(32, "little")


def unpack(b: bytes):
    v = int.from_bytes(b, "little")
    y = v & (1 << 255) - 1
    x = recover_x(y, v >> 255)
    return None if x is None else (x, y, 1, x * y % P)


def challenge(r: bytes, key: bytes, msg: bytes) -> int:
    return int.from_bytes(hashlib.sha512(r + key + msg).digest(), "little") % L


def expand(seed: bytes) -> tuple[int, bytes]:
    h = hashlib.sha512(seed).digest()
    a = int.from_bytes(h[:32], "little")
    return a & (1 << 254) - 8 | 1 << 254, h[32:]


def public(seed: bytes) -> bytes:
    return pack(mul(expand(seed)[0], G))


def sign(seed: bytes, msg: bytes) -> bytes:
    a, prefix = expand(seed)
    key = pack(mul(a, G))
    r = int.from_bytes(hashlib.sha512(prefix + msg).digest(), "little") % L
    rb = pack(mul(r, G))
    return rb + ((r + challenge(rb, key, msg) * a) % L).to_bytes(32, "little")


def verify(key: bytes, sig: bytes, msg: bytes) -> bool:
    a, s = unpack(key), int.from_bytes(sig[32:], "little")
    if a is None or s >= L:
        return False
    neg = (P - a[0], a[1], 1, P - a[3])
    return pack(add(mul(s, G), mul(challenge(sig[:32], key, msg), neg))) == sig[:32]
