#!/usr/bin/env python3
"""The built-in sftp:// against a real sshd: not in `make test`, because it needs one.

    python3 tests/sftp_real.py                              starts /usr/sbin/sshd as this user on 127.0.0.1
    python3 tests/sftp_real.py PORT KEY USER                a server that is already there, with sh, seq and touch;
                                                            more words (folder, file, copies ...) pick the tests

SR1 a folder with 10000 files, links in it, names that are odd;  SR2 a large file, its SHA-256, the speed next to the `sftp` program
SR3 a wrong key, a wrong port and an unknown host key are named;  SR4 the pane: a folder, a file, then the server goes away
SR5 the login on the terminal: an unknown host key, then a key with a passphrase; the connection serves what follows, also after Duop has ended
SR6 the same with a password, when $DUOP_REAL_PASSWORD has the one of the user (a server of containers made for this)
SR8 two folders made alike; the server's sshd dies in the middle of a large file: the next copy goes on, up and down
SR7 copying there and back: 10000 small files and a large one, the speed next to `sftp`; a move; other names and rights; a killed job leaves no half file
"""

import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from ssh_real import DUOP, own_server  # noqa: E402
import test_sftp_write as W  # noqa: E402
import test_sync as S  # noqa: E402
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
    assert len(got) == 10002 and got[b"link"][2:3] == [b"d"] and got[b"dangling"][2:3] != [b"d"], len(got)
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


def versus(mine: list[float], theirs: list[float]) -> str:
    """Here nothing but the processor is the limit, so the share says little about a real line (four cores: about 85 %); the assert finds
    what a real line would feel as well, such as one request at a time. The best of each: a neighbour on the same machine only adds time."""
    me, other = min(mine), min(theirs)
    text = f"{SIZE_MB / me:.0f} MB/s, sftp {SIZE_MB / other:.0f} MB/s ({other / me:.0%})"
    every = " / ".join(" ".join(f"{x:.2f}" for x in some) for some in (mine, theirs))
    assert other / me > 0.5, f"clearly slower than sftp: {text}; seconds: {every}"
    return f"{text}; seconds: {every}"


def test_file(p: Place, d: str) -> None:
    want = p.sh(f"head -c {SIZE_MB}000000 /dev/urandom > {d}/big; sha256sum {d}/big").split()[0]
    mine, theirs = [], []

    def duop(to: Path) -> None:
        to.touch()
        r, took = p.call("READ", f"{p.uri}{d}/big", str(to))
        assert r.returncode == 0, r
        mine.append(took)

    def sftp(to: Path) -> None:
        t0 = time.monotonic()
        subprocess.run([shutil.which("sftp"), *p.opts, "-q", "-P", p.port, "-o", f"ControlPath={p.t}/run/duop-%C", f"{p.user}@127.0.0.1:{d}/big", str(to)],
                       check=True, capture_output=True)
        theirs.append(time.monotonic() - t0)

    with tempfile.TemporaryDirectory(prefix="sr_", dir="/dev/shm") as m:       # Duop flushes the file, sftp does not: a slow disk is not what is measured
        for i in range(6):                                             # each is the first in turn: what comes before a run changes its time
            for get in (duop, sftp)[::1 if i % 2 else -1]:
                get(Path(m) / get.__name__)
            assert hashlib.file_digest((Path(m) / "duop").open("rb"), "sha256").hexdigest() == want
            for get in (duop, sftp):
                (Path(m) / get.__name__).unlink()
    print(f"[PASS] SR2. {SIZE_MB} MB with the right SHA-256: {versus(mine, theirs)}")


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
    ui.wait("text.txt", "big")                                         # the folder itself: a long address loses its beginning in the title
    print("[PASS] SR4. a pane: folder, file, a cut connection is made again")
    os.kill(ui.s.pid, 9)
    os.waitpid(ui.s.pid, 0)


def test_copies(p: Place, d: str) -> None:
    with tempfile.TemporaryDirectory(prefix="sr_", dir="/dev/shm") as m:      # every file is flushed: the disk of this computer is not what is measured
        copies(p, d, Path(m))


