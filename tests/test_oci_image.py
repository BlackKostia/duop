#!/usr/bin/env python3
"""packaging/oci: the container image, checked without a container engine. The files .dockerignore lets through are copied, rootfs.sh builds the image's
root from them, and Duop runs with that root and nothing else (bwrap); .github/workflows/ci.yml builds and runs the real image.

OC1 the build needs only what .dockerignore lets through; both architectures; the root holds the binary, lang/, layouts/, LICENSE and /tmp (1777), no more
OC2 the Dockerfile ends FROM scratch, takes only that root and starts /duop;  an unknown architecture is refused
OC3 in the empty root: the version, the Ukrainian language beside the binary, a pane, a copy made with F5, an archive unpacked through /tmp, a clean exit
OC4 the arm64 binary answers under qemu-aarch64
"""

import io
import os
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tests"))
from test_pty import PtySession  # noqa: E402

VERSION = (ROOT / "VERSION").read_text().strip()


def context(dst: Path) -> None:
    lines = [x for x in (ROOT / ".dockerignore").read_text().splitlines() if x and not x.startswith("#")]
    assert lines[0] == "*" and lines[-1] == "**/__pycache__" and all(x[0] == "!" for x in lines[1:-1]), "an allowlist"
    for name in (x[1:] for x in lines[1:-1]):
        (dst / name).parent.mkdir(parents=True, exist_ok=True)
        if (ROOT / name).is_dir():
            shutil.copytree(ROOT / name, dst / name, ignore=shutil.ignore_patterns("__pycache__"))
        else:
            shutil.copy2(ROOT / name, dst / name)


def build(t: Path, arch: str) -> Path:
    src, root = t / f"src_{arch}", t / f"root_{arch}"
    src.mkdir()
    context(src)
    env = {"PATH": "/usr/local/bin:/usr/bin:/bin", "LC_ALL": "C.UTF-8"}
    r = subprocess.run(["packaging/oci/rootfs.sh", str(root), arch], cwd=src, env=env, capture_output=True, text=True)
    assert r.returncode == 0, r.stdout[-600:] + r.stderr[-1500:]
    found = {str(p.relative_to(root)) for p in root.rglob("*")}
    data = {f"{d}/{p.name}" for d, ext in (("lang", "lang"), ("layouts", "layout")) for p in (ROOT / d).glob(f"*.{ext}")}
    assert found == {"duop", "LICENSE", "lang", "layouts", "tmp"} | data, found
    assert stat.S_IMODE((root / "tmp").stat().st_mode) == 0o1777 and stat.S_IMODE((root / "duop").stat().st_mode) == 0o755
    head = (root / "duop").read_bytes()[:20]
    assert head[:4] == b"\x7fELF" and head[18] == {"amd64": 62, "arm64": 183}[arch], head
    subprocess.run([sys.executable, str(ROOT / ".agents/skills/duop-reliability-audit/scripts/audit_elf_hardening.py"), str(root / "duop")], check=True, capture_output=True)
    return root


def test_dockerfile(t: Path) -> None:
    text = (ROOT / "packaging/oci/Dockerfile").read_text()
    last = text[text.rindex("\nFROM ") + 1:]
    assert last.startswith("FROM scratch\n") and re.findall(r"^(?!LABEL|FROM|\s)(.*)$", last, re.M)[:2] == ["COPY --from=build /rootfs/ /", 'ENTRYPOINT ["/duop"]'], last
    assert 'rootfs.sh /rootfs "$TARGETARCH"' in text
    bad = subprocess.run([str(ROOT / "packaging/oci/rootfs.sh"), str(t / "bad"), "riscv64"], cwd=t, capture_output=True, text=True)
    assert bad.returncode == 1 and "no Duop for riscv64" in bad.stderr and not (t / "bad").exists(), bad
    print("[PASS] OC2. from scratch, the built root only; an unknown architecture is refused")


