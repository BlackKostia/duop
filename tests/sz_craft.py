"""Hand-made .7z archives for tests/test_c_arc_7z.py: one Copy folder (or none) and a plain header holding exactly the properties a case needs -
anti items, empty files and folders, names with surrogates, missing CRCs, Unix attributes, ignored properties. The images of 7-Zip itself come
from 7-Zip."""

import zlib

SIG = b"7z\xbc\xaf\x27\x1c\x00\x04"
FT_UNIX = 11644473600


def num(v: int) -> bytes:
    """the variable-length number: n leading one bits in the first byte, n little-endian bytes, the high part in the first byte's low bits"""
    for n in range(8):
        if v < 1 << (8 * n + 7 - n):
            first = (0xFF00 >> n) & 0xFF
            return bytes([first | (v >> (8 * n))]) + (v & ((1 << 8 * n) - 1)).to_bytes(n, "little")
    return b"\xff" + v.to_bytes(8, "little")


def bits(v: list[bool]) -> bytes:
    out = bytearray((len(v) + 7) // 8)
    for i, b in enumerate(v):
        if b:
            out[i // 8] |= 0x80 >> (i % 8)
    return bytes(out)


def prop(pid: int, data: bytes) -> bytes:
    return num(pid) + num(len(data)) + data


def utf16(name: str) -> bytes:
    return name.encode("utf-16-le", "surrogatepass") + b"\0\0"


def ft(t: int) -> int:
    return (t + FT_UNIX) * 10_000_000


def files_info(files: list[dict], extra: bytes = b"") -> bytes:
    """files: name, data (bytes) | kind "dir" / "empty" / "anti", optional attrib, mtime"""
    empty_stream = [f.get("kind") in ("dir", "empty", "anti") for f in files]
    empties = [f for f in files if f.get("kind") in ("dir", "empty", "anti")]
    out = num(len(files))
    if any(empty_stream):
        out += prop(0x0E, bits(empty_stream))
        out += prop(0x0F, bits([f["kind"] in ("empty", "anti") for f in empties]))
        if any(f["kind"] == "anti" for f in empties):
            out += prop(0x10, bits([f["kind"] == "anti" for f in empties]))
    out += prop(0x11, b"\0" + b"".join(f.get("raw_name") or utf16(f["name"]) for f in files))
    if any("mtime" in f for f in files):
        out += prop(0x14, b"\0" + bits(["mtime" in f for f in files]) + b"\0" + b"".join(ft(f["mtime"]).to_bytes(8, "little") for f in files if "mtime" in f))
    if any("attrib" in f for f in files):
        out += prop(0x15, b"\0" + bits(["attrib" in f for f in files]) + b"\0" + b"".join(f["attrib"].to_bytes(4, "little") for f in files if "attrib" in f))
    return out + extra + b"\0"


def archive(files: list[dict], crc: str = "all", folder_crc: bool = False, header_extra: bytes = b"", files_extra: bytes = b"") -> bytes:
    """crc: "all" | "some" (every other substream CRC missing) | "none"; folder_crc: the folder's own CRC (and with one substream no list)"""
    data = [f["data"] for f in files if "data" in f]
    pack = b"".join(data)
    h = b"\x01" + header_extra
    if data:
        h += b"\x04" + b"\x06" + num(0) + num(1) + b"\x09" + num(len(pack)) + b"\x00"
        h += b"\x07\x0b" + num(1) + b"\x00" + num(1) + b"\x01\x00" + b"\x0c" + num(len(pack))
        if folder_crc:
            h += b"\x0a\x01" + zlib.crc32(pack).to_bytes(4, "little")
        h += b"\x00\x08" + b"\x0d" + num(len(data))
        if len(data) > 1:
            h += b"\x09" + b"".join(num(len(d)) for d in data[:-1])
        if not (folder_crc and len(data) == 1) and crc != "none":
            defined = [crc == "all" or i % 2 == 0 for i in range(len(data))]
            h += b"\x0a" + (b"\x01" if all(defined) else b"\x00" + bits(defined)) + b"".join(zlib.crc32(d).to_bytes(4, "little") for d, x in zip(data, defined) if x)
        h += b"\x00\x00"
    h += b"\x05" + files_info(files, files_extra) + b"\x00"
    return wrap(pack, h)


def wrap(pack: bytes, header: bytes) -> bytes:
    start = len(pack).to_bytes(8, "little") + len(header).to_bytes(8, "little") + zlib.crc32(header).to_bytes(4, "little")
    return SIG + zlib.crc32(start).to_bytes(4, "little") + start + pack + header


def empty_archive() -> bytes:
    start = bytes(20)
    return SIG + zlib.crc32(start).to_bytes(4, "little") + start


def mixed() -> bytes:
    """two folders: a PPMd one (never decoded) before a Copy one - the second folder's data must start at 0 of the decoded data"""
    a, b = b"PPMD", b"copy data"
    h = b"\x01\x04" + b"\x06" + num(0) + num(2) + b"\x09" + num(len(a)) + num(len(b)) + b"\x00"
    h += b"\x07\x0b" + num(2) + b"\x00" + num(1) + b"\x23\x03\x04\x01" + num(5) + bytes([6, 0, 0, 16, 0]) + num(1) + b"\x01\x00"
    h += b"\x0c" + num(len(a)) + num(len(b)) + b"\x00"
    h += b"\x08\x0a\x01" + zlib.crc32(a).to_bytes(4, "little") + zlib.crc32(b).to_bytes(4, "little") + b"\x00\x00"
    h += b"\x05" + files_info([dict(name="ppmd.txt", data=a), dict(name="copy.txt", data=b)]) + b"\x00"
    return wrap(a + b, h)