def copies(p: Place, d: str, back: Path) -> None:
    exe, here = W.build("x86_64", p.t / "exe"), p.t / "here"
    here.mkdir()

    def job(op: str, src: str, dst: str = "", *what: str, answer: str = "none") -> float:
        t0 = time.monotonic()
        r = subprocess.run([str(exe), answer, "0", op, src, dst, *what], env=p.env, capture_output=True, text=True, timeout=80)
        took = time.monotonic() - t0
        assert r.returncode == 0 and re.fullmatch(r"result 0 skipped 0 asked [01] \n", r.stdout), (op, src, dst, r.stdout, r.stderr)
        return took

    for i in range(10000):
        f = here / f"small/{i // 500}/file {i}"
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_bytes(b"%d\n" % i * (i % 300))
    (here / "small/link").symlink_to("0/file 1")
    with (here / "big").open("wb") as f:
        f.writelines(os.urandom(1_000_000) for _ in range(SIZE_MB))
    want, url = W.tree(here), f"{p.uri}{d}/w"
    with (here / "big").open("rb") as f:
        whole = hashlib.file_digest(f, "sha256").hexdigest()
    p.sh(f"mkdir -p {d}/w")
    up = job("COPY", str(here), url, "small")
    down = job("COPY", url, str(back), "small")
    mine, theirs = [], []
    for i in range(3):
        mine.append(job("COPY", str(here), url, "big", answer="overwrite" if i else "none"))
        t0 = time.monotonic()
        subprocess.run([shutil.which("sftp"), *p.opts, "-q", "-b", "-", "-P", p.port, "-o", f"ControlPath={p.t}/run/duop-%C", f"{p.user}@127.0.0.1"], check=True,
                       capture_output=True, input=f"put -f {here}/big {d}/w/theirs\n".encode())
        theirs.append(time.monotonic() - t0)
    print(f"       10000 files: up {up:.1f} s, down {down:.1f} s; {SIZE_MB} MB up {versus(mine, theirs)}")
    job("MOVE", url, str(back), "big")
    assert W.tree(back) == want and p.sh(f"ls -A {d}/w").split() == ["small", "theirs"]
    job("RENAME", f"{url}/small", f"{url}/other")
    job("CHMOD", f"{url}/theirs", "640")
    job("MKDIR", f"{url}/new")
    job("MOVE", url, f"{url}/new", "other")
    assert p.sh(f"cd {d}/w; ls -A; ls -l theirs | cut -c1-10; ls new/other | wc -l").split() == ["new", "theirs", "-rw-r-----", "21"]
    edit, was = p.t / "edited", p.t / "was"
    p.sh(f"cd {d}/w; printf old > conf; chmod 4750 conf; ln -s conf by_link")
    edit.write_bytes(b"new text")
    was.write_bytes(b"old")
    job("SAVE", f"{url}/by_link", str(edit), str(was))
    assert p.sh(f"cd {d}/w; cat conf; echo; readlink by_link; ls -l conf | cut -c1-10; ls -A").split("\n") == ["new text", "conf", "-rwsr-x---", "by_link", "conf", "new", "theirs", ""]
    r = subprocess.run([str(exe), "none", "0", "SAVE", f"{url}/conf", str(edit), str(was)], env=p.env, capture_output=True, text=True, timeout=30)
    assert r.stdout == "result -121 skipped 0 asked 0 sftp:15:0\n", r
    job("DELETE", url, "", "new", "theirs", "conf", "by_link")
    for i in range(4):
        run = subprocess.Popen([str(exe), "none", "0", "COPY", str(here), url, "big"], env=p.env, stdout=subprocess.DEVNULL, start_new_session=True)
        time.sleep(min(mine) * (0.2 + 0.2 * i))                        # in the middle of it, however fast this machine is
        os.killpg(run.pid, 9)
        run.wait()
        time.sleep(0.2)
        left = p.sh(f"cd {d}/w; ls -A").split()
        if "big" in left:                                              # it was done before the signal: then all of it is there
            assert p.sh(f"sha256sum < {d}/w/big").split()[0] == whole and p.sh(f"rm {d}/w/big") == ""
            left.remove("big")
        assert all(x.startswith(".duop-ovw.") for x in left), left
    print("[PASS] SR7. trees and a large file there and back, a move, names and rights; a kill leaves nothing under the real name")


