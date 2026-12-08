"""A small ISO 9660 writer for tests/test_c_arc_iso.py: hand-placed sectors, records with system-use areas, Rock Ridge entries, an SVD for Joliet. Only what the edge cases need -
the images of the real tools (genisoimage, xorriso) come from those tools."""

import struct
import time

SECTOR = 2048
T0 = 1700000000


def both32(v: int) -> bytes:
    return struct.pack("<I", v) + struct.pack(">I", v)


def both16(v: int) -> bytes:
    return struct.pack("<H", v) + struct.pack(">H", v)


def date7(t: int = T0, gmt: int = 0) -> bytes:
    g = time.gmtime(t)
    return bytes([g.tm_year - 1900, g.tm_mon, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec, gmt & 0xFF])


def rec(ident: bytes, lba: int, size: int, flags: int = 0, su: bytes = b"", t: int = T0, unit: int = 0, gap: int = 0) -> bytes:
    r = bytearray(33)
    r[2:10] = both32(lba)
    r[10:18] = both32(size)
    r[18:25] = date7(t)
    r[25] = flags
    r[26], r[27] = unit, gap
    r[28:32] = both16(1)
    r[32] = len(ident)
    r += ident
    if len(ident) % 2 == 0:
        r += b"\0"
    r += su
    if len(r) % 2:
        r += b"\0"
    r[0] = len(r)
    assert len(r) <= 255, len(r)
    return bytes(r)


def dir_extent(records: list[bytes]) -> bytes:
    """Records in sectors: one never crosses a sector, the rest of a sector is zero."""
    out = bytearray()
    for r in records:
        if len(out) % SECTOR + len(r) > SECTOR:
            out += bytes(-len(out) % SECTOR)
        out += r
    return bytes(out + bytes(-len(out) % SECTOR))


def susp(sig: bytes, data: bytes, ver: int = 1) -> bytes:
    return sig + bytes([4 + len(data), ver]) + data


def sp(skip: int = 0) -> bytes:
    return susp(b"SP", bytes([0xBE, 0xEF, skip]))


def nm(name: bytes, cont: bool = False) -> bytes:
    return susp(b"NM", bytes([1 if cont else 0]) + name)


def px(mode: int) -> bytes:
    return susp(b"PX", both32(mode) + both32(1) + both32(0) + both32(0))


def tf(t: int, creation: bool = False) -> bytes:
    return susp(b"TF", bytes([2 | (1 if creation else 0)]) + (date7(t - 5) if creation else b"") + date7(t))


def sl(components: list[tuple[int, bytes]], cont: bool = False) -> bytes:
    return susp(b"SL", bytes([1 if cont else 0]) + b"".join(bytes([f, len(c)]) + c for f, c in components))


def ce(lba: int, off: int, length: int) -> bytes:
    return susp(b"CE", both32(lba) + both32(off) + both32(length))


class Image:
    def __init__(self) -> None:
        self.sectors: dict[int, bytes] = {}
        self.pvd_root = b""
        self.svd_root: bytes | None = None
        self.next_free = 24

    def alloc(self, nbytes: int) -> int:
        lba = self.next_free
        self.next_free += max(1, -(-nbytes // SECTOR))
        return lba

    def put(self, lba: int, data: bytes) -> None:
        for i in range(0, len(data), SECTOR):
            self.sectors[lba + i // SECTOR] = data[i:i + SECTOR].ljust(SECTOR, b"\0")

    def place(self, data: bytes) -> int:
        lba = self.alloc(len(data))
        self.put(lba, data)
        return lba

    def build(self, pvd_root: bytes, svd_root: bytes | None = None, total: int | None = None, bs: int = 2048) -> bytes:
        def vd(kind: int, root: bytes, escapes: bytes = b"") -> bytes:
            v = bytearray(SECTOR)
            v[0], v[1:6], v[6] = kind, b"CD001", 1
            v[88:88 + len(escapes)] = escapes
            v[120:124] = both16(1)
            v[124:128] = both16(1)
            v[128:132] = both16(bs)
            v[156:156 + len(root)] = root
            return bytes(v)

        n = max(self.sectors, default=0) + 1 if total is None else total
        out = bytearray(n * SECTOR)
        for lba, d in self.sectors.items():
            out[lba * SECTOR:(lba + 1) * SECTOR] = d
        vds = [vd(1, pvd_root)] + ([vd(2, svd_root, b"%/E")] if svd_root else []) + [bytes([255]) + b"CD001" + bytes([1]) + bytes(SECTOR - 7)]
        for i, v in enumerate(vds):
            out[(16 + i) * SECTOR:(17 + i) * SECTOR] = v
        return bytes(out)


def dot_records(lba: int, size: int, parent_lba: int | None = None, su: bytes = b"") -> list[bytes]:
    return [rec(b"\0", lba, size, 2, su), rec(b"\1", parent_lba if parent_lba is not None else lba, size, 2)]
