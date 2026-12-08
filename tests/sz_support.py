"""The 7-Zip side of tests/test_c_arc_7z.py: a source tree, archives made by `7z a` with every supported method / filter / layout and the
unsupported ones, and their listing by `7z l -slt` (the reference)."""

import os
import random
import subprocess
from pathlib import Path

T0 = 1700000000
VARIANTS = {                                                                # name -> (7z switches, how the files must come out)
    "lzma2": (["-m0=LZMA2"], "ok"), "lzma": (["-m0=LZMA"], "ok"), "lzma_props": (["-m0=LZMA:lc=0:lp=2:pb=1"], "ok"), "copy": (["-m0=Copy"], "ok"), "deflate": (["-m0=Deflate"], "ok"),
    "deflate64": (["-m0=Deflate64"], "ok"), "bzip2": (["-m0=BZip2"], "ok"), "bcj": (["-m0=BCJ", "-m1=LZMA"], "ok"),
    "delta": (["-m0=Delta:4", "-m1=LZMA2"], "ok"), "arm64": (["-m0=ARM64", "-m1=LZMA2"], "ok"), "sparc": (["-m0=SPARC", "-m1=LZMA"], "ok"),
    "nonsolid": (["-m0=LZMA2", "-ms=off"], "ok"), "plainhdr": (["-m0=LZMA2", "-mhc=off"], "ok"), "x9": (["-mx=9"], "ok"),
    "ppmd": (["-m0=PPMd"], "unsupported"), "bcj2": (["-m0=BCJ2", "-m1=LZMA", "-m2=LZMA", "-m3=LZMA", "-mb0s1:1", "-mb0s2:2", "-mb0s3:3"], "unsupported"),
    "aes": (["-m0=LZMA2", "-psecret"], "encrypted"),
}


def source_tree(src: Path) -> dict[str, bytes]:
    rnd = random.Random(7)
    files = {"docs/readme.txt": b"read me\n" * 40, "docs/guide/ch1.md": rnd.randbytes(70001), "empty": b"", "bin/tool": bytes(range(256)) * 40,
             "Ünï-é-日本.txt": "unicode ✓\n".encode(), "big.bin": rnd.randbytes(300000) + bytes(1 << 20), "quote's.txt": b"quote"}
    far = rnd.randbytes(50000)
    files["far.bin"] = far + far                                                 # a match 50000 bytes back: beyond Deflate's window, inside Deflate64's
    files.update({f"many/f{i:03d}": b"%d\n" % i for i in range(120)})
    for n, b in files.items():
        p = src / n
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(b)
        p.chmod(0o755 if n == "bin/tool" else 0o644)
        os.utime(p, (T0, T0))
    (src / "emptydir").mkdir()
    os.symlink("docs/readme.txt", src / "link")
    for d in sorted({str(Path(n).parent) for n in files} | {"emptydir"}):
        if d != ".":
            os.utime(src / d, (T0, T0))
    return files


def make(src: Path, out: Path, switches: list[str]) -> None:
    out.unlink(missing_ok=True)
    subprocess.run(["7z", "a", "-snl", "-bd", "-y", *switches, str(out.resolve()), "."], cwd=src, check=True, capture_output=True, stdin=subprocess.DEVNULL)


def slt(archive: Path, password: str | None = None) -> dict[str, dict[str, str]]:
    """{path: fields} of `7z l -slt`"""
    cmd = ["7z", "l", "-slt", "-ba", *(["-p" + password] if password else ["-p-"]), str(archive)]
    out = subprocess.run(cmd, capture_output=True, text=True, errors="surrogateescape").stdout
    items, cur = {}, {}
    for line in out.splitlines() + [""]:
        if not line.strip():
            if "Path" in cur:
                items[cur["Path"]] = cur
            cur = {}
        elif " = " in line:
            k, v = line.split(" = ", 1)
            cur[k] = v
    return items
