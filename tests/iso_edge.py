"""Edge-case ISO 9660 images for tests/test_c_arc_iso.py (IS9): each pins one rule of the reader - record dates, Joliet UCS-2 (surrogates, odd lengths), Rock Ridge entries
(NM flags, SL components, TF forms, ST, entry lengths, CE chains, names and targets over ISO_NAME_MAX), the SP signature and skip, sector padding, a record across a sector, a cut
folder, a big relocated folder, descriptor order, many folders and the path bound. cases() -> {name: (image, expectation)}; check() compares a parse block with an expectation."""

from iso_support import Image, SECTOR, T0, both32, ce, date7, dir_extent, dot_records, nm, px, rec, sl, sp, susp, tf

JAN = 1705320000                                                                         # 2024-01-15 12:00:00 UTC: a month before March (the leap-year shift)
S = SECTOR


def put_dir(img: Image, records: list[bytes], su_dot: bytes = b"", lba: int | None = None) -> tuple[int, int]:
    """A folder of any size (its "." record carries su_dot): (lba, size)."""
    size = len(dir_extent(dot_records(0, 0, su=su_dot) + records))
    lba = img.alloc(size) if lba is None else lba
    img.put(lba, dir_extent(dot_records(lba, size, su=su_dot) + records))
    return lba, size


def root(d: tuple[int, int]) -> bytes:
    return rec(b"\0", d[0], d[1], 2)


def jname(s: str) -> bytes:
    return s.encode("utf-16-be")


def dates() -> tuple[bytes, dict]:
    img = Image()
    a = img.place(b"date")

    def dated(ident: bytes, d7: list[int]) -> bytes:
        r = bytearray(rec(ident, a, 4))
        r[18:25] = bytes(d7)
        return bytes(r)

    recs = [dated(b"M0;1", [123, 0, 10, 12, 0, 0, 0]), dated(b"D32;1", [123, 5, 32, 0, 0, 0, 0]), dated(b"H24;1", [123, 5, 10, 24, 0, 0, 0]),
            dated(b"S61;1", [123, 5, 10, 10, 10, 61, 0]), rec(b"JAN;1", a, 4, t=JAN)]
    return img.build(root(put_dir(img, recs))), {"head": ["rc=0", "dmg=0"], "has": {"M0": {"mtime": 0}, "D32": {"mtime": 0}, "H24": {"mtime": 0}, "S61": {"mtime": 0},
                                                                                     "JAN": {"mtime": JAN}}}


def joliet() -> tuple[bytes, dict]:
    img = Image()
    a = img.place(b"j")
    plain = put_dir(img, [rec(b"PLAIN.TXT;1", a, 1)])
    recs = [rec(b"\0C\0", a, 1, su=b"Z\0"),                                              # an odd length is no name (the byte behind it would complete one)
            rec(jname("\U0001F600.txt;1"), a, 1), rec(b"\xd8\x3d" + jname("A;1"), a, 1), rec(b"\xdc\x00" + jname("B;1"), a, 1)]
    return img.build(root(plain), root(put_dir(img, recs))), {"head": ["rc=0", "skip=1"], "has": {"\U0001F600.txt": {}, "�A": {}, "�B": {}}, "not": ["PLAIN.TXT"],
                                                                "count": 3}


def rr_entries() -> tuple[bytes, dict]:
    img = Image()
    a = img.place(b"rr data")
    sub = put_dir(img, [])
    ce2 = img.place(nm(b"two"))
    area1 = nm(b"chain_", cont=True) + ce(ce2, 0, len(nm(b"two")))
    ce1 = img.place(area1)
    long_nm = b"".join(nm(bytes([0x61 + i]) * 220, cont=i < 4) for i in range(5))                       # 1100 bytes: over ISO_NAME_MAX
    ce3 = img.place(long_nm)
    long_sl = b"".join(sl([(0, bytes([0x61 + i]) * 220)]) for i in range(5))
    ce4 = img.place(long_sl)
    bad_len = bytearray(susp(b"NM", b"\0ok"))
    bad_len[2] = 40                                                                       # longer than the area
    sl_bound = susp(b"SL", bytes([0, 0, 1]) + b"a" + bytes([0, 50]))                      # the second component claims 50 bytes the entry does not have
    recs = [rec(b"CUR", a, 7, 0, susp(b"NM", bytes([2]) + b"zzz")),                         # NM of "." is no name
            rec(b"DOT", 0, 0, 0, nm(b"dotlink") + px(0o120777) + sl([(2, b""), (0, b"x")])),
            rec(b"BND", 0, 0, 0, nm(b"bound") + px(0o120777) + sl_bound + susp(b"ZZ", b"q" * 56)),
            rec(b"TFA", a, 7, 0, nm(b"tf_access") + susp(b"TF", bytes([4]) + date7(T0 + 500))),          # no modification time in it
            rec(b"TFL", a, 7, 0, nm(b"tf_long") + susp(b"TF", bytes([0x82]) + b"2020010112000000\0")),   # the 17-byte form is not read
            rec(b"TFC", a, 7, 0, nm(b"tf_create") + tf(T0 + 1000, creation=True)),
            rec(b"TFS", a, 7, 0, nm(b"tf_short") + susp(b"TF", bytes([2, 123, 5, 10])) + px(0o100644)),  # a date cut short
            rec(b"LEN", a, 7, 0, bytes(bad_len)),
            rec(b"STP", a, 7, 0, susp(b"ST", b"") + nm(b"after_st")),
            rec(b"FTD", sub[0], sub[1], 2, nm(b"ftime") + px(0o040755) + tf(T0 + 7777)),
            rec(b"CE2", a, 7, 0, ce(ce1, 0, len(area1))),                                                # two continuation hops
            rec(b"LNM", a, 7, 0, ce(ce3, 0, len(long_nm))),
            rec(b"LSL", 0, 0, 0, nm(b"longlink") + px(0o120777) + ce(ce4, 0, len(long_sl)))]
    want = {"head": ["rc=0", "dmg=0", "skip=2"], "not": ["zzz", "after_st", "LNM", "LSL", "longlink"],
            "has": {"CUR": {}, "dotlink": {"link": "./x"}, "bound": {"link": "a"}, "tf_access": {"mtime": T0}, "tf_long": {"mtime": T0}, "tf_create": {"mtime": T0 + 1000},
                    "tf_short": {"mtime": T0}, "LEN": {}, "STP": {}, "ftime/": {"mtime": T0 + 7777, "mode": 0o755}, "chain_two": {}}}
    return img.build(root(put_dir(img, recs, sp()))), want


