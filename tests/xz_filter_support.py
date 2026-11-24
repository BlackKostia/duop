"""Shared parts of the xz BCJ / Delta filter tests (tests/test_c_xz_filters.py, tests/xzf_mut.py): machine-code-like data for every architecture
(the filters only change what looks like a branch) and the encoders - Python's lzma (liblzma) for the filters it knows, the `xz` command for ARM64."""

import lzma
import random
import struct
import subprocess

from xz_support import block_header, stream_header, xz, xz_cli

ARCHS = {
    "x86": lzma.FILTER_X86, "arm": lzma.FILTER_ARM, "armthumb": lzma.FILTER_ARMTHUMB, "powerpc": lzma.FILTER_POWERPC, "sparc": lzma.FILTER_SPARC, "ia64": lzma.FILTER_IA64,
}
CLI = {"arm64": "--arm64"}
ALIGN = {"x86": 1, "arm": 4, "armthumb": 2, "powerpc": 4, "sparc": 4, "ia64": 16, "arm64": 4}


def code(arch: str, size: int, seed: int = 1) -> bytes:
    """about `size` bytes of branch-heavy data for the architecture, with random filler between"""
    rnd = random.Random(seed * 7919 + size + sum(map(ord, arch)))
    out = bytearray()
    while len(out) < size:
        if rnd.random() < 0.3:
            out += rnd.randbytes(rnd.randrange(1, 40))
        if arch == "x86":
            out += bytes([rnd.choice((0xE8, 0xE9))]) + struct.pack("<i", rnd.choice((rnd.randint(-70000, 70000), rnd.randint(-2**31, 2**31 - 1), 0, -1, 0x00FFFFFF)))
            if rnd.random() < 0.3:
                out += bytes([rnd.choice((0xE8, 0xE9, 0, 0xFF))] * rnd.randrange(1, 4))
            if rnd.random() < 0.5:                                                    # dense bursts: branch bytes within a few bytes of each other
                out += bytes(rnd.choice((0xE8, 0xE8, 0xE9, 0, 0xFF, 0x12)) for _ in range(rnd.randrange(6, 40)))
        elif arch == "arm":
            out += struct.pack("<I", 0xEB000000 | rnd.randrange(1 << 24)) if rnd.random() < 0.7 else rnd.randbytes(4)
        elif arch == "armthumb":
            out += bytes([rnd.randrange(256), 0xF0 | rnd.randrange(8), rnd.randrange(256), 0xF8 | rnd.randrange(8)]) if rnd.random() < 0.7 else rnd.randbytes(2)
        elif arch == "powerpc":
            out += bytes([0x48 | rnd.randrange(4), rnd.randrange(256), rnd.randrange(256), (rnd.randrange(256) & ~3) | 1]) if rnd.random() < 0.7 else rnd.randbytes(4)
        elif arch == "sparc":
            out += bytes([0x40, rnd.randrange(0x40), rnd.randrange(256), rnd.randrange(256)]) if rnd.random() < 0.4 else (
                bytes([0x7F, 0xC0 | rnd.randrange(0x40), rnd.randrange(256), rnd.randrange(256)]) if rnd.random() < 0.5 else rnd.randbytes(4))
        elif arch == "ia64":
            b = bytearray(rnd.randbytes(16))
            b[0] = (b[0] & 0xE0) | rnd.choice((0x10, 0x11, 0x12, 0x13, 0x16, 0x17, 0x18, 0x19, 0x1C, 0x1D))
            out += b
            if rnd.random() < 0.5:                                                    # make the slots look like a branch: opcode 5, btype 0
                for slot in range(3):
                    bit = 5 + 41 * slot
                    v = int.from_bytes(out[-16:], "little")
                    v &= ~(0xF << (bit + 37)) & ~(0x7 << (bit + 9))
                    v |= 5 << (bit + 37)
                    out[-16:] = v.to_bytes(16, "little")
        elif arch == "arm64":
            r = rnd.random()
            out += struct.pack("<I", 0x94000000 | rnd.randrange(1 << 26)) if r < 0.4 else (
                struct.pack("<I", 0x90000000 | rnd.randrange(4) << 29 | rnd.choice((rnd.randrange(1 << 19), 0, 0x7FFFF, 0x7C000, 0x00004)) << 5 | rnd.randrange(32)) if r < 0.8 else rnd.randbytes(4))
        else:
            out += rnd.randbytes(64)
    return bytes(out[:size])


