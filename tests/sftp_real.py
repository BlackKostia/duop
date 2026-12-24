#!/usr/bin/env python3
"""The built-in sftp:// against a real sshd: not in `make test`, because it needs one.

    python3 tests/sftp_real.py                              starts /usr/sbin/sshd as this user on 127.0.0.1
    python3 tests/sftp_real.py PORT KEY USER                a server that is already there, with sh, seq and touch

SR1 a folder with 10000 files, links in it, names that are odd;  SR2 a large file, its SHA-256, the speed next to the `sftp` program
SR3 a wrong key, a wrong port and an unknown host key are named;  SR4 the pane: a folder, a file, then the server goes away
SR5 the login on the terminal: an unknown host key, then a key with a passphrase; the connection serves what follows, also after Duop has ended
SR6 the same with a password, when $DUOP_REAL_PASSWORD has the one of the user (a server of containers made for this)
"""

import hashlib
import os
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from ssh_real import DUOP, own_server  # noqa: E402
from test_sftp_login import ASK, Case  # noqa: E402
from test_vfs_ui import DOWN, ENTER, F3, HOME, Ui  # noqa: E402

SIZE_MB = 250


class Place:
    """what Ui wants to know: a folder, and an environment whose `ssh` takes our settings (ssh itself looks into no other home folder)"""

    def __init__(self, top: Path, port: str, key: str, user: str) -> None:
        self.t, self.user, self.exe = top, user, top / "duop-vfs-sftp"
        self.exe.symlink_to(DUOP)
        for d in ("bin", "run", "home"):
            (top / d).mkdir()
        shutil.copy(key, top / "key")
        (top / "key").chmod(0o600)
        self.opts = ["-F", "/dev/null", "-o", f"UserKnownHostsFile={top}/known", "-o", "GlobalKnownHostsFile=/dev/null", "-i", str(top / "key"),
                     "-o", "IdentitiesOnly=yes"]
        scan = subprocess.run(["ssh-keyscan", "-p", port, "127.0.0.1"], capture_output=True, text=True, check=True).stdout
        (top / "known").write_text(scan)
        (top / "bin/ssh").write_text(f"#!/bin/sh\nexec {shutil.which('ssh')} {' '.join(self.opts)} \"$@\"\n")
        (top / "bin/ssh").chmod(0o755)
        self.env = {"PATH": f"{top}/bin:/usr/bin:/bin", "HOME": str(top / "home"), "XDG_RUNTIME_DIR": str(top / "run")}
        self.uri, self.port = f"sftp://{user}@127.0.0.1:{port}", port

    def sh(self, script: str) -> str:
        return subprocess.run([str(self.t / "bin/ssh"), "-p", self.port, f"{self.user}@127.0.0.1", "exec sh -s"], input=script, capture_output=True, text=True, check=True).stdout

    def call(self, *args: str, **env: str) -> tuple[subprocess.CompletedProcess, float]:
        t0 = time.monotonic()
        r = subprocess.run([str(self.exe), *args], env={**self.env, **env}, capture_output=True, stdin=subprocess.DEVNULL, timeout=60)
        return r, time.monotonic() - t0


def names(r: subprocess.CompletedProcess) -> dict[bytes, list[bytes]]:
    assert r.returncode == 0, r.stderr
    return {x.split(b"\t")[0]: x.split(b"\t")[1:] for x in r.stdout.split(b"\n") if x}