def sp_cases() -> dict[str, tuple[bytes, dict]]:
    out = {}
    img = Image()
    a = img.place(b"x")
    d = put_dir(img, [rec(b"PLN", a, 1, 0, nm(b"rr_name"))], su_dot=susp(b"SP", bytes([0xBE, 0xEF, 0]), ver=2))     # SP of another version: no Rock Ridge
    out["sp_version"] = (img.build(root(d)), {"head": ["rc=0"], "has": {"PLN": {}}, "not": ["rr_name"]})
    img = Image()
    a = img.place(b"x")
    d = put_dir(img, [rec(b"SKP", a, 1, 0, b"\xaa" * 4 + nm(b"skipped_ok"))], su_dot=sp(4))                         # 4 bytes before every entry list
    out["sp_skip"] = (img.build(root(d)), {"head": ["rc=0"], "has": {"skipped_ok": {}}, "not": ["SKP"]})
    return out


def layout_cases() -> dict[str, tuple[bytes, dict]]:
    out = {}
    img = Image()
    a = img.place(b"p")
    lba = img.alloc(2 * S)
    s1 = b"".join(dot_records(lba, 2 * S)) + rec(b"A1;1", a, 1) + b"\0" + rec(b"GHOST;1", a, 1)                    # behind a zero byte the sector is padding
    img.put(lba, s1.ljust(S, b"\0") + rec(b"REAL;1", a, 1).ljust(S, b"\0"))
    out["padding"] = (img.build(rec(b"\0", lba, 2 * S, 2)), {"head": ["rc=0", "dmg=0"], "has": {"A1": {}, "REAL": {}}, "not": ["GHOST"]})
    img = Image()
    a = img.place(b"c")
    lba = img.alloc(2 * S)
    recs, i = b"".join(dot_records(lba, 2 * S)), 0
    while len(recs) < S - 20:
        rem = S - 20 - len(recs)
        want = rem if rem <= 246 else 246 if rem - 246 >= 40 else rem - 40
        r = rec(b"F%d" % i, a, 1)
        recs += rec(b"F%d" % i, a, 1, su=bytes(want - len(r)))
        i += 1
    recs += rec(b"CROSS", a, 1, su=bytes(2)) + rec(b"AFTER", a, 1)                                                   # CROSS begins 20 bytes before the sector ends
    img.put(lba, recs.ljust(2 * S, b"\0"))
    out["crossing"] = (img.build(rec(b"\0", lba, 2 * S, 2)), {"head": ["rc=0", "dmg=1"], "has": {"F0": {}, f"F{i - 1}": {}}, "not": ["CROSS", "AFTER"]})
    img = Image()
    a = img.place(b"k")
    root_lba = img.alloc(S)
    sub = put_dir(img, [rec(b"E%03d;1" % i, a, 1) for i in range(90)])                                               # two sectors, the last of the image
    put_dir(img, [rec(b"SUB", sub[0], sub[1], 2)], lba=root_lba)
    out["cut_folder"] = (img.build(root((root_lba, S)))[:sub[0] * S + S + 1000], {"head": ["rc=0", "dmg=1"], "has": {"SUB/E000": {}, "SUB/E070": {}}, "not": ["SUB/E089"]})
    return out