def test_alike(p: Place, d: str) -> None:
    exe, sync, l, back = W.build("x86_64", p.t / "exe8"), S.build("x86_64", p.t / "sync8"), p.t / "alike", p.t / "back8"
    back.mkdir()
    for i in range(300):
        S.put(l / f"d{i % 7}/f {i}", f"{i}" * i)
    p.sh(f"mkdir -p {d}/s/there; echo there > {d}/s/there/x; echo old > {d}/s/f; touch -d '2001-01-01 00:00:00' {d}/s/f")
    S.put(l / "f", "new")
    os.symlink("f", l / "link")

    def alike(mode: str, by: str = "size") -> list[str]:
        r = subprocess.run([str(sync), str(l), f"{p.uri}{d}/s", by, mode], env=p.env, capture_output=True, text=True, timeout=60)
        assert r.returncode in (0, 1) and not r.stderr, r
        return r.stdout.splitlines()

    assert alike("newer")[-1].startswith("run 0 copied 311 deleted 0 changed 0 failed 0 ") and (l / "there/x").read_text() == "there\n"
    assert alike("-") == alike("-", "bytes") == ["same 303 odd 0"], alike("-")
    (l / "f").unlink()
    assert alike("mirror_right")[-1].startswith("run 0 copied 0 deleted 1 ") and p.sh(f"cd {d}/s; ls").split() == [*(f"d{i}" for i in range(7)), "link", "there"]
    big, size = l / "big", 400 << 20
    with big.open("wb") as f:
        f.writelines(os.urandom(1 << 20) for _ in range(400))
    want = hashlib.sha256(big.read_bytes()).hexdigest()
    p.sh(f"mkdir -p {d}/up")
    for src, dst, seen in ((str(l), f"{p.uri}{d}/up", None), (f"{p.uri}{d}/up", str(back), back)):
        run = subprocess.Popen([str(exe), "none", "0", "COPY", src, dst, "big"], env=p.env, stdout=subprocess.PIPE, text=True)
        have = 0
        while have < 60 << 20:                                                 # then the connection dies
            have = sum(x.stat().st_size for x in seen.glob(".duop*")) if seen else int(p.sh(f"stat -c %s {d}/up/.duop* 2>/dev/null || echo 0"))
            assert run.poll() is None, run.communicate()
        subprocess.run(["pkill", "-9", "-f", f"^{shutil.which('ssh')} .*-i {p.t}/key .*sftp$"], check=True)
        out = run.communicate(timeout=60)[0]
        assert out.startswith("result -121") and "sftp:17:" in out, out
        t0 = time.monotonic()
        r = subprocess.run([str(exe), "none", "0", "COPY", src, dst, "big"], env={**p.env, "XDG_STATE_HOME": p.env.get("XDG_STATE_HOME", "")}, capture_output=True, text=True, timeout=80)
        assert r.stdout == "result 0 skipped 0 asked 0 \n", r
        got = hashlib.sha256((back / "big").read_bytes()).hexdigest() if seen else p.sh(f"sha256sum {d}/up/big").split()[0]
        left = [x.name for x in back.glob(".duop*")] if seen else p.sh(f"cd {d}/up; ls -A").split()
        assert got == want and left in ([], ["big"]), (got, want, left)
        print(f"       cut at {have >> 20} of {size >> 20} MB, the rest took {time.monotonic() - t0:.1f} s")
    print("[PASS] SR8. a folder on a server made alike; a large file goes on where the connection died")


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
    top, server, p, only = Path(tempfile.mkdtemp(prefix="sr_")), None, None, []
    try:
        if sys.argv[1:]:
            port, key, user = sys.argv[1:4]
            only = sys.argv[4:]
        else:
            (top / "srv").mkdir()
            server, port, key = own_server(top / "srv")
            user = subprocess.check_output(["id", "-un"], text=True).strip()
        p = Place(top, port, key, user)
        d = p.sh("mktemp -d /tmp/sr_XXXXXX").strip()
        password = os.environ.get("DUOP_REAL_PASSWORD", "")
        for name, test in {"folder": test_folder, "file": test_file, "copies": test_copies, "alike": test_alike, "reasons": lambda p, d: test_reasons(p), "pane": test_pane, "login": test_login,
                           "password": lambda p, d: test_password(p, d, password)}.items():
            if (not only or name in only) and (name != "password" or password):
                test(p, d)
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
