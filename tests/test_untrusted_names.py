#!/usr/bin/env python3
"""Names that come from elsewhere (an archive, a download) must neither command the terminal nor lead out of a folder.

UN1 a chain of links in an archive does not leave the folder it is unpacked into; good links are made
UN2 `duop l` and `duop x` print the names of an archive without control characters and without signs that turn the text or hide in it
UN3 no control character and no sign that turns the direction of the text goes from a name to the terminal, in the panes, Alt+P, F2 and F3
UN4 the package duop-inspect cleans the names it prints
UN5 install.sh says that it failed when it could not write
"""

import io
import os
import pty
import shutil
import subprocess
import sys
import tarfile
import tempfile

import pty_session
from test_undo_ui import BINARY, Duop, write

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSI_C1, RTL = "\u009b31m", "\u202e"
JOINED = "e\u0301-\u0645\u06cc\u200c\u062e\u0648-\u2764\ufe0f\u200d"                       # an accent, a Persian word and an emoji need theirs


def tar(path: str, members: list[tuple[str, bytes, str]]) -> None:
    with tarfile.open(path, "w") as t:
        for name, kind, target in members:
            ti = tarfile.TarInfo(name)
            ti.type, ti.linkname, ti.mode = kind, target, 0o755
            t.addfile(ti, io.BytesIO())


def test_link_chain(tmp: str) -> None:
    link, folder = tarfile.SYMTYPE, tarfile.DIRTYPE
    write(f"{tmp}/secret", "x")
    good = {"a/b/up": "../..", "a/f": "b/x", "c": "a/b", "a/b/d": "../../c/x", "loop": "loop"}
    bad = {"esc": "a/b/up/../secret", "a/esc2": "b/../../../secret", "esc3": "c/../../..", "out": "../secret", "abs": "/etc", "a/out": "../../secret"}
    tar(f"{tmp}/x.tar", [("a", folder, ""), ("a/b", folder, "")] + [(n, link, t) for n, t in {**good, **bad}.items()])
    res = subprocess.run([BINARY, "x", f"{tmp}/x.tar", f"{tmp}/out"], capture_output=True, text=True, timeout=30)
    assert res.returncode == 1 and f"Skipped: {len(bad)}" in res.stdout, res.stdout + res.stderr
    for name, target in good.items():
        assert os.readlink(f"{tmp}/out/{name}") == target, name
    for name in bad:
        assert not os.path.lexists(f"{tmp}/out/{name}"), name
    print("[PASS] UN1. no link of an archive leads out of the folder, also not through another one")


def on_terminal(*args: str) -> bytes:
    master, slave = pty.openpty()
    try:
        subprocess.run([BINARY, *args], stdout=slave, stderr=slave, timeout=30, check=False)
        return os.read(master, 65536)
    finally:
        os.close(master)
        os.close(slave)


def test_command_line(tmp: str) -> None:
    tar(f"{tmp}/e.tar", [("n\x1b]0;T\x07\x7f" + CSI_C1 + "-їжак-漢", tarfile.REGTYPE, ""), ("ln", tarfile.SYMTYPE, "a\x1b[2Jb"), ("../\x1b]0;S\x07up", tarfile.REGTYPE, ""),
                            (f"photo_{RTL}gpj.exe", tarfile.REGTYPE, ""), ("ze\u200bro\ufeff", tarfile.REGTYPE, ""), (f"../{RTL}up", tarfile.REGTYPE, ""), (JOINED, tarfile.REGTYPE, "")])
    listed, unpacked = on_terminal("l", f"{tmp}/e.tar"), on_terminal("x", f"{tmp}/e.tar", f"{tmp}/out")
    for out in (listed, unpacked):
        assert b"\x1b" not in out and b"\x07" not in out and CSI_C1[0].encode() not in out and RTL.encode() not in out and "\u200b".encode() not in out, out
    assert all(n.encode() in listed for n in ("photo_?gpj.exe", "ze?ro?", JOINED)), listed
    assert "n?]0;T???31m-їжак-漢".encode() in listed and b"-> a?[2Jb" in listed, listed
    assert "up" in unpacked.decode(), unpacked
    print("[PASS] UN2. duop l and duop x print clean names, letters of other alphabets stay")