def relocated_big() -> tuple[bytes, dict]:
    img = Image()
    a = img.place(b"r")
    root_lba = img.alloc(S)
    deep = put_dir(img, [rec(b"L%02d" % i, a, 1, 0, nm(b"leaf%02d" % i)) for i in range(60)])                     # two sectors: the size comes from its own "." record
    moved = put_dir(img, [rec(b"DEEP", deep[0], deep[1], 2, nm(b"deep") + susp(b"RE", b""))])
    recs = [rec(b"SHALLOW", 0, 0, 0, nm(b"shallow") + susp(b"CL", both32(deep[0]))), rec(b"BAD", 0, 0, 0, nm(b"bad") + susp(b"CL", both32(10**6))),
            rec(b"RR_MOVED", moved[0], moved[1], 2, nm(b".rr_moved"))]
    put_dir(img, recs, sp(), root_lba)
    return img.build(root((root_lba, S))), {"head": ["rc=0", "dmg=1"], "has": {"shallow/leaf00": {}, "shallow/leaf59": {}}, "not": ["bad", "bad/"]}


def descriptor_cases() -> dict[str, tuple[bytes, dict]]:
    out = {}
    img = Image()
    a = img.place(b"1")
    r1, r2 = put_dir(img, [rec(b"FIRST", a, 1)]), put_dir(img, [rec(b"SECOND", a, 1)])
    b = bytearray(img.build(root(r1)))
    pvd2 = bytearray(b[16 * S:17 * S])
    pvd2[156:156 + 34] = root(r2)
    b[17 * S:18 * S], b[18 * S:19 * S] = pvd2, b[17 * S:18 * S]                                                     # a second primary descriptor: the first one counts
    out["two_pvd"] = (bytes(b), {"head": ["rc=0"], "has": {"FIRST": {}}, "not": ["SECOND"]})
    img = Image()
    a = img.place(b"t")
    b = bytearray(img.build(root(put_dir(img, [rec(b"PLAIN", a, 1)])), root(put_dir(img, [rec(jname("jname;1"), a, 1)]))))
    b[17 * S:18 * S], b[18 * S:19 * S] = b[18 * S:19 * S], b[17 * S:18 * S]                                         # Joliet behind the terminator is not read
    out["after_terminator"] = (bytes(b), {"head": ["rc=0"], "has": {"PLAIN": {}}, "not": ["jname"]})
    img = Image()
    a = img.place(b"b")
    b = bytearray(img.build(root(put_dir(img, [rec(b"FILE", a, 1)]))))
    b[16 * S:19 * S] = bytes([0]) + b"CD001\1" + bytes(S - 7) + b[16 * S:18 * S]                                    # a boot record first: parsed, not "plausible"
    out["boot_first"] = (bytes(b), {"head": ["rc=0", "pl=0"], "has": {"FILE": {}}})
    return out


def many_folders() -> tuple[bytes, dict]:
    img = Image()
    d = put_dir(img, [rec(b"D%04d" % i, 100 + i, 0, 2) for i in range(1100)])                                       # more folders than the first size of the set of extents
    return img.build(root(d), total=1300), {"head": ["rc=0", "dmg=0", "n=1100"], "has": {"D0000/": {}, "D1099/": {}}}


def long_path() -> tuple[bytes, dict]:
    img = Image()
    a = img.place(b"L")

    def long_nm(name: bytes) -> bytes:                                                                                 # NM pieces of 200 bytes in a continuation area
        area = b"".join(nm(name[i:i + 200], cont=i + 200 < len(name)) for i in range(0, len(name), 200))
        return ce(img.place(area), 0, len(area))

    root_lba = img.alloc(S)
    cur = put_dir(img, [rec(b"X", a, 1, 0, long_nm(b"x" * 889)), rec(b"Y", a, 1, 0, long_nm(b"y" * 890))])
    for ch in b"DCB":
        cur = put_dir(img, [rec(bytes([ch]), cur[0], cur[1], 2, long_nm(bytes([ch]) * 800))])
    put_dir(img, [rec(b"A", cur[0], cur[1], 2, long_nm(b"A" * 800))], sp(), root_lba)
    base = "".join(c * 800 + "/" for c in "ABCD")                                                                    # 3204 bytes: a name of 889 fills PATH_MAX with the NUL and a spare '/'
    return img.build(root((root_lba, S))), {"head": ["rc=0", "skip=1"], "has": {base + "x" * 889: {}}, "not": [base + "y" * 890]}


def cases() -> dict[str, tuple[bytes, dict]]:
    out = {"dates": dates(), "joliet": joliet(), "rr_entries": rr_entries(), "relocated_big": relocated_big(), "many_folders": many_folders(), "long_path": long_path()}
    out.update(sp_cases())
    out.update(layout_cases())
    out.update(descriptor_cases())
    return out


def check(name: str, blk: list[str], want: dict, ent: dict) -> None:
    for h in want.get("head", []):
        assert f" {h} " in blk[0] + " ", (name, h, blk[0])
    for n, props in want.get("has", {}).items():
        assert n in ent, (name, n[:40], sorted(k[:40] for k in ent)[:8])
        for p, v in props.items():
            got = ent[n + "->"][0] if p == "link" else ent[n][{"flags": 0, "size": 1, "mtime": 3, "mode": 4}[p]]
            assert got == v, (name, n[:40], p, got, v)
    for n in want.get("not", []):
        assert n not in ent and n + "/" not in ent, (name, n[:40])
    if "count" in want:
        assert len([k for k in ent if not k.endswith("->")]) == want["count"], (name, sorted(ent))
