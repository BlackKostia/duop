"""Hand-made rpm packages for tests/test_c_arc_rpm.py: lead, signature header (padded to 8), header, payload - the structure of rpm, the tags only as filler."""

import struct

from cpio_support import TRAILERS, newc

LEAD_MAGIC = bytes.fromhex("edabeedb")


def lead(major: int = 3, kind: int = 0, sigtype: int = 5, name: bytes = b"demo-1.0-1") -> bytes:
    return LEAD_MAGIC + bytes([major, 0]) + struct.pack(">HH", kind, 1) + name.ljust(66, b"\0") + struct.pack(">HH", 1, sigtype) + bytes(16)


def header(tags: dict[int, bytes] | None = None, entries: int | None = None, data_size: int | None = None) -> bytes:
    """A header structure: magic, index of (tag, type 6 = string, offset, count) entries over a data store of NUL-terminated strings."""
    tags = tags if tags is not None else {1000: b"demo", 1001: b"1.0", 1125: b"gzip"}
    store, index = b"", b""
    for tag, val in tags.items():
        index += struct.pack(">IIII", tag, 6, len(store), 1)
        store += val + b"\0"
    return bytes.fromhex("8eade801") + bytes(4) + struct.pack(">II", len(tags) if entries is None else entries, len(store) if data_size is None else data_size) + index + store


def rpm(payload: bytes, sig_tags: dict[int, bytes] | None = None, hdr_tags: dict[int, bytes] | None = None, **lead_kw) -> bytes:
    sig = header(sig_tags if sig_tags is not None else {62: b"x" * 7})
    out = lead(**lead_kw) + sig
    out += bytes(-len(out) % 8)
    return out + header(hdr_tags) + payload


def payload_cpio(files: dict[str, bytes]) -> bytes:
    out = b""
    for i, (n, b) in enumerate(files.items()):
        out += newc(n.encode(), b, ino=i + 1)
    return out + TRAILERS["newc"]
