"""Mutation check of the xz filters (XF8 of tests/test_c_xz_filters.py): each mutant changes one line of xz_filter.c / xz_dec.c, and some stream of the
corpus - every architecture, start offsets, chains, blocks, refused headers - must give a different result."""

import subprocess
from pathlib import Path

import c_harness as H
from test_c_inflate_stream import base_records, record, same_records
from xz_support import ROOT, SRCS, build

MUT_FILES = ["src/fs/xz_filter.c", "src/fs/xz_dec.c"]
# Not listed, being behaviourally equal: the x86 range test `(prev_mask >> 1) < 0x10` (the states it refuses and the allowed table passes need operands that
# overlap in ways no byte sequence can give: none was found in millions of dense bursts), the room check of xzf_add (a block header has room for four filters, so at most three come before LZMA2), the x86 catch-up of
# prev_pos and the x86 offset limit 5 (a mask is shifted away after four steps, so an offset of 4 or more clears it either way), the skip of the second half after an ARM-Thumb conversion (its high byte is 0xF8, never the 0xF0 a first half needs), the ARM64 range test of an ADRP (its two forms refuse the same operands), the x86 "prev_pos" start value (the first
# branch of real code is never within five bytes of the stream start in a way that differs), the unconverted tail at the end of a block when the stage
# below also holds it (both give the same bytes), and the checks of props sizes that liblzma's own encoders never write.
MUTANTS: list[tuple[str, str, str]] = [
    ("x86 mask keep", "prev_mask &= 0x77;", "prev_mask &= 0x7F;"),
    ("x86 allowed table", "allowed[(prev_mask >> 1) & 7]", "true"),
    ("x86 bit number", "uint32_t i = bit_number[(prev_mask >> 1) & 7];", "uint32_t i = 0;"),
    ("x86 xor mask", "src = dest ^ ((1u << (32 - i * 8)) - 1);", "src = dest;"),
    ("x86 sign byte", "b[p + 4] = (uint8_t)~(((dest >> 24) & 1) - 1);", "b[p + 4] = (uint8_t)(dest >> 24);"),
    ("x86 far mask", "if (ms_byte(top)) prev_mask |= 0x10;", ""),
    ("x86 distance", "dest = src - (now + (uint32_t)p + 5);", "dest = src - (now + (uint32_t)p + 4);"),
    ("x86 opcode e9", "if (b[p] != 0xE8 && b[p] != 0xE9) {", "if (b[p] != 0xE8) {"),
    ("x86 tail", "size_t limit = size - 5, p = 0;", "size_t limit = size - 6, p = 0;"),
    ("x86 short", "if (size < 5) return 0;", "if (size < 6) return 0;"),
    ("arm opcode", "if (b[i + 3] != 0xEB) continue;", "if (b[i + 3] != 0xEA) continue;"),
    ("arm distance", "- (s->pos + (uint32_t)i + 8)) >> 2;", "- (s->pos + (uint32_t)i + 4)) >> 2;"),
    ("thumb opcode", "(b[i + 1] & 0xF8) != 0xF0", "(b[i + 1] & 0xF8) != 0xF8"),
    ("thumb second half", "(b[i + 3] & 0xF8) != 0xF8", "(b[i + 3] & 0xF8) != 0xF0"),
    ("thumb distance", "- (s->pos + (uint32_t)i + 4)) >> 1;", "- (s->pos + (uint32_t)i + 2)) >> 1;"),
    ("ppc opcode", "if ((b[i] >> 2) != 0x12 || (b[i + 3] & 3) != 1) continue;", "if ((b[i] >> 2) != 0x12) continue;"),
    ("ppc distance", "uint32_t dest = src - (s->pos + (uint32_t)i);\n        b[i] = (uint8_t)(0x48", "uint32_t dest = src + (s->pos + (uint32_t)i);\n        b[i] = (uint8_t)(0x48"),
    ("ppc low bits", "b[i + 3] = (uint8_t)((b[i + 3] & 3) | (dest & 0xFF));", "b[i + 3] = (uint8_t)(dest & 0xFF);"),
    ("sparc first form", "(b[i] == 0x40 && (b[i + 1] & 0xC0) == 0x00)", "(b[i] == 0x40 && (b[i + 1] & 0xC0) == 0x40)"),
    ("sparc second form", "(b[i] == 0x7F && (b[i + 1] & 0xC0) == 0xC0)", "(b[i] == 0x7F && (b[i + 1] & 0xC0) == 0x80)"),
    ("sparc sign", "(((0u - ((dest >> 22) & 1)) << 22) & 0x3FFFFFFF)", "(((0u - ((dest >> 22) & 1)) << 22) & 0x1FFFFFFF)"),
    ("ia64 template", "4, 4, 6, 6, 0, 0, 7, 7, 4, 4, 0, 0, 4, 4, 0, 0}", "4, 4, 6, 6, 0, 0, 7, 7, 4, 4, 0, 0, 4, 0, 0, 0}"),
    ("ia64 opcode", "((norm >> 37) & 0xF) != 0x5", "((norm >> 37) & 0xF) != 0x4"),
    ("ia64 btype", "((norm >> 9) & 7) != 0", "((norm >> 9) & 3) != 0"),
    ("ia64 sign bit", "| (uint32_t)((norm >> 36) & 1) << 20;", ";"),
    ("ia64 distance", "uint32_t dest = ((src << 4) - (s->pos + (uint32_t)i)) >> 4;", "uint32_t dest = ((src << 4) - (s->pos + (uint32_t)i + 16)) >> 4;"),
    ("ia64 sign store", "norm |= (uint64_t)(dest & 0x100000) << (36 - 20);", ""),
    ("arm64 bl opcode", "if ((instr >> 26) == 0x25) {", "if ((instr >> 26) == 0x24) {"),
    ("arm64 bl distance", "(instr - (pc >> 2)) & 0x03FFFFFF", "(instr - (pc >> 3)) & 0x03FFFFFF"),
    ("arm64 adrp opcode", "(instr & 0x9F000000) == 0x90000000", "(instr & 0x9F000000) == 0x10000000"),
    ("arm64 adrp distance", "uint32_t dest = src - (pc >> 12);", "uint32_t dest = src - (pc >> 11);"),
    ("arm64 adrp sign", "((0u - (dest & 0x00020000)) & 0x00E00000)", "0"),
    ("arm64 adrp range", "if ((src + 0x00020000) & 0x001C0000) continue;", "if ((src + 0x00020000) & 0x003C0000) continue;"),
    ("delta distance", "s->dist = (uint32_t)props[0] + 1;", "s->dist = (uint32_t)props[0];"),
    ("delta history", "b[i] = (uint8_t)(b[i] + s->hist[(s->dist + s->dpos) & 0xFF]);", "b[i] = (uint8_t)(b[i] + s->hist[(s->dist + s->dpos + 1) & 0xFF]);"),
    ("position not advanced", "s->pos += (uint32_t)k;", ""),
    ("start offset ignored", "s->pos = load_le32(props);", "s->pos = 0;"),
    ("start offset alignment", "if (s->pos % align_of(id)) return -EINVAL;", ""),
    ("tail kept in buffer", "__builtin_memmove(s->buf, s->buf + k, s->have - k);", ""),
    ("tail dropped at the end", "        size_t h = s->have;\n        s->have = 0;", "        size_t h = 0;\n        s->have = 0;"),
    ("riscv accepted", "if (id == F_RISCV) return -EOPNOTSUPP;", ""),
    ("delta props", "if (n != 1) return -EINVAL;", ""),
    ("bcj props", "if (n != 0 && n != 4) return -EINVAL;", ""),
    ("filter finish", "if (!r && h.flt) r = xzf_finish(&d->out);", ""),
    ("filters unused", "d->out.flt = h.flt;", ""),
    ("last filter", "if (k == nf - 1) return -EINVAL;                        /* LZMA2 must be last */", ""),
]


def test_mutants(work: Path, cs: list[tuple[str, bytes, bytes]]) -> None:
    from test_c_xz_filters import cases_chains, cases_options
    from xz_filter_support import refused_streams
    pick = [s for label, _, s in cs if label.split()[-1] in ("4093", "65537", "140001", "sha256", "17") or label.startswith("delta 4 ") or label.startswith("delta 256 ")]
    pick += [s for _, _, s in cases_options()[::2] + cases_chains()]
    pick += list(refused_streams().values())
    recs = [record(s) for s in pick]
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
    print(f"[PASS] XF8. {len(MUTANTS)}/{len(MUTANTS)} mutants of the filters are noticed")
