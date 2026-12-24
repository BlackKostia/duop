#!/usr/bin/env python3
"""A connection that ends in the middle of a file (src/fs/sftp_part.c): the next copy goes on from there, and only when it is safe.

SP1 to the server and from it, cut again and again: every time further, at the end the same bytes, nothing left over; also a move, and with answers in any order
SP2 the source changed, the unfinished file changed, is shorter, gone, a link, or the note is damaged: the copy starts anew and is right
SP3 a cancel keeps nothing; two copies of one file never share the unfinished one; SP4 mutants
"""

import os
import re
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import c_harness as H  # noqa: E402
import test_sftp_write as W  # noqa: E402

N = 5_300_007
DATA = os.urandom(N)
MIB = 1 << 20


class Line(W.Place):
    def __init__(self, t: Path, exe: Path) -> None:
        super().__init__(t, exe)
        self.trace = t / "trace"
        self.env["FAKE_CUT"], self.env["FAKE_OFFSETS"] = str(t / "cut"), str(self.trace)

    def go(self, up: bool, cut: int | None = None, op: str = "COPY", host: str = "ok", **kw: object) -> tuple[int, int, int, str]:
        """one try; the line breaks at offset `cut`"""
        self.trace.unlink(missing_ok=True)
        (self.t / "cut").unlink(missing_ok=True)
        if cut is not None:
            (self.t / "cut").write_text(str(cut))
        return self.run(op, *((str(self.here), f"sftp://{host}/home/me") if up else (f"sftp://{host}/home/me", str(self.here))), "f", **kw)

    def moved(self, up: bool) -> int:
        """bytes of the file that went over the line in the direction of the copy"""
        return sum(int(m[1]) for m in re.finditer(rf"^{'w' if up else 'r'} \d+ (\d+)$", self.trace.read_text() if self.trace.exists() else "", re.M))

    def parts(self) -> list[Path]:
        return [x for d in (self.here, self.there) for x in d.glob(".duop-ovw*")]

    def notes(self) -> list[Path]:
        return list((self.t / "state/duop").glob("part-*"))

    def fresh(self, up: bool) -> tuple[Path, Path]:
        self.clean()
        for n in self.notes():
            n.unlink()
        src, dst = ((self.here, self.there) if up else (self.there, self.here))
        W.put(src / "f", DATA)
        os.utime(src / "f", (W.MT, W.MT))
        return src / "f", dst / "f"


def test_again(p: Line) -> None:
    for up in (True, False):
        for host in ("ok", "shuffle", "short"):
            src, dst = p.fresh(up)
            for cut in (1_200_000, 2_600_000, 4_900_000):
                r = p.go(up, cut, host=host)
                assert r[0] == W.EREMOTE and r[3].startswith("sftp:17:") and not dst.exists() and len(p.parts()) == len(p.notes()) == 1, (up, host, cut, r)
                assert p.parts()[0].stat().st_mode & 0o777 == 0o600
            r = p.go(up, host=host)
            assert r == (0, 0, 0, "") and dst.read_bytes() == DATA and int(dst.stat().st_mtime) == W.MT and not p.parts() and not p.notes(), (up, host, r)
            assert host == "short" or p.moved(up) < 1_500_000 + (0 if up else MIB), (up, host, p.moved(up))
        src, dst = p.fresh(up)
        assert p.go(up, 3_000_000, "MOVE")[0] == W.EREMOTE and src.exists()
        assert p.go(up, op="MOVE")[0] == 0 and dst.read_bytes() == DATA and not src.exists() and not p.parts() and not p.notes()
        src, dst = p.fresh(up)                                             # the line breaks while the copy is compared
        W.put(dst, b"old")
        assert p.go(up, 3_000_000, verify=True, answer="overwrite")[0] == W.EREMOTE and dst.read_bytes() == b"old"
        assert p.go(up, verify=True, answer="overwrite")[0] == 0 and dst.read_bytes() == DATA and not p.parts()
    W.say("[PASS] SP1. it goes on from where the line broke, as often as it takes")


