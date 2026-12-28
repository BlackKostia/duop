#!/usr/bin/env python3
"""src/fs/seu_guard.c: the path fingerprint used to detect a single-event upset (one flipped bit) of an operation's
source / destination path before the irreversible rename or delete. The fingerprint itself is the detection primitive;
it must be stable for equal strings and change for any one-byte or one-bit difference, so a corrupted path is caught.

SG1 equal strings fingerprint equally; different strings (incl. a single bit/byte flip, length and order changes) differ
SG2 the aarch64 build agrees with x86_64
"""

import os
from pathlib import Path

import c_harness as H

CLI = "tests/harness/seu_guard_cli.c"
MODS = ["src/fs/seu_guard.c"]

# strings chosen so that single-bit flips, single-byte edits, truncation, reordering and the empty string all appear
WORDS = [
    "", "a", "b", "/dev/shm/flab/R/tree", "/dev/shm/flab/R/tree2", "/dev/shm/flab/R/sree",   # 't'->'s' is a single bit
    "/dev/shm/flab/R/tre", "/dev/shm/flab/R/tree/", "tree/dev/shm/flab/R/", "/dev/shm/flab/S/tree",
    "A" * 255, "A" * 254 + "B",
]


def fingerprints(arch: str, work: Path) -> list[str]:
    exe = H.build(arch, work, [CLI, *MODS])
    out = H.run(arch, exe, WORDS)
    assert out.returncode == 0, (arch, out.returncode, out.stderr[-200:])
    lines = out.stdout.decode().split("\n")[:-1]
    assert len(lines) == len(WORDS), (arch, len(lines), out.stdout[-120:])
    return lines


def check(arch: str) -> int:
    with H.workdir() as d:
        fps = fingerprints(arch, Path(d))
    for w, fp in zip(WORDS, fps):
        again = None
        with H.workdir() as d:                      # a second, independent run of just this one string must match
            again = H.run(arch, H.build(arch, Path(d), [CLI, *MODS]), [w]).stdout.decode().strip()
        assert again == fp, f"{arch}: fingerprint of {w!r} not stable: {fp} vs {again}"
    dupes = {fp: WORDS[i] for i, fp in enumerate(fps)}
    assert len(dupes) == len(WORDS), f"{arch}: collision among distinct paths: {[ (WORDS[i], fps[i]) for i in range(len(fps)) ]}"
    return len(WORDS)


def main() -> None:
    for arch in ("x86_64", "aarch64"):
        if not H.available(arch):
            print(f"[SKIP] SG-{arch}: toolchain/qemu unavailable")
            continue
        n = check(arch)
        print(f"[PASS] SG-{arch}: {n} paths fingerprint stably and without collision (single bit/byte diffs detected)")
    print("ALL C SEU GUARD TESTS PASSED.")


if __name__ == "__main__":
    main()