def test_folder(p: Place, d: str) -> None:
    p.sh(f"mkdir -p {d}/many {d}/odd {d}/deep; cd {d}/many; seq 1 10000 | sed s,^,file, | xargs touch; ln -s ../odd link; ln -s nowhere dangling\n"
         f"cd ../odd; printf hello > 'a b%41;$(id)'; printf x > \"$(printf 'tab\\there')\"; printf SERVER_TEXT > ../deep/text.txt")
    r, first = p.call("LIST", f"{p.uri}{d}/many")
    got = names(r)
    assert len(got) == 10002 and got[b"link"][2:] == [b"d"] and len(got[b"dangling"]) == 2, len(got)
    r, again = p.call("LIST", f"{p.uri}{d}/many")
    assert names(r) == got
    r, _ = p.call("LIST", f"{p.uri}{d}/odd")
    assert set(names(r)) == {b"a b%2541;$(id)", b"tab%09here"} and names(r)[b"a b%2541;$(id)"][0] == b"5", r
    to = p.t / "odd"
    to.touch()
    assert p.call("READ", f"{p.uri}{d}/odd/a b%2541;$(id)", str(to))[0].returncode == 0 and to.read_bytes() == b"hello"
    r, _ = p.call("LIST", f"{p.uri}/~/")
    home = names(r)
    assert p.sh("ls -A | wc -l").strip() == str(len(home)), home
    print(f"[PASS] SR1. 10002 entries in {first:.2f} s, over the open connection in {again:.2f} s; odd names, the home folder")


def test_file(p: Place, d: str) -> None:
    want = p.sh(f"head -c {SIZE_MB}000000 /dev/urandom > {d}/big; sha256sum {d}/big").split()[0]
    mine, theirs = [], []
    for i in range(5):
        to = p.t / f"big{i}"
        to.touch()
        r, took = p.call("READ", f"{p.uri}{d}/big", str(to))
        assert r.returncode == 0 and hashlib.file_digest(to.open("rb"), "sha256").hexdigest() == want, r
        mine.append(took)
        t0 = time.monotonic()
        subprocess.run([shutil.which("sftp"), *p.opts, "-q", "-P", p.port, "-o", f"ControlPath={p.t}/run/duop-%C", f"{p.user}@127.0.0.1:{d}/big", str(to) + "s"],
                       check=True, capture_output=True)
        theirs.append(time.monotonic() - t0)
        to.unlink()
        Path(f"{to}s").unlink()
    me, other = statistics.median(mine), statistics.median(theirs)
    print(f"[PASS] SR2. {SIZE_MB} MB with the right SHA-256: {SIZE_MB / me:.0f} MB/s, sftp {SIZE_MB / other:.0f} MB/s ({other / me:.0%})")
    assert other / me > 0.8, "clearly slower than sftp (the aim is 90 %, the rest is noise of the measurement)"


def test_reasons(p: Place) -> None:
    def why(uri: str, text: str) -> None:
        r, took = p.call("LIST", uri, XDG_RUNTIME_DIR="")
        assert r.returncode == 1 and text.encode() in r.stderr and took < 12, (text, r)

    why(f"{p.uri}/no such folder", "sftp:1:2")
    why("sftp://127.0.0.1:1/", "Connection refused")
    known, key = (p.t / "known").read_text(), (p.t / "key").read_bytes()
    (p.t / "known").write_text("")
    why(p.uri, "Host key verification failed")
    (p.t / "known").write_text(known)
    (p.t / "key").unlink()
    subprocess.run(["ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-f", str(p.t / "key")], check=True)
    why(p.uri, "Permission denied")
    (p.t / "key").write_bytes(key)
    (p.t / "key.pub").unlink()                                          # ssh would offer this one
    print("[PASS] SR3. no such folder, no server, an unknown host key, a wrong key: each is named")


def test_pane(p: Place, d: str) -> None:
    ui = Ui(p)
    ui.goto(f"{p.uri}{d}/deep")
    ui.wait("text.txt")
    ui.keys(HOME, DOWN, F3)
    ui.wait("SERVER_TEXT")
    ui.keys(b"\x1b")
    ui.wait("text.txt", "SERVER_TEXT")
    ui.keys(HOME, ENTER)
    ui.wait("many")
    for m in subprocess.run(["pgrep", "-f", f"^ssh: {p.t}/run/duop-"], capture_output=True, text=True).stdout.split():
        os.kill(int(m), 9)                                             # the shared connection is cut: the next folder makes a new one
    ui.keys(HOME, DOWN, ENTER)
    ui.wait("sftp://", "big")
    print("[PASS] SR4. a pane: folder, file, a cut connection is made again")
    os.kill(ui.s.pid, 9)
    os.waitpid(ui.s.pid, 0)


