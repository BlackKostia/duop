"""Mutation check of LZMA1 (LA8 of tests/test_c_lzma_alone.py): each mutant changes one line of lzma_alone.c / lzma_dec.c, and some file of the corpus - liblzma's
with end markers, known sizes with and without a marker, zip method 14, damaged and refused ones - must give a different result."""

import random
import subprocess
from pathlib import Path

import c_harness as H
from lzma_support import ROOT, SRCS, alone, build, header, lit_file, literals, with_size, zip_lzma_members
from test_c_inflate_stream import base_records, record, same_records
from xz_support import mutations

MUT_FILES = ["src/fs/lzma_alone.c", "src/fs/lzma_dec.c"]
# Not listed: lzma_alone_plausible (detection by contents: tests/test_c_arc_lzma.py), and, being behaviourally equal, the ring size for small data (only the memory differs), the zero-initialisation of the Lzma struct (every field the decoder reads is set before use), the 4 KiB floor of the ring
# (a smaller ring only changes how often it is flushed) and `lzma_rc_init`'s own length check.
MUTANTS: list[tuple[str, str, str]] = [
    ("props range", "if (props > (4 * 5 + 4) * 9 + 8) return -EINVAL;", ""),
    ("dictionary limit", "if (dict > g_xz_dict_max) return -EOPNOTSUPP;", ""),
    ("lc + lp", "rc = -EOPNOTSUPP;\n    if (lzma_set_props(z, props)) {", "rc = -EOPNOTSUPP;\n    if (true) { lzma_set_props(z, props);"),
    ("end marker allowed", "z->allow_end = true;", ""),
    ("known size loop", "while (!known || left) {", "while (!known) {"),
    ("known size step", "step = known && left < room ? (size_t)left : room", "step = room"),
    ("size left", "if (known) left -= z->pos - before;", ""),
    ("marker before the size", "if (r == 1) return (known && left) || !lzma_rc_finished(z) ? -EINVAL : 0;", "if (r == 1) return !lzma_rc_finished(z) ? -EINVAL : 0;"),
    ("marker then input left", "if (r == 1) return (known && left) || !lzma_rc_finished(z) ? -EINVAL : 0;", "if (r == 1) return known && left ? -EINVAL : 0;"),
    ("pending match", "if (z->pending) return -EINVAL;", ""),
    ("finished without marker", "if (lzma_rc_finished(z)) return 0;\n    return lzma_end_marker", "return lzma_end_marker"),
    ("marker after the size", "return lzma_end_marker(z) || !lzma_rc_finished(z) ? -EINVAL : 0;", "return -EINVAL;"),
    ("marker then trailing", "return lzma_end_marker(z) || !lzma_rc_finished(z) ? -EINVAL : 0;", "return lzma_end_marker(z) ? -EINVAL : 0;"),
    ("consumed", "if (!rc) res->consumed = hdr + n;", "if (!rc) res->consumed = n;"),
    ("alone header", "if (src_len < 13) {", "if (src_len < 12) {"),
    ("alone size", "load_le64(p + 5), p + 13", "load_le64(p + 5) | 1, p + 13"),
    ("zip props size", "load_le16(p + 2) != 5", "load_le16(p + 2) != 4"),
    ("zip header", "if (src_len < 9 ||", "if (src_len < 8 ||"),
    ("zip dictionary", "p[4], load_le32(p + 5), usize, p + 9", "p[4], load_le32(p + 4), usize, p + 9"),
    ("marker symbol", "if (!bit(z, &z->is_match[z->state][pos_state]) || bit(z, &z->is_rep[z->state])) return -EINVAL;", "if (!bit(z, &z->is_match[z->state][pos_state])) return -EINVAL;"),
    ("marker distance", "if (decode_dist(z, len) != END_MARK) return -EINVAL;", ""),
    ("marker flag", "return z->allow_end && !z->bad ? 1 : -EINVAL;", "return -EINVAL;"),
]


def corpus() -> list[bytes]:
    rnd = random.Random(0x1A)
    plain = [b"", b"x", b"lzma " * 400, rnd.randbytes(3000), bytes(70000), rnd.randbytes(500) + rnd.randbytes(40) * 100]
    out = []
    for p in plain:
        s = alone(p)
        out += [s, with_size(s, len(p)), lit_file(p), lit_file(p, 0, 4, 0), lit_file(p, 4, 0, 4), lit_file(p, known=False)]
        out += [with_size(s, len(p) + 3), with_size(s, max(0, len(p) - 1)), s + b"x", s[:-1], s[:13], s[:12], s[:4]]
    out += [header(225, 1 << 16, 3) + literals(b"abc"), header(8, 1 << 16, 3) + literals(b"abc"), header(0x5D, 1 << 30, 3) + literals(b"abc")]
    out += [m for s in out[:6] for m in mutations(rnd, s, 25)]
    return out


def test_mutants(work: Path, smp) -> None:
    files = corpus()
    recs = [record(f) for f in files]
    members = zip_lzma_members({"t": b"zip lzma " * 100, "r": random.Random(3).randbytes(2000), "e": b""})
    recs += [record(raw, flags=1, max_out=len(plain)) for _, plain, raw in members] + [record(members[0][2], flags=1, max_out=len(members[0][1]) + 1), record(members[0][2][:-1], flags=1, max_out=len(members[0][1])), record(members[0][2][:8], flags=1, max_out=1), record(members[0][2][:9], flags=1, max_out=1)]
    recs += [record(files[0], max_out=10), record(files[2], max_out=len(b"lzma " * 400) - 1)]
    base, limit = base_records(build(work / "mbase"), recs)
    memo = H.KillMemo(__file__)
    texts = {f: (ROOT / f).read_text() for f in MUT_FILES}
    for name, old, new in MUTANTS:
        assert any(old in t for t in texts.values()) and old != new, f"mutation anchor vanished: {name}"
    survivors: list[str] = []

    def job(i: int, name: str, old: str, new: str):
        def go() -> None:
            md = work / f"m{i}"
            md.mkdir()
            patched = False
            for f, t in texts.items():
                if not patched and old in t:
                    t, patched = t.replace(old, new, 1), True
                (md / Path(f).name).write_text(t)
            srcs = [str(md / Path(s).name) if s in MUT_FILES else s for s in SRCS]
            try:
                same = same_records(build(md / "b", srcs=srcs), recs, base, limit=limit, memo=memo, name=name)
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError):
                same = False
            if same:
                survivors.append(name)
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {sorted(survivors)}"
    print(f"[PASS] LA8. {len(MUTANTS)}/{len(MUTANTS)} mutants of LZMA1 are noticed")
