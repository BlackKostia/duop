"""Shared parts of the LZMA1 (.lzma, zip method 14) tests (tests/test_c_lzma_alone.py, tests/lzma_mut.py): the harness build, streams from liblzma
(Python's lzma), and a small literal-only LZMA encoder - liblzma always writes an end marker, so it is the only way to get a stream of a known size
that has none, as 7-Zip and the old lzma-utils wrote them."""

import lzma
import struct
import zipfile
import io
from pathlib import Path

import c_harness as H
from xz_support import corpus

ROOT = H.ROOT
SRCS = ["tests/harness/lzma_cli.c", "src/fs/lzma_alone.c", "src/fs/xz_filter.c", "src/fs/xz_dec.c", "src/fs/lzma2_dec.c", "src/fs/lzma_dec.c", "src/fs/inflate.c", "src/core/hash.c",
        "src/core/hash_crc64.c", "src/core/string.c", "src/core/utf8.c", "src/core/memory.c", "src/core/syscall.c", "src/core/try_rt.c", "src/core/mem_prims.c"]
UNKNOWN = 2**64 - 1


def build(work: Path, arch: str = "x86_64", srcs: list[str] | None = None) -> Path:
    work.mkdir(parents=True, exist_ok=True)
    return H.build(arch, work, srcs or SRCS, cflags=["-I", str(ROOT / "tests/harness")])


def alone(data: bytes, **lz) -> bytes:
    """A .lzma file from liblzma: unknown size, end marker. lz: dict_size, lc, lp, pb, preset, mode, nice_len, depth."""
    return lzma.compress(data, format=lzma.FORMAT_ALONE, filters=[{"id": lzma.FILTER_LZMA1, **({"preset": 6} | lz)}])


def header(props: int, dict_size: int, usize: int) -> bytes:
    return bytes([props]) + struct.pack("<IQ", dict_size, usize)


def with_size(stream: bytes, usize: int) -> bytes:
    """the liblzma file with the real size in its header (and its end marker kept: allowed with a known size)"""
    return stream[:5] + struct.pack("<Q", usize) + stream[13:]


class RangeEncoder:
    def __init__(self) -> None:
        self.low, self.range, self.cache, self.cache_size, self.out = 0, 0xFFFFFFFF, 0, 1, bytearray()

    def shift_low(self) -> None:
        if self.low < 0xFF000000 or self.low >= 1 << 32:
            carry, temp = self.low >> 32, self.cache
            while True:
                self.out.append((temp + carry) & 0xFF)
                temp = 0xFF
                self.cache_size -= 1
                if not self.cache_size:
                    break
            self.cache = (self.low >> 24) & 0xFF
        self.cache_size += 1
        self.low = (self.low & 0x00FFFFFF) << 8

    def bit(self, probs: list[int], i: int, b: int) -> None:
        p = probs[i]
        bound = (self.range >> 11) * p
        if b == 0:
            self.range = bound
            probs[i] += (2048 - p) >> 5
        else:
            self.low += bound
            self.range -= bound
            probs[i] -= p >> 5
        while self.range < 1 << 24:
            self.range = (self.range << 8) & 0xFFFFFFFF
            self.shift_low()

    def flush(self) -> bytes:
        for _ in range(5):
            self.shift_low()
        return bytes(self.out)


def literals(data: bytes, lc: int = 3, lp: int = 0, pb: int = 2) -> bytes:
    """the LZMA stream (no header, no end marker) that codes `data` as literals only"""
    rc = RangeEncoder()
    is_match = [1024] * (12 * 16)
    lit = [1024] * (0x300 << (lc + lp))
    prev = 0
    for pos, byte in enumerate(data):
        rc.bit(is_match, 0 * 16 + (pos & ((1 << pb) - 1)), 0)                       # state 0: only literals
        base = 0x300 * (((pos & ((1 << lp) - 1)) << lc) + (prev >> (8 - lc)))
        m = 1
        for k in range(7, -1, -1):
            b = (byte >> k) & 1
            rc.bit(lit, base + m, b)
            m = (m << 1) | b
        prev = byte
    return rc.flush()


def lit_file(data: bytes, lc: int = 3, lp: int = 0, pb: int = 2, dict_size: int = 1 << 16, known: bool = True) -> bytes:
    """a known-size .lzma file with no end marker (7-Zip, lzma-utils): header + literals"""
    return header((pb * 5 + lp) * 9 + lc, dict_size, len(data) if known else UNKNOWN) + literals(data, lc, lp, pb)


def zip_lzma_members(files: dict[str, bytes]) -> list[tuple[str, bytes, bytes]]:
    """(name, plain, the raw method-14 data) of the members of a zip that Python (liblzma) writes"""
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_LZMA) as zf:
        for n, d in files.items():
            zf.writestr(n, d)
    z = buf.getvalue()
    out = []
    with zipfile.ZipFile(io.BytesIO(z)) as zf:
        for zi in zf.infolist():
            nlen, elen = struct.unpack_from("<HH", z, zi.header_offset + 26)
            start = zi.header_offset + 30 + nlen + elen
            out.append((zi.filename, files[zi.filename], z[start:start + zi.compress_size]))
    return out


def plains() -> dict[str, bytes]:
    return corpus()