class Login(Ui):
    screen = Case.screen


def end_masters(p: Place) -> None:
    for m in subprocess.run(["pgrep", "-f", f"^ssh: {p.t}/run/duop-"], capture_output=True, text=True).stdout.split():
        os.kill(int(m), 15)
    time.sleep(0.3)


def test_login(p: Place, d: str) -> None:
    end_masters(p)
    known, key = (p.t / "known").read_text(), (p.t / "key").read_bytes()
    (p.t / "known").write_text("")
    subprocess.run(["ssh-keygen", "-q", "-p", "-P", "", "-N", "open sesame", "-f", str(p.t / "key")], check=True, capture_output=True)
    ui = Login(p)
    ui.goto(f"{p.uri}{d}/deep")
    ui.wait(ASK)
    ui.keys(ENTER)
    ui.wait("(yes/no")
    ui.keys(b"yes\n")
    ui.wait("Enter passphrase")
    ui.keys(b"open sesame\n")
    ui.wait("text.txt", ASK)
    ui.keys(HOME, DOWN, F3)
    ui.wait("SERVER_TEXT")
    assert (p.t / "known").read_text(), "ssh did not keep the key of the host"
    os.kill(ui.s.pid, 15)
    os.waitpid(ui.s.pid, 0)
    assert names(p.call("LIST", f"{p.uri}{d}/deep")[0]).keys() == {b"text.txt"}
    end_masters(p)
    r, _ = p.call("LIST", f"{p.uri}{d}/deep")
    assert r.returncode == 1 and r.stderr.startswith(b"sftp:11:") and b"Permission denied" in r.stderr, r
    (p.t / "known").write_text(known)
    (p.t / "key").write_bytes(key)
    print("[PASS] SR5. ssh asks about the host key and the passphrase, then the connection serves everybody")


def test_password(p: Place, d: str, password: str) -> None:
    end_masters(p)
    key = (p.t / "key").read_bytes()
    (p.t / "key").unlink()
    ui = Login(p)
    for word, then in (("wrong", "Permission denied, please try again"), (password, "text.txt")):
        if word == "wrong":
            ui.goto(f"{p.uri}{d}/deep")
            ui.wait(ASK)
            ui.keys(ENTER)
            ui.wait("password:")
        ui.keys(word.encode() + b"\n")
        ui.wait(then, ASK)
    os.kill(ui.s.pid, 15)
    os.waitpid(ui.s.pid, 0)
    (p.t / "key").write_bytes(key)
    (p.t / "key").chmod(0o600)
    print("[PASS] SR6. a wrong password, then the right one")


def main() -> None:
    top, server, p = Path(tempfile.mkdtemp(prefix="sr_")), None, None
    try:
        if sys.argv[1:]:
            port, key, user = sys.argv[1:4]
        else:
            (top / "srv").mkdir()
            server, port, key = own_server(top / "srv")
            user = subprocess.check_output(["id", "-un"], text=True).strip()
        p = Place(top, port, key, user)
        d = p.sh("mktemp -d /tmp/sr_XXXXXX").strip()
        test_folder(p, d)
        test_file(p, d)
        test_reasons(p)
        test_pane(p, d)
        test_login(p, d)
        if os.environ.get("DUOP_REAL_PASSWORD"):
            test_password(p, d, os.environ["DUOP_REAL_PASSWORD"])
        p.sh(f"rm -rf {d}")
        print("ALL REAL SFTP TESTS PASSED.")
    finally:
        if p:
            subprocess.run(["pkill", "-f", f"^ssh: {top}/run/duop-"])
        if server:
            server.terminate()
            server.wait()
        shutil.rmtree(top, ignore_errors=True)


if __name__ == "__main__":
    main()