def test_screen(tmp: str) -> None:
    raw = bytearray()
    feed = pty_session.VirtualTerminal.feed

    def spy(self, data: bytes):
        raw.extend(data)
        return feed(self, data)

    pty_session.VirtualTerminal.feed = spy
    try:
        with Duop(tmp) as d:
            write(f"{d.l}/a{CSI_C1}X", f"text {CSI_C1} {RTL}\n")
            write(f"{d.l}/photo_{RTL}gpj.exe", "x")
            write(f"{d.l}/zero\u200b\u200bwidth\ufeff", "x")
            d.seen("photo_gpj.exe")
            d.seen("zerowidth")
            for key in (b"\x1b[H\x1b[B", b"\x1b[12~", b"\x1b", b"\x1b[13~", b"\x1b", b"\x1bp", b"a", b"\x7fgpj", b"\x1b"):
                d.s.send(key, wait=0.35)
    finally:
        pty_session.VirtualTerminal.feed = feed
    for sign in (CSI_C1[0], RTL, "\u200b", "\ufeff"):
        assert sign.encode() not in raw, f"U+{ord(sign):04X} reached the terminal"
    print("[PASS] UN3. panes, F2, F3 and Alt+P keep control characters and turned text away from the terminal")


def test_inspect(tmp: str) -> None:
    name = f"n\x1b]0;T\x07{CSI_C1}{RTL}ї"
    write(f"{tmp}/{name}", "x")
    os.symlink(name, f"{tmp}/ln")
    for path in (name, "ln"):
        res = subprocess.run([sys.executable, f"{ROOT}/packages/duop-inspect/duop-inspect", f"{tmp}/{path}"], input="\n", capture_output=True, text=True,
                             timeout=60, env={**os.environ, "PYTHONIOENCODING": "utf-8"}, check=False)
        assert "n?]0;T??31m?ї" in res.stdout and not any(c in res.stdout for c in ("\x1b]", "\x07", CSI_C1[0], RTL)), res.stdout
    print("[PASS] UN4. duop-inspect prints clean names")


def test_installer(tmp: str) -> None:
    os.makedirs(f"{tmp}/rel/duop-x/scripts")
    for n in ("lang", "layouts"):
        shutil.copytree(f"{ROOT}/{n}", f"{tmp}/rel/duop-x/{n}")
    shutil.copy(BINARY, f"{tmp}/rel/duop-x/duop")
    asset = f"duop-linux-{'aarch64' if os.uname().machine in ('aarch64', 'arm64') else 'x86_64'}.tar.gz"
    subprocess.run(f"tar czf {asset} duop-x && sha256sum {asset} > SHA256SUMS", shell=True, cwd=f"{tmp}/rel", check=True)
    write(f"{tmp}/bin/sudo", "#!/bin/sh\nexit 1\n")
    os.chmod(f"{tmp}/bin/sudo", 0o755)
    write(f"{tmp}/file", "")                                           # no folder can be made below a file, not even by root

    def install(prefix: str) -> subprocess.CompletedProcess:
        env = {"PATH": f"{tmp}/bin:/usr/bin:/bin", "HOME": tmp, "DUOP_RELEASE_URL": f"file://{tmp}/rel", "PREFIX": prefix}
        return subprocess.run(["bash", f"{ROOT}/scripts/install.sh"], capture_output=True, text=True, env=env, timeout=60, check=False)

    good, bad = install(f"{tmp}/p"), install(f"{tmp}/file/p")
    assert good.returncode == 0 and "Installed" in good.stdout and os.access(f"{tmp}/p/bin/duop", os.X_OK), good
    assert bad.returncode and "Installed" not in bad.stdout and "was not installed" in bad.stderr, bad
    with open(f"{tmp}/rel/{asset}", "wb") as f:
        f.write(b"no archive")
    subprocess.run(f"sha256sum {asset} > SHA256SUMS", shell=True, cwd=f"{tmp}/rel", check=True)
    broken = install(f"{tmp}/p")
    assert broken.returncode and "Installed" not in broken.stdout, broken
    print("[PASS] UN5. install.sh ends with an error when nothing was installed")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="duop_un_") as tmp:
        for i, test in enumerate((test_link_chain, test_command_line, test_screen, test_inspect, test_installer), 1):
            os.mkdir(f"{tmp}/un{i}")
            test(f"{tmp}/un{i}")
    print("SUCCESS: names from elsewhere command nothing")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
