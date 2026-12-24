#!/usr/bin/env python3
"""Files for the package managers.

PK1 the AUR and Homebrew files name one version, with one real SHA-256, and no version newer than VERSION
PK2 scripts/release_checksums.sh writes version and sum into both files; a foreign or broken archive changes nothing
PK3 every way to install brings the same data files (layouts, languages) and builds without -Werror
PK4 gcc >= 15: a char array filled without a NUL says so (DUOP_NOT_STR)
PK5 the container checks are valid shell and are run by CI
"""

import hashlib
import io
import re
import shutil
import subprocess
import tarfile
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PKGBUILD, SRCINFO, FORMULA = "packaging/aur/PKGBUILD", "packaging/aur/.SRCINFO", "Formula/duop.rb"


def named(root: Path) -> tuple[str, str]:
    """the version and the sum, equal in both files"""
    aur, brew = (root / PKGBUILD).read_text(), (root / FORMULA).read_text()
    a = (re.search(r"^pkgver=(\S+)$", aur, re.M)[1], re.search(r"^sha256sums=\('([0-9a-f]{64})'\)$", aur, re.M)[1])
    b = (re.search(r'^  url ".*/tags/v([\d.]+)\.tar\.gz"$', brew, re.M)[1], re.search(r'^  sha256 "([0-9a-f]{64})"$', brew, re.M)[1])
    info = dict(line.strip().split(" = ", 1) for line in (root / SRCINFO).read_text().splitlines() if " = " in line)
    assert a == b == (info["pkgver"], info["sha256sums"]), (a, b, info)
    assert info["source"].startswith(f"duop-{a[0]}.tar.gz::") and info["source"].endswith(f"/v{a[0]}.tar.gz"), info["source"]
    return a


def test_named() -> None:
    ver, _ = named(ROOT)
    now = (ROOT / "VERSION").read_text().strip()
    assert [int(x) for x in ver.split(".")] <= [int(x) for x in now.split(".")], (ver, now)
    print(f"[PASS] PK1. AUR and Homebrew name v{ver} with the same SHA-256")


def archive(path: Path, top: str, version: str) -> str:
    with tarfile.open(path, "w:gz") as t:
        info = tarfile.TarInfo(f"{top}/VERSION")
        info.size = len(version) + 1
        t.addfile(info, io.BytesIO(version.encode() + b"\n"))
    return hashlib.sha256(path.read_bytes()).hexdigest()


def test_script() -> None:
    with tempfile.TemporaryDirectory() as d:
        r = Path(d) / "repo"
        for f in (PKGBUILD, SRCINFO, FORMULA, "scripts/release_checksums.sh"):
            (r / f).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(ROOT / f, r / f)
        (r / "VERSION").write_text("9.8.7\n")

        def state() -> list[bytes]:
            return [(r / f).read_bytes() for f in (PKGBUILD, SRCINFO, FORMULA)]

        before = state()

        def run(name: str) -> int:
            return subprocess.run(["bash", "repo/scripts/release_checksums.sh", name], cwd=d, capture_output=True).returncode

        archive(Path(d) / "old.tgz", "duop-9.8.6", "9.8.6")
        archive(Path(d) / "lie.tgz", "duop-9.8.7", "9.8.6")
        (Path(d) / "page.tgz").write_text("<html>404</html>")
        for bad in ("old.tgz", "lie.tgz", "page.tgz", "missing.tgz"):
            assert run(bad) != 0, bad
            assert state() == before, bad
        want = archive(Path(d) / "good.tgz", "duop-9.8.7", "9.8.7")
        assert run("good.tgz") == 0
        assert named(r) == ("9.8.7", want)
        assert subprocess.run(["bash", "-n", str(r / PKGBUILD)]).returncode == 0
    print("[PASS] PK2. release_checksums.sh writes all files, or none")


def test_same_files() -> None:
    deb = "packaging/deb/build-deb.sh"
    for f in (PKGBUILD, FORMULA, "flake.nix", deb, "scripts/make_dist.sh"):
        text = (ROOT / f).read_text()
        for need in ("layouts/*.layout", "lang/*.lang", "duop-cd.sh"):
            assert need in text, (f, need)
    for f in (PKGBUILD, FORMULA, "flake.nix", deb):
        for line in (ROOT / f).read_text().splitlines():
            if re.search(r'\bmake"?,? "?release', line):
                assert "WERROR=" in line, (f, line)
    print("[PASS] PK3. every package has the same files and does not stop at a new warning")


def test_full_arrays() -> None:
    bad = []
    for p in sorted((ROOT / "src").rglob("*.c")):
        for m in re.finditer(r'\bchar \w+\[(\d+)\]\s*=\s*"((?:[^"\\]|\\.)*)";', p.read_text()):
            size = len(re.sub(r"\\(x[0-9a-fA-F]{1,2}|[0-7]{1,3}|.)", "?", m[2]))
            if size >= int(m[1]):
                bad.append(f"{p.relative_to(ROOT)}: {m[0]}")
    assert not bad, "gcc >= 15 refuses these without DUOP_NOT_STR:\n" + "\n".join(bad)
    print("[PASS] PK4. char arrays without a NUL are marked")


def test_checks() -> None:
    ci = (ROOT / ".github/workflows/ci.yml").read_text()
    for name, shell in (("deb.sh", "bash"), ("arch.sh", "bash"), ("nix.sh", "sh")):
        p = ROOT / "packaging/check" / name
        assert subprocess.run([shell, "-n", str(p)]).returncode == 0, name
        assert f"{shell} /src/packaging/check/{name}" in ci, name
    print("[PASS] PK5. the container checks are run by CI")


def main() -> None:
    test_named()
    test_script()
    test_same_files()
    test_full_arrays()
    test_checks()
    print("ALL PACKAGING TESTS PASSED.")


if __name__ == "__main__":
    main()
