"""Hand-made ISO 9660 images for tests/test_c_arc_iso.py: Rock Ridge entries and their continuation areas, several extents, relocated folders, loops, Joliet, damage."""

from iso_support import Image, SECTOR, T0, both32, ce, dir_extent, dot_records, nm, px, rec, sl, sp, tf, susp
from test_c_arc_tar import lines, want_line

SYM, DIR, SPECIAL, TRUNC = 2, 1, 32, 64
FILE_MODE = 0o100644


def root_of(img: Image, records: list[bytes], su_dot: bytes = b"", lba: int | None = None) -> tuple[bytes, int]:
    """Writes the root folder (its own "." record carries su_dot) and returns the root record for the descriptor and its lba."""
    lba = img.alloc(SECTOR) if lba is None else lba
    data = dir_extent(dot_records(lba, SECTOR, su=su_dot) + records)
    img.put(lba, data)
    return rec(b"\0", lba, len(data), 2), lba


def rr_basic() -> tuple[bytes, list[str]]:
    img = Image()
    root_lba = img.alloc(SECTOR)                                                                           # the root first: a cut image keeps it
    a = img.place(b"AAAA")
    b = img.place(b"B" * 3000)
    sub = img.alloc(SECTOR)
    img.put(sub, dir_extent(dot_records(sub, SECTOR) + [rec(b"INNER.TXT;1", a, 4, 0, nm(b"inner.txt") + px(0o100755))]))
    longname = b"L" * 200
    ce_lba = img.place(nm(longname[:100], cont=True) + nm(longname[100:]))
    recs = [rec(b"ALPHA.TXT;1", a, 4, 0, nm(b"Alpha.txt") + px(0o100644) + tf(T0 + 99)),
            rec(b"BETA.BIN;1", b, 3000, 0, nm(b"be", cont=True) + nm(b"ta.bin")),                                      # a name in two NM entries: the first continues
            rec(b"SUB", sub, SECTOR, 2, nm(b"sub") + px(0o040750)),
            rec(b"LONG", a, 4, 0, ce(ce_lba, 0, 210)),
            rec(b"LNK", 0, 0, 0, nm(b"link") + px(0o120777) + sl([(4, b""), (0, b"dir"), (0, b"file")])),
            rec(b"LNK2", 0, 0, 0, nm(b"abs") + px(0o120777) + sl([(8, b""), (0, b"etc"), (4, b""), (0, b"hosts")])),
            rec(b"LNK3", 0, 0, 0, nm(b"split") + px(0o120777) + sl([(1, b"part")], cont=True) + sl([(0, b"two")])),
            rec(b"DEV", 0, 0, 0, nm(b"node") + px(0o020644)),
            rec(b"EMPTY", 0xFFFFFF, 0, 0, nm(b"empty"))]                                                       # an empty file's extent may be anything
    root, _ = root_of(img, recs, sp(), root_lba)
    return img.build(root), lines([
        want_line(b"Alpha.txt", 0, 4, a * SECTOR, T0 + 99, 0o644), want_line(b"beta.bin", 0, 3000, b * SECTOR, T0, 0),
        want_line(b"sub/", 0, 0, 0, T0, 0o750), want_line(b"sub/inner.txt", 0, 4, a * SECTOR, T0, 0o755),
        want_line(longname, 0, 4, a * SECTOR, T0, 0), want_line(b"link", SYM, 0, 0, T0, 0o777, link=b"../dir/file"),
        want_line(b"abs", SYM, 0, 0, T0, 0o777, link=b"/etc/../hosts"), want_line(b"split", SYM, 0, 0, T0, 0o777, link=b"parttwo"),
        want_line(b"node", SPECIAL, 0, 0, T0, 0o644), want_line(b"empty", 0, 0, 0, T0, 0)])


def rr_special() -> dict[str, tuple[bytes, str]]:
    """{case: (image, what it must give)} - checked by hand in the test: multi-extent, relocation, loops, a skip count, Joliet, a damaged image."""
    out: dict[str, tuple[bytes, str]] = {}
    img = Image()
    p1, p2, p3 = img.place(b"1" * SECTOR), img.place(b"2" * SECTOR), img.place(b"3" * 700)           # three contiguous extents: one file of 4796 bytes
    q1, gap, q2 = img.place(b"x" * SECTOR), img.place(b"gap" * 10), img.place(b"y" * 100)           # two that are not
    recs = [rec(b"BIG", p1, SECTOR, 0x80, nm(b"big")), rec(b"BIG", p2, SECTOR, 0x80, nm(b"big")), rec(b"BIG", p3, 700, 0, nm(b"big")),
            rec(b"BROKEN", q1, SECTOR, 0x80, nm(b"broken")), rec(b"BROKEN", q2, 100, 0, nm(b"broken")), rec(b"AFTER", p3, 700, 0, nm(b"after")),
            rec(b"INTER", p3, 100, 0, nm(b"inter"), unit=2, gap=1)]
    root, _ = root_of(img, recs, sp())
    out["multi"] = (img.build(root), "n=2 unsupported=2")
    img = Image()
    deep = img.alloc(SECTOR)
    moved = img.alloc(SECTOR)
    f = img.place(b"in the deep")
    img.put(deep, dir_extent(dot_records(deep, SECTOR) + [rec(b"LEAF", f, 11, 0, nm(b"leaf"))]))
    img.put(moved, dir_extent(dot_records(moved, SECTOR) + [rec(b"DEEP", deep, SECTOR, 2, nm(b"deep") + susp(b"RE", b""))]))
    recs = [rec(b"SHALLOW", 0, 0, 0, nm(b"shallow") + susp(b"CL", both32(deep))),             # the placeholder of a relocated folder
            rec(b"RR_MOVED", moved, SECTOR, 2, nm(b".rr_moved"))]
    root, _ = root_of(img, recs, sp())
    out["relocated"] = (img.build(root), "shallow/ shallow/leaf .rr_moved/")
    img = Image()
    root_lba, a = img.alloc(SECTOR), img.alloc(SECTOR)
    img.put(a, dir_extent(dot_records(a, SECTOR) + [rec(b"B", a, SECTOR, 2, nm(b"b")), rec(b"C", a, SECTOR, 2, nm(b"c"))]))                          # a folder with two names for itself
    recs = [rec(b"A", a, SECTOR, 2, nm(b"a")), rec(b"LOOP", root_lba, SECTOR, 2, nm(b"loop")), rec(b"A2", a, SECTOR, 2, nm(b"a2"))]
    root, _ = root_of(img, recs, sp(), root_lba)
    out["loops"] = (img.build(root), "a/ a/b/ a/c/ loop/ a2/")
    return out
