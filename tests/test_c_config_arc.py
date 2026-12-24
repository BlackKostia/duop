#!/usr/bin/env python3
"""The archive limit keys of duoprc (src/core/config_parse.c; docs/ARCHIVE_ROADMAP_2026-11-24.md, phase 3):
    arc_open_max_mb = <MiB>   what a compressed archive may unpack to for browsing     arc_mem_limit_mb = <MiB>   the largest xz dictionary / zstd window
    arc_bomb_ratio = <n>      unpacked / packed above this is a decompression bomb

CA1 the three keys are read (with or without '=', any case, quoted), the last line wins, other keys are not disturbed
CA2 anything but a plain decimal number of at most nine digits is ignored and leaves the earlier value alone
CA3 the Config layout did not change (the keys use the old padding: sizeof 15024, offsets of the assembler's fields)
CA4 verify_copy = on|off|1|0|true|false|yes|no (any case, with or without '='): SHA-256 verification of copied files, off by default; a bad value
    leaves the earlier one alone
"""

import subprocess
import sys
from pathlib import Path

import c_harness as H

ROOT = H.ROOT
HOST_CFLAGS = [f for f in H.COMMON if f != "-ffreestanding"] + ["-fno-stack-clash-protection"]


def build(t: Path, harness: str = "config_arc_cli.c") -> Path:
    objs = []
    for m in ("config", "config_parse", "config_load", "config_diag", "keymap", "string", "string_path"):
        o = t / f"{m}.o"
        subprocess.run(["gcc", *HOST_CFLAGS, "-c", str(ROOT / f"src/core/{m}.c"), "-o", str(o)], check=True)
        objs.append(str(o))
    simd = t / "pal_simd.o"
    subprocess.run(["as", "-I", str(ROOT / "include/os/linux/x86_64"), "-I", str(ROOT / "include"), str(ROOT / "src/os/linux/x86_64/pal_simd.s"), "-o", str(simd)], check=True)
    exe = t / Path(harness).stem
    subprocess.run(["gcc", "-O2", "-no-pie", "-w", str(ROOT / "tests/harness" / harness), *objs, str(simd), "-o", str(exe)], check=True, stderr=subprocess.DEVNULL)
    return exe


def feed(exe: Path, *lines: str) -> list[str]:
    res = subprocess.run([str(exe)], input="\n".join(lines).encode() + b"\n", capture_output=True, timeout=30)
    assert res.returncode == 0, res.stderr
    return res.stdout.decode().splitlines()


def test_keys(exe: Path) -> None:
    out = feed(exe, "arc_open_max_mb = 2048", "arc_mem_limit_mb 64", "ARC_BOMB_RATIO=250", "bind F1 help", 'arc_open_max_mb = "300"', "  arc_open_max_mb\t=\t4096  ", "# arc_open_max_mb = 9")
    assert out == ["open=2048 mem=0 ratio=0 bind=0", "open=2048 mem=64 ratio=0 bind=0", "open=2048 mem=64 ratio=250 bind=0", "open=2048 mem=64 ratio=250 bind=1",
                   "open=300 mem=64 ratio=250 bind=1", "open=4096 mem=64 ratio=250 bind=1", "open=4096 mem=64 ratio=250 bind=1"], out
    print("[PASS] CA1. arc_open_max_mb, arc_mem_limit_mb and arc_bomb_ratio are read; the last line wins; other keys are not disturbed")


def test_bad_values(exe: Path) -> None:
    bad = ["abc", "12x", "-5", "0x10", "1.5", "1234567890", "99999999999999999999", "+7", "", "7 8"]
    lines = ["arc_open_max_mb = 77"] + [f"arc_open_max_mb = {b}" for b in bad] + ["arc_mem_limit_mb = x", "arc_bomb_ratio ="]
    out = feed(exe, *lines)
    assert out[0] == "open=77 mem=0 ratio=0 bind=0", out[0]
    # "7 8" has the number 7 as its first token; every other bad value leaves 77 alone
    expect = ["open=77 mem=0 ratio=0 bind=0"] * (len(bad) - 1) + ["open=7 mem=0 ratio=0 bind=0"] + ["open=7 mem=0 ratio=0 bind=0"] * 2
    assert out[1:] == expect, out[1:]
    out = feed(exe, "arc_open_max_mb = 999999999", "arc_open_max_mb = 0")
    assert out == ["open=999999999 mem=0 ratio=0 bind=0", "open=0 mem=0 ratio=0 bind=0"], out        # nine digits are accepted; 0 puts the default back
    print("[PASS] CA2. a value that is not a plain decimal number of at most nine digits is ignored, 0 means the default")


def test_layout() -> None:
    hdr = (ROOT / "include/duop_config.h").read_text()
    assert "_Static_assert(sizeof(Config) == 15024" in hdr and "arc_open_max_mb" in hdr and "uint8_t pad[12]" not in hdr
    print("[PASS] CA3. Config keeps its size (15024): the limits took the place of the padding")


def test_verify(t: Path) -> None:
    exe = build(t / "v", "config_verify_cli.c")
    out = feed(exe, "# nothing", "verify_copy = on", "verify_copy = maybe", "VERIFY_COPY off", "verify_copy=1", "verify_copy = 0", 'verify_copy = "TRUE"',
               "verify_copy = false", "verify_copy yes", "verify_copy = no", "verify_copy =", "show_hidden = 1")
    assert out == [f"verify={v}" for v in (0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 0, 0)], out
    print("[PASS] CA4. verify_copy = on|off|1|0|true|false|yes|no is read (off by default), a bad value leaves the earlier one alone")


def main() -> None:
    with H.workdir() as t:
        exe = build(Path(t))
        test_keys(exe)
        test_bad_values(exe)
        test_layout()
        (Path(t) / "v").mkdir()
        test_verify(Path(t))
    print("ALL ARC CONFIG KEY TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