def delta_data(size: int, seed: int = 2) -> bytes:
    rnd = random.Random(seed + size)
    out = bytearray()
    v = [0] * 8
    while len(out) < size:
        for k in range(8):
            v[k] = (v[k] + rnd.choice((0, 1, 1, 2, 255, 3))) & 0xFF
        out += bytes(v)
    return bytes(out[:size])


def encode(plain: bytes, filters: list[tuple[str, dict]], check: str = "crc32", preset: int = 1, block: str | None = None) -> bytes:
    """xz stream through the filter chain [(name, options)] then LZMA2. Python's lzma when every filter is one it has, else the xz command."""
    if all(n in ARCHS or n == "delta" for n, _ in filters) and block is None:
        chain = [{"id": ARCHS.get(n, lzma.FILTER_DELTA), **o} for n, o in filters] + [{"id": lzma.FILTER_LZMA2, "preset": preset}]
        return lzma.compress(plain, format=lzma.FORMAT_XZ, check={"crc32": lzma.CHECK_CRC32, "crc64": lzma.CHECK_CRC64, "none": lzma.CHECK_NONE, "sha256": lzma.CHECK_SHA256}[check], filters=chain)
    args = []
    for n, o in filters:
        opts = ",".join(f"{'start' if k == 'start_offset' else k}={v}" for k, v in o.items())
        args.append(f"--{n}" + (f"={opts}" if opts else ""))
    args += [f"--lzma2=preset={preset}", f"--check={check}", "-F", "xz"] + ([f"--block-size={block}"] if block else [])
    return xz_cli(plain, *args)


def liblzma(stream: bytes) -> bytes | None:
    d = lzma.LZMADecompressor(format=lzma.FORMAT_XZ)
    try:
        out = d.decompress(stream)
    except lzma.LZMAError:
        return None
    return out if d.eof and not d.unused_data else None


def has_xz() -> bool:
    return subprocess.run(["xz", "--version"], capture_output=True).returncode == 0


def with_chain(plain: bytes, filters: list[tuple[int, bytes]]) -> bytes:
    """a one-block stream (check none) whose block header has the given filter chain [(id, props)] and whose LZMA2 data is liblzma's for `plain`: valid except
    for what the chain says, so the verdict is the header's"""
    import struct
    import zlib
    from xz_craft import Parsed, make_index
    s = xz(plain, "none")
    p = Parsed(s)
    lz2 = s[p.data:p.data + p.lzma2_len]
    hdr = block_header(filters)
    pad = bytes(p.pad)
    unpadded = len(hdr) + len(lz2)
    index = make_index([(unpadded, len(plain))])
    flags = bytes([0, 0])
    footer_body = struct.pack("<I", len(index) // 4 - 1) + flags
    return stream_header(0) + hdr + lz2 + pad + index + struct.pack("<I", zlib.crc32(footer_body)) + footer_body + b"YZ"


def _dict_code(hdr: bytes) -> int:
    # the header is: size, flags, [filter id 0x21, props size 1, dict code], padding, crc32
    i = hdr.index(bytes([0x21, 0x01]), 2)
    return hdr[i + 2]


def refused_streams() -> dict[str, bytes]:
    """streams whose block header is refused, by name: RISC-V (-EOPNOTSUPP), everything else -EINVAL"""
    plain = b"refused chains " * 30
    lz = (0x21, bytes([_dict_code(xz(plain, "none")[12:12 + (xz(plain, "none")[12] + 1) * 4])]))

    def hdr(filters) -> bytes:
        return with_chain(plain, filters)

    return {
        "riscv": hdr([(0x0B, b""), lz]), "unknown 0x0C": hdr([(0x0C, b""), lz]), "unknown 0x40": hdr([(0x40, b""), lz]),
        "x86 last": hdr([lz, (0x04, b"")]), "delta last": hdr([lz, (0x03, bytes([0]))]), "delta only": hdr([(0x03, bytes([0]))]), "x86 only": hdr([(0x04, b"")]),
        "x86 props 1": hdr([(0x04, b"\x00"), lz]), "x86 props 3": hdr([(0x04, bytes(3)), lz]), "delta props 0": hdr([(0x03, b""), lz]), "delta props 2": hdr([(0x03, bytes(2)), lz]),
        "arm start 1": hdr([(0x07, bytes([1, 0, 0, 0])), lz]), "ia64 start 8": hdr([(0x06, bytes([8, 0, 0, 0])), lz]), "thumb start 1": hdr([(0x08, bytes([1, 0, 0, 0])), lz]),
        "five filters": hdr([(0x03, bytes([0]))] * 4 + [lz]),
        "good chain": hdr([(0x03, bytes([1])), (0x04, b""), lz]),
    }
