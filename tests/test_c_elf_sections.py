#!/usr/bin/env python3
"""ELF64 section list of the F9 preview for binaries whose section header table lies past the preview prefix and past
the old 2 MiB whole-file reload (an unstripped `make` build of duop keeps it at ~0x252388): src/fs/preview_elf.c reads
the table and its name table with bounded positioned reads, wherever they lie, never past the file size.

ES1 far tables: headers at 0x252388 (name table just before them), name table at 1 MiB with headers at 3 MiB -> the
    names are listed; the frozen asm (2 MiB reload) lists none
ES2 truncated files show what they can: the table cut after its 4th entry, the name table cut inside a name, the name
    table's own header cut off (the header lines alone)
ES3 lying offsets: e_shoff past EOF or wrapping, sh_offset past EOF, sh_size = 2^64-1, sh_name past the name table,
    e_shnum = 65535 with 5 headers in the file, a small file whose sh_size lies; a target that is no ELF64, a FIFO
    (never opened blockingly) or a directory
ES4 caps: a 4 MiB table and a 1 MiB name table cost at most PV_ELF_SHDR_CAP + PV_ELF_STR_CAP + 128 bytes of reads,
    and every case allocates exactly what it read (a lying e_shnum or sh_size never sizes the buffer)
ES5 qemu-aarch64 matches x86_64
ES6 mutation check across preview_elf.c and the reader dispatch of elf_inspect.c
"""

import os
import struct
import subprocess
from pathlib import Path

import c_harness as H
from test_c_elf_inspect import PVE, ROOT, SRC, build

PREFIX = 32768                       # PREVIEW_BUF_SIZE: the head bytes the preview reader hands the inspector
SHDR_CAP = 262144                    # PV_ELF_SHDR_CAP
STR_CAP = 262144                     # PV_ELF_STR_CAP


def names_tab(names: list[bytes]) -> tuple[list[int], bytes]:
    tab, offs = bytearray(), []
    for n in names:
        offs.append(len(tab))
        tab += n + b"\0"
    return offs, bytes(tab)


def write_elf(path: Path, offs: list[int], tab: bytes, *, shoff: int, str_off: int, sidx: int | None = None,
              shnum: int | None = None, str_sz: int | None = None, cut: int | None = None) -> Path:
    """An x86-64 ET_EXEC whose section headers (sh_name = offs[i]) sit at shoff and whose name table sits at str_off;
    offsets of 4 GiB and more are lies and stay unwritten; cut truncates the file."""
    sidx = len(offs) - 1 if sidx is None else sidx
    eh = bytearray(64)
    eh[0:6] = b"\x7fELF\x02\x01"
    struct.pack_into("<HHIQQQIHHHHHH", eh, 16, 2, 62, 1, 0x401000, 64, shoff, 0, 64, 56, 0, 64,
                     len(offs) if shnum is None else shnum, sidx)
    sh = bytearray(64 * len(offs))
    for i, o in enumerate(offs):
        struct.pack_into("<I", sh, i * 64, o)
    if sidx < len(offs):
        struct.pack_into("<QQ", sh, sidx * 64 + 24, str_off, len(tab) if str_sz is None else str_sz)
    with open(path, "wb") as f:
        f.write(eh)
        for off, data in ((str_off, tab), (shoff, sh)):
            if off < 1 << 32:
                f.seek(off)
                f.write(data)
        if cut is not None:
            f.truncate(cut)
    return path


FAR = [b"", b".text", b".rodata", b".data", b".shstrtab"]
FAR_RD = 64 + 64 + 5 * 64 + 31       # header, name-table header, 5 headers, 31 name bytes


def cap_elf(path: Path) -> Path:
    """65535 headers present (4 MiB) and a 1 MiB name table; names past either cap must not show."""
    tab = bytearray(1 << 20)
    for off, name in ((1, b".shstrtab"), (100, b".cap_lo"), (150, b".cap_far"), (200000, b".cap_mid"),
                      (300000, b".cap_hi")):
        tab[off:off + len(name)] = name
    offs = [0, 1, 100, 200000, 300000] + [0] * (65535 - 5)
    offs[5000] = 150
    return write_elf(path, offs, bytes(tab), shoff=0x400000, str_off=0x100000, sidx=1)


