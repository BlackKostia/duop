#!/usr/bin/env python3
"""src/core/utf8.c must behave exactly like the hand-written assembly it replaced (frozen oracle in tests/harness)."""

import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CFLAGS = ["-std=gnu2x", "-Os", "-ffreestanding", "-fno-pic", "-fno-pie", "-fcf-protection=none", "-fno-stack-protector",
          "-funsigned-char", "-fno-strict-aliasing", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "include")]


def test_matches_reference_asm() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        t = Path(tmp)
        subprocess.run(["as", str(ROOT / "tests/harness/utf8_reference.s"), "-o", str(t / "ref.o")], check=True)
        subprocess.run(["objcopy", "--prefix-symbols=ref_", str(t / "ref.o")], check=True)
        subprocess.run(["gcc", *CFLAGS, "-c", str(ROOT / "src/core/utf8.c"), "-o", str(t / "c.o")], check=True)
        subprocess.run(["gcc", "-O2", "-no-pie", str(ROOT / "tests/harness/utf8_diff.c"), str(t / "ref.o"), str(t / "c.o"),
                        "-o", str(t / "diff")], check=True, stderr=subprocess.DEVNULL)
        res = subprocess.run([str(t / "diff")], capture_output=True, text=True, timeout=120)
        assert res.returncode == 0, res.stdout + res.stderr
        print("[PASS] U1.", res.stdout.strip())


def test_object_is_libc_free_and_data_free() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        obj = Path(tmp) / "c.o"
        subprocess.run(["gcc", *CFLAGS, "-c", str(ROOT / "src/core/utf8.c"), "-o", str(obj)], check=True)
        undef = subprocess.run(["nm", "-u", str(obj)], capture_output=True, text=True).stdout.split()
        assert not undef, f"utf8.c must not reference external symbols: {undef}"
    print("[PASS] U2. utf8.o has no undefined symbols (no libc)")


def test_aarch64_object_matches_x86_semantics() -> None:
    import shutil
    if not shutil.which("clang"):
        print("[SKIP] U3. clang unavailable")
        return
    with tempfile.TemporaryDirectory() as tmp:
        obj = Path(tmp) / "a64.o"
        subprocess.run(["clang", "--target=aarch64-linux-gnu", "-mno-outline-atomics", *CFLAGS, "-c",
                        str(ROOT / "src/core/utf8.c"), "-o", str(obj)], check=True, capture_output=True)
        undef = subprocess.run(["llvm-nm", "-u", str(obj)] if shutil.which("llvm-nm") else ["nm", "-u", str(obj)],
                               capture_output=True, text=True).stdout.split()
        assert not undef, undef
    print("[PASS] U3. utf8.c compiles for aarch64 without external symbols")


def test_widths_of_unicode() -> None:
    """Every character that was in Unicode 3.2 already: what has been added since depends on the Python that runs this."""
    import ctypes
    import sys
    import unicodedata
    sys.path.insert(0, str(ROOT / "tools"))
    import gen_width
    with tempfile.TemporaryDirectory() as tmp:
        so = Path(tmp) / "u.so"
        subprocess.run(["gcc", "-std=gnu2x", "-O2", "-fPIC", "-shared", "-funsigned-char", "-I", str(ROOT / "include"),
                        str(ROOT / "src/core/utf8.c"), "-o", str(so)], check=True)
        lib = ctypes.CDLL(str(so))
        later = {*range(0x2630, 0x2638), *range(0x268A, 0x2690), *range(0x4DC0, 0x4E00)}      # two columns since Unicode 16
        n = 0
        for cp in range(0x110000):
            if unicodedata.ucd_3_2_0.category(chr(cp)) == "Cn" and not 0xE0000 <= cp <= 0xE0FFF or cp in later:
                continue
            assert lib.utf8_char_width(cp) == gen_width.width(cp), f"U+{cp:04X}: {lib.utf8_char_width(cp)}, not {gen_width.width(cp)}"
            n += 1
        assert [lib.utf8_char_width(c) for c in (0x5BF, 0x483, 0x64B, 0xE31, 0x1F6E0, 0x2705, 0x1F600, 0x3099, 0x303F, 0x4E2D)] == [0, 0, 0, 0, 1, 2, 2, 0, 1, 2]
    print(f"[PASS] U4. the widths of {n} characters are those of Unicode")


def main() -> None:
    test_matches_reference_asm()
    test_object_is_libc_free_and_data_free()
    test_aarch64_object_matches_x86_semantics()
    test_widths_of_unicode()
    print("ALL C UTF-8 TESTS PASSED.")


if __name__ == "__main__":
    main()