def wait(s: PtySession, text: str, timeout: float = 8) -> None:
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        s.drain(0.08)
        if text in s.vt.full_text():
            return
    raise AssertionError(f"timed out waiting for {text!r}:\n{s.vt.full_text()}")


def test_run(t: Path, root: Path) -> None:
    bwrap, work = shutil.which("bwrap"), t / "work"
    (work / "to").mkdir(parents=True)
    (work / "a_file.txt").write_text("from the host\n")
    with tarfile.open(work / "b_arc.tar.gz", "w:gz") as tf:
        ti = tarfile.TarInfo("inside.txt")
        ti.size = 12
        tf.addfile(ti, io.BytesIO(b"in the tar.\n"))
    box = ["--bind", str(root), "/", "--proc", "/proc", "--dev", "/dev", "--bind", str(work), "/work", "--unshare-all", "--clearenv", "--setenv", "TERM", "xterm-256color",
           "--die-with-parent", "--as-pid-1", "/duop"]                  # process 1, as in a container
    if not bwrap or subprocess.run([bwrap, *box, "--version"], capture_output=True).returncode:
        print("[SKIP] OC3: no bwrap, or no user namespaces here")
        return
    out = subprocess.run([bwrap, *box, "--version"], capture_output=True, text=True, check=True).stdout
    assert f"v{VERSION}" in out, out
    ro = ["--ro-bind", *box[1:-1], "--tmpfs", "/tmp", box[-1]]             # docker run --read-only --tmpfs /tmp, as in ci.yml
    r = subprocess.run([bwrap, *ro, "l", "/work/b_arc.tar.gz"], capture_output=True, text=True)
    assert r.returncode == 0 and "inside.txt" in r.stdout, r
    s = PtySession(bwrap, [*box, "--lang", "uk", "/work", "/work/to"], cols=120, rows=35)
    wait(s, "a_file.txt")
    wait(s, "Копія")                                                   # the function bar: lang/uk.lang was found
    os.write(s.master, b"\x1b[B\x1b[B")
    os.write(s.master, b"\x1b[15~")
    wait(s, "/work/to")
    s.drain(0.3)
    os.write(s.master, b"\r")
    end = time.monotonic() + 8
    while not (work / "to/a_file.txt").exists() and time.monotonic() < end:
        s.drain(0.1)
    assert (work / "to/a_file.txt").read_text() == "from the host\n"
    s.drain(0.5)
    os.write(s.master, b"\x1b[B\r")
    wait(s, "inside.txt")
    os.write(s.master, b"\x1b[21~")                                    # F10
    end, done = time.monotonic() + 8, (0, 0)
    while not done[0] and time.monotonic() < end:
        s.drain(0.1)
        done = os.waitpid(s.pid, os.WNOHANG)
    assert done[0] and done[1] == 0, f"no clean exit: {done}\n{s.vt.full_text()}"
    left = [p.name for p in (root / "tmp").rglob("*") if p.is_file()]
    assert not left, left
    print("[PASS] OC3. alone in its root: the language, a pane, a copy, an archive")


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="duop_oc_") as d:
        t = Path(d).resolve()
        arches = ["amd64"] + (["arm64"] if shutil.which("aarch64-linux-gnu-ld") and shutil.which("clang") else [])
        with ThreadPoolExecutor(2) as pool:
            roots = dict(zip(arches, pool.map(lambda a: build(t, a), arches)))
        print(f"[PASS] OC1. the root of the image for {', '.join(arches)}: {(roots['amd64'] / 'duop').stat().st_size} bytes of binary and its data files")
        test_dockerfile(t)
        test_run(t, roots["amd64"])
        if "arm64" in roots and shutil.which("qemu-aarch64"):
            out = subprocess.run(["qemu-aarch64", str(roots["arm64"] / "duop"), "--version"], capture_output=True, text=True, check=True).stdout
            assert f"v{VERSION}" in out, out
            print("[PASS] OC4. arm64 answers")
    print("ALL OCI IMAGE TESTS PASSED.")


if __name__ == "__main__":
    main()