def cases(d: Path) -> list[tuple]:
    """(label, prefix file, target, must show, must not show, exact bytes read)"""
    d.mkdir(parents=True, exist_ok=True)
    far = write_elf(d / "far.elf", *names_tab(FAR), shoff=0x252388, str_off=0x252000)
    o, t = names_tab([b"", b".split_text", b".split_data", b".shstrtab"])
    split = write_elf(d / "split.elf", o, t, shoff=0x300000, str_off=0x100000)
    o, t = names_tab([b"", b".shstrtab", b".t_text", b".t_data", b".t_bss", b".t_init", b".t_fini", b".t_last"])
    trunc_tab = write_elf(d / "trunc_tab.elf", o, t, shoff=0x220000, str_off=0x210000, sidx=1,
                          cut=0x220000 + 4 * 64 + 32)
    o, t = names_tab([b"", b".s_text", b".s_rodata", b".shstrtab"])
    trunc_str = write_elf(d / "trunc_str.elf", o, t, shoff=0x220000, str_off=0x220100, cut=0x220100 + 12)
    o, t = names_tab([b"", b".g_text", b".shstrtab"])
    gone = write_elf(d / "gone.elf", o, t, shoff=0x252388, str_off=0x252000, cut=0x252388 + 2 * 64)
    lie_shoff = write_elf(d / "lie_shoff.elf", *names_tab(FAR), shoff=0x7FFFFFFFFFFFFFC0, str_off=0x200000)
    lie_wrap = write_elf(d / "lie_wrap.elf", *names_tab(FAR[:4]), shoff=0xFFFFFFFFFFFFFFC0, str_off=0x200000)
    lie_stroff = write_elf(d / "lie_stroff.elf", *names_tab(FAR), shoff=0x252388, str_off=1 << 40)
    lie_strsz = write_elf(d / "lie_strsz.elf", *names_tab(FAR), shoff=0x252388, str_off=0x252000, str_sz=(1 << 64) - 1)
    o, t = names_tab(FAR)
    o[2] = 0xFFFFFFF0
    lie_name = write_elf(d / "lie_name.elf", o, t, shoff=0x252388, str_off=0x252000)
    lie_shnum = write_elf(d / "lie_shnum.elf", *names_tab(FAR), shoff=0x252388, str_off=0x252000, shnum=65535)
    o, t = names_tab([b"", b".small_text"])
    small = write_elf(d / "small.elf", o, t, shoff=64, str_off=192, str_sz=99999)
    fifo = d / "fifo"
    os.mkfifo(fifo)
    data = bytearray(far.read_bytes())
    data[1] = ord("X")
    (d / "bad_magic.elf").write_bytes(data)
    data[1], data[4] = ord("E"), 1
    (d / "elf32.elf").write_bytes(data)
    cap = cap_elf(d / "cap.elf")
    return [
        ("far", far, far, [".text", ".rodata", ".data", ".shstrtab", "Sections:"], [], FAR_RD),
        ("split", split, split, [".split_text", ".split_data", ".shstrtab"], [], 64 + 64 + 4 * 64 + 35),
        ("trunc-table", trunc_tab, trunc_tab, [".shstrtab", ".t_text", ".t_data", "Shdrs: 8"], [".t_bss", ".t_init"],
         64 + 64 + 4 * 64 + 58),
        ("trunc-names", trunc_str, trunc_str, [".s_text"], [".s_rodata", ".shstrtab"], 64 + 64 + 4 * 64 + 12),
        ("hdr-gone", gone, gone, ["ELF64 x86-64 ET_EXEC", "Shdrs: 3"], ["Sections:", ".g_text"], 64),
        ("lie-shoff", lie_shoff, lie_shoff, ["Shdrs: 5"], ["Sections:"], 64),
        ("lie-wrap", lie_wrap, lie_wrap, ["Shdrs: 4"], ["Sections:"], 64),
        ("lie-stroff", lie_stroff, lie_stroff, ["Shdrs: 5"], ["Sections:"], 128),
        ("lie-strsz", lie_strsz, lie_strsz, [".text", ".shstrtab"], [], 64 + 64 + 5 * 64 + 0x388 + 5 * 64),
        ("lie-name", lie_name, lie_name, [".text", ".data", ".shstrtab"], [".rodata"], FAR_RD),
        ("lie-shnum", lie_shnum, lie_shnum, [".text", ".rodata", ".shstrtab", "Shdrs: 65535"], [], FAR_RD),
        ("small-lie", small, small, [".small_text"], [], 64 + 64 + 2 * 64 + 13),
        ("bad-magic", far, d / "bad_magic.elf", ["Shdrs: 5"], ["Sections:"], 64),
        ("elf32", far, d / "elf32.elf", ["Shdrs: 5"], ["Sections:"], 64),
        ("fifo", far, fifo, ["Shdrs: 5"], ["Sections:"], 0),
        ("dir", far, d, ["Shdrs: 5"], ["Sections:"], 0),
        ("cap", cap, cap, [".shstrtab", ".cap_lo", ".cap_mid"], [".cap_hi", ".cap_far"], 128 + SHDR_CAP + STR_CAP),
    ]


def script(cs: list[tuple]) -> bytes:
    lines = []
    for _, pre, target, *_ in cs:
        n = min(PREFIX, pre.stat().st_size)
        lines.append(f"G 0 0 56 12 {n} {n} {pre} {target}")
    return ("\n".join(lines) + "\n").encode()


def blocks(out: str) -> list[str]:
    parts = out.split("G rc=")[1:]
    return ["G rc=" + p for p in parts]