def test_anew(p: Line) -> None:
    def source(src: Path, part: Path, note: Path) -> None:
        src.write_bytes(b"another" + DATA[7:])
        os.utime(src, (W.MT + 5, W.MT + 5))

    def bytes_changed(src: Path, part: Path, note: Path) -> None:
        raw = bytearray(part.read_bytes())
        raw[2_500_000] ^= 1
        part.write_bytes(raw)

    def shorter(src: Path, part: Path, note: Path) -> None:
        os.truncate(part, 1000)

    def gone(src: Path, part: Path, note: Path) -> None:
        part.unlink()

    def link(src: Path, part: Path, note: Path) -> None:
        other = part.parent / "victim"
        other.write_bytes(part.read_bytes())
        part.unlink()
        part.symlink_to("victim")

    def damaged(src: Path, part: Path, note: Path) -> None:
        raw = bytearray(note.read_bytes())
        raw[8:16] = (int.from_bytes(raw[8:16], "little") - 65536).to_bytes(8, "little")
        note.write_bytes(raw)

    def cut_note(src: Path, part: Path, note: Path) -> None:
        note.write_bytes(note.read_bytes()[:50])

    for up in (True, False):
        for harm in (source, bytes_changed, shorter, gone, link, damaged, cut_note):
            src, dst = p.fresh(up)
            assert p.go(up, 3_000_000)[0] == W.EREMOTE
            harm(src, p.parts()[0], p.notes()[0])
            r = p.go(up)
            assert r == (0, 0, 0, "") and dst.read_bytes() == src.read_bytes() and not p.notes(), (up, harm.__name__, r)
            assert p.moved(up) >= N, (up, harm.__name__, p.moved(up))
            assert harm in (damaged, cut_note) or not p.parts(), (up, harm.__name__)
            assert harm is not link or len((dst.parent / "victim").read_bytes()) < N
    W.say("[PASS] SP2. whatever is not surely the beginning of the source is thrown away")


def test_alone(p: Line) -> None:
    for up in (True, False):
        src, dst = p.fresh(up)
        assert p.go(up, answer="none", CANCEL_AT="2000000")[0] == W.CANCEL and not p.parts() and not p.notes()
        assert p.go(up, 3_000_000)[0] == W.EREMOTE
        (p.t / "cut").unlink(missing_ok=True)
        with ThreadPoolExecutor(2) as pool:
            jobs = [pool.submit(p.run, "COPY", *((str(p.here), "sftp://ok/home/me") if up else ("sftp://ok/home/me", str(p.here))), "f", answer="overwrite") for _ in range(2)]
            got = [j.result() for j in jobs]
        assert {g[0] for g in got} in ({0}, {0, W.EEXIST}) and dst.read_bytes() == DATA and not p.parts() and not p.notes(), got
    W.say("[PASS] SP3. a cancel keeps nothing, two copies at once are both whole")


MUTANTS = [
    ("sftp_part", "another source", "!os_mem_cmp_fast(&n.source, source, sizeof *source) &&", "", "anew"),
    ("sftp_part", "end not compared", "    if (good) {      ", "    if (false) {      ", "anew"),
    ("sftp_part", "damaged note", "!os_mem_cmp_fast(sum, n->sum, 65) && str_starts", "str_starts", "anew"),
    ("sftp_part", "note stays", "os_unlinkat(AT_FDCWD, path, 0) < 0 || r !=", "r !=", "again"),
    ("sftp_xfer", "not answered", "*done += WCHUNK;\n    }\n    if (!why || *done > at) *done = at;", "(void)0;\n    }\n    *done = at;", "again"),
    ("sftp_xfer", "holes", "f.reads[i].at < *at) *at = f.reads[i].at;", "false) *at = 0;", "again"),
    ("sftp_file", "kept for nothing", "    if (keep && r >= 0 && sftp_part_keep(t, &mark, done)) return SFTP_PART;\n", "    (void)keep;\n", "again"),
]


def mutant(top: Path, i: int) -> bool:
    module, name, old, new, test = MUTANTS[i]
    text = (H.ROOT / f"src/fs/{module}.c").read_text()
    assert text.count(old) == 1, f"mutation anchor vanished: {name}"
    d = top / f"m{i}"
    d.mkdir()
    (d / f"{module}.c").write_text(text.replace(old, new))
    exe = W.build("x86_64", d / "exe", **{module: d / f"{module}.c"})
    (d / "t").mkdir()
    try:
        globals()[f"test_{test}"](Line(d / "t", exe))
    except (AssertionError, LookupError, OSError, ValueError):
        return True
    return False


def test_mutants(p: Line) -> None:
    with ThreadPoolExecutor(8, "mut") as pool:
        lost = [MUTANTS[i][1] for i, ok in enumerate(pool.map(lambda i: mutant(p.t, i), range(len(MUTANTS)))) if not ok]
    assert not lost, f"mutants not noticed: {lost}"
    print(f"[PASS] SP4. {len(MUTANTS)}/{len(MUTANTS)} mutants are noticed")


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="sp_") as d:
        top = Path(d).resolve()
        exe = W.build("x86_64", top / "x86")
        for i, test in enumerate((test_again, test_anew, test_alone, test_mutants)):
            if len(sys.argv) < 2 or test.__name__ in sys.argv[1:]:
                (top / str(i)).mkdir()
                test(Line(top / str(i), exe))
    print("ALL SFTP PART TESTS PASSED.")


if __name__ == "__main__":
    main()