def check(cs: list[tuple], out: str) -> list[str]:
    """the labels whose expectations fail"""
    bad = []
    bs = blocks(out)
    if len(bs) != len(cs):
        return [f"{len(bs)} blocks for {len(cs)} cases"]
    for (label, _pre, _t, must, must_not, rd), b in zip(cs, bs):
        head = b.splitlines()[0]
        al = rd - 127 if rd > 128 else 0     # one block: the headers read, the name bytes read, and 1
        ok = head == f"G rc=1 leak=0 rd={rd} al={al}"
        ok = ok and all(m in b for m in must) and not any(m in b for m in must_not)
        if not ok:
            bad.append(label)
    return bad


def test_far_and_lies(exe: Path, cs: list[tuple], sc: bytes) -> str:
    r = H.run_impl("x86_64", exe, "c", stdin=sc, timeout=60)
    out = r.stdout.decode()
    assert r.returncode == 0, r.stderr[-300:]
    bad = check(cs, out)
    assert not bad, f"failing cases {bad}:\n{out}"
    ref = H.run_impl("x86_64", exe, "ref", stdin=f"F 0 0 56 12 {PREFIX} {PREFIX} {cs[0][1]} {cs[0][2]}\n".encode())
    assert ref.returncode == 0 and ".rodata" not in ref.stdout.decode(), "the oracle was expected to miss far tables"
    print(f"[PASS] ES1-ES4. far, truncated, lying and capped section tables ({len(cs)} cases, no leaks, exact reads)")
    return out


def test_mutations(t: Path, cs: list[tuple], sc: bytes) -> None:
    muts = [
        (PVE, "nonblock", "O_RDONLY | O_NONBLOCK | O_CLOEXEC", "O_RDONLY | O_CLOEXEC"),
        (PVE, "hdr-magic", "load_le32(eh) != PVE_MAGIC", "load_le32(eh) == 0"),
        (PVE, "hdr-class", "eh[4] != 2", "eh[4] == 0"),
        (PVE, "shoff-eof", "shoff >= fsize", "shoff == 1"),
        (PVE, "sh-short", "if (r != 64)", "if (r < 0)"),
        (PVE, "stroff-eof", "str_off >= fsize", "str_off == 1"),
        (PVE, "n-avail", "uint64_t n = shnum < avail ? shnum : avail;",
         "uint64_t n = shnum < avail + 70000 ? shnum : avail;"),
        (PVE, "n-cap", "if (n > PV_ELF_SHDR_CAP / 64) n = PV_ELF_SHDR_CAP / 64;", ""),
        (PVE, "sl-eof", "uint64_t sl = str_sz < fsize - str_off ? str_sz : fsize - str_off;",
         "uint64_t sl = str_sz < fsize ? str_sz : fsize;"),
        (PVE, "sl-cap", "if (sl > PV_ELF_STR_CAP) sl = PV_ELF_STR_CAP;", ""),
        (PVE, "str-at", "out->str = mem + n * 64;", "out->str = mem;"),
        (SRC, "use-file", "sec) < 0) return false;", "sec) < 0 || 1) return false;"),
        (SRC, "str-len", "v->str_len = sec->str_len;", "v->str_len = 0;"),
        (SRC, "free-sec", "if (sec.mem) mem_free(sec.mem);", "if (0 && sec.mem) mem_free(sec.mem);"),
    ]
    survivors: list[str] = []

    def one(idx: int, path: str, name: str, old: str, new: str) -> None:
        txt = (ROOT / path).read_text()
        assert txt.count(old) >= 1 and old != new, name
        mp = t / f"m{idx}" / Path(path).name
        mp.parent.mkdir(parents=True, exist_ok=True)
        mp.write_text(txt.replace(old, new, 1))
        exe = build("x86_64", t / f"mb{idx}", str(mp) if path == SRC else None, str(mp) if path == PVE else None)
        try:
            r = H.run_impl("x86_64", exe, "c", stdin=sc, timeout=20)
        except subprocess.TimeoutExpired:
            return                                   # a blocking open of the FIFO hangs: killed
        if r.returncode == 0 and not check(cs, r.stdout.decode()):
            survivors.append(name)

    H.parallel([lambda i=i, m=m: one(i, *m) for i, m in enumerate(muts)])
    assert not survivors, f"surviving mutants: {survivors}"
    print(f"[PASS] ES6. {len(muts)}/{len(muts)} mutants killed")


def main() -> None:
    with H.workdir() as wd:
        t = Path(wd)
        cs = cases(t / "fx")
        sc = script(cs)
        exe = build("x86_64", t / "x86")
        out = test_far_and_lies(exe, cs, sc)
        if H.available("aarch64"):
            exe_arm = build("aarch64", t / "arm64")
            r = H.run_impl("aarch64", exe_arm, "c", stdin=sc, timeout=120)
            assert r.returncode == 0 and r.stdout.decode() == out, "aarch64 differs"
            print("[PASS] ES5. qemu-aarch64 matches x86_64")
        test_mutations(t, cs, sc)


if __name__ == "__main__":
    main()
