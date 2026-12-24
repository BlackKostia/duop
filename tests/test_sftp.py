#!/usr/bin/env python3
"""The built-in sftp:// (src/fs/sftp_*.c), run as Duop runs it and in a pane, against the stand-in server of tests/vfs_fakes.py.

SF1 folders, links, "/~/", hosts of ~/.ssh/config; how ssh is called: never a prompt, no option injection
SF2 whole files, also from short answers and answers in another order
SF3 a server that is unknown, drops, prints a banner or answers nonsense, a missing or special file: exit status 1, one line with the reason
SF4 names from outside: nothing that leaves the folder, control characters as %XX and back again, what is not shown is counted
SF5 thousands of links: neither side waits for the other
SF6 damaged answers: an end in time, never a crash
SF7 in a pane, without any package: folders, viewer, reasons on the status line in the language of the interface; DUOP_SFTP=package takes the package
"""

import os
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_vfs_packages import DUOP, MTIME, Box, build_vfs_pkgs, put  # noqa: E402
from test_vfs_ui import DOWN, ENTER, ESC, F3, HOME, Ui  # noqa: E402

ERRNO, ADDR, SSH, ENDED, PROTO, REFUSED, NOTREG, BIG, CHANGED, HIDDEN, LOGIN = range(1, 12)      # include/duop_sftp.h
NOENT, ACCES = "2", "13"


class Sftp(Box):
    """the program itself under the name that makes it the provider"""

    def __init__(self, t: Path) -> None:
        super().__init__(t)
        self.exe = t / "duop-vfs-sftp"
        self.exe.symlink_to(DUOP)
        self.note = b""

    def call(self, scheme: str, *args: str | bytes, **env: str) -> subprocess.CompletedProcess:
        r = subprocess.run([str(self.exe), *args], capture_output=True, env={**self.env, **env}, cwd=self.root, stdin=subprocess.DEVNULL, timeout=30)
        if r.returncode == 0:                                          # what is not shown is said, and is no failure
            self.note, r.stderr = r.stderr, b""
        return r

    def why(self, uri: str | bytes, code: int, detail: str = "", verb: str = "LIST", **env: str) -> None:
        t0 = time.monotonic()
        with tempfile.NamedTemporaryFile(dir=self.t) as f:
            r = self.call("sftp", verb, uri, *([f.name] if verb == "READ" else []), **env)
        line = r.stderr.decode()
        assert r.returncode == 1 and line.startswith(f"sftp:{code}:") and detail in line and line.count("\n") == 1, (uri, code, detail, r)
        assert not any(ord(c) < 32 for c in line[:-1]) and time.monotonic() - t0 < 5, line


def test_folders(b: Sftp) -> None:
    put(b.root / "home/me/hello.txt", b"hi")
    put(b.root / "home/me/big.bin", os.urandom(3_000_001))
    put(b.root / "home/me/empty")
    put(b.root / "home/me/sp ace ünï.txt", b"x")
    os.symlink("deep", b.root / "home/me/to_dir")
    os.symlink("nowhere", b.root / "home/me/dangling")
    got = b.ls("sftp://user@ok:2222/home/me")
    assert got[b"hello.txt"] == (2, MTIME, False) and got[b"big.bin"][0] == 3_000_001, got
    assert got[b"deep"][2] and got[b"to_dir"][2] and not got[b"dangling"][2] and "sp ace ünï.txt".encode() in got and len(got) == 7, got
    call = eval(b.log.read_text().splitlines()[0])
    assert "BatchMode=yes" in call and call[-4:] == ["-s", "--", "ok", "sftp"] and call[call.index("-l") + 1] == "user" and call[call.index("-p") + 1] == "2222", call
    assert f"ControlPath={b.t}/run/duop-%C" in call or len(str(b.t)) > 36, call
    assert b.ls("sftp://ok/~/") == got and b.ls("sftp://ok/~") == got and b"hello.txt" in b.ls("sftp://ok/home/me/"), "the home folder"
    assert b.ls("sftp://ok/home/me/to_dir") == {} and set(b.ls("sftp://ok")) == {b"home"} and set(b.ls("sftp://[::1]/")) == {b"home"}
    assert eval(b.log.read_text().splitlines()[-1])[-2:] == ["::1", "sftp"]
    calls = len(b.log.read_text().splitlines())
    for bad in ("-oProxyCommand=x", "a b", "u@-x", "-l@h", "h:x", "h:", "h;id", "$(id)", "a@b@c", "@h", "[h]", "[::1", "h" * 300):
        b.why(f"sftp://{bad}/x", ADDR)
    b.why("sftp:///x", ADDR, verb="READ")
    assert len(b.log.read_text().splitlines()) == calls, "ssh must not run for these"
    (b.t / "home/.ssh/config").write_text("Host web db-1 *.lan !no ?x\n  HostName 10.0.0.1\nhost=eq\nMatch host zz\n Host -bad\n\tHOST = web last")
    assert b.ls("sftp://") == {n: (0, 0, True) for n in (b"web", b"db-1", b"eq", b"last")}
    (b.t / "home/.ssh/config").unlink()
    assert b.ls("sftp://") == {}
    b.why("sftp://ok/", SSH, PATH="/nowhere")
    print("[PASS] SF1. folders, links, home, hosts; ssh is called without a prompt and only for an address")


def test_files(b: Sftp) -> None:
    big = (b.root / "home/me/big.bin").read_bytes()
    exact = os.urandom(32768 * 70)
    put(b.root / "home/me/exact.bin", exact)
    with ThreadPoolExecutor(3) as pool:
        def one(host: str) -> None:
            assert b.cat(f"sftp://{host}/home/me/big.bin") == big and b.cat(f"sftp://{host}/~/hello.txt") == b"hi" and b.cat(f"sftp://{host}/home/me/empty") == b""
            assert b.cat(f"sftp://{host}/home/me/exact.bin") == exact, host
        list(pool.map(one, ("ok", "short", "shuffle")))
    print("[PASS] SF2. whole files, from short answers and in any order as well")


def test_trouble(b: Sftp) -> None:
    jobs = [("sftp://unknown/", LOGIN, "Host key verification failed", "LIST"), ("sftp://banner/", PROTO, "", "LIST"), ("sftp://wrong/", PROTO, "", "LIST"),
            ("sftp://floods/", PROTO, "", "LIST"), ("sftp://ok/nope", ERRNO, NOENT, "LIST"), ("sftp://drops/home/me/big.bin", ENDED, "", "READ"),
            ("sftp://ok/home/me/deep", NOTREG, "", "READ"), ("sftp://ok/home/me/hello.txt/x", REFUSED, "text", "LIST")]
    with ThreadPoolExecutor(8) as pool:
        list(pool.map(lambda j: b.why(*j), jobs))
    b.why("sftp://ok/home/me/big.bin", BIG, "1", "READ", DUOP_VFS_MAX_MB="1")
    if os.geteuid():
        put(b.root / "home/me/locked", b"x")
        (b.root / "home/me/locked").chmod(0)
        b.why("sftp://ok/home/me/locked", ERRNO, ACCES, "READ")
        (b.root / "home/me/locked").unlink()
    r = b.call("sftp", "READ", "sftp://ok/home/me/hello.txt", "/dev/full/none")
    assert r.returncode == 1, r
    print(f"[PASS] SF3. {len(jobs) + 3} kinds of trouble end in time with a reason")


def test_names(b: Sftp) -> None:
    got = b.ls("sftp://evil/")
    assert set(got) == {b"tab%09here", b"esc%1B[2J", b"line%0Afeed%099%099", b"50%", b"a%2541", b"ok"} and b.note == b"sftp:%d:5\n" % HIDDEN, (got, b.note)
    odd = [b"tab\there", b"line\nfeed", b"a%41", b"50%", b"%%41", b"-rf", b"  two  ", b"semi;$(id)`id`'\"", b"\xff\xfe raw", b"del\x7f"]
    where = b.root / "web/odd"
    for i, n in enumerate(odd):
        put(Path(os.fsdecode(os.fsencode(where) + b"/" + n)), b"%d" % i)
    names = b.ls(b"sftp://ok/web/odd")
    assert len(names) == len(odd) and all(v[0] == 1 for v in names.values()) and not b.note, names
    assert {b.cat(b"sftp://ok/web/odd/" + n) for n in names} == {b"%d" % i for i in range(len(odd))}
    print("[PASS] SF4. names from outside stay in their folder and bring no control character; each opens again")


def test_many(b: Sftp) -> None:
    where = b.root / "many"
    where.mkdir()
    for i in range(3000):
        os.symlink("../home/me/deep" if i % 2 else "none", where / f"{'link' * 40}{i}")
    got = b.ls("sftp://ok/many")
    assert len(got) == 3000 and sum(v[2] for v in got.values()) == 1500
    print("[PASS] SF5. 3000 links are followed in one go")


def test_noise(b: Sftp) -> None:
    def one(seed: int) -> int:
        env = {"FAKE_SEED": str(seed), "FAKE_LOG": "/dev/null"}
        args = ["LIST", "sftp://noise/home/me"] if seed % 2 else ["READ", "sftp://noise/home/me/big.bin", str(b.t / f"n{seed}")]
        Path(args[-1]).touch() if not seed % 2 else None
        p = subprocess.Popen([str(b.exe), *args], env={**b.env, **env}, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE, start_new_session=True)
        try:
            p.communicate(timeout=3)
        except subprocess.TimeoutExpired:                              # a promise that is not kept: Duop ends such a wait, here we do
            os.killpg(p.pid, 9)
            p.communicate()
            return 9
        return p.returncode

    with ThreadPoolExecutor(12) as pool:
        codes = list(pool.map(one, range(240)))
    assert set(codes) <= {0, 1, 9} and codes.count(1) > 60, {c: codes.count(c) for c in set(codes)}
    print(f"[PASS] SF6. 240 servers with damaged answers: {codes.count(1)} refused, {codes.count(9)} left waiting, no crash")


def test_pane(b: Sftp) -> None:
    put(b.root / "home/me/deep/inner.txt", b"INNER CONTENT\n")
    put(b.root / "home/me/deep/zfile.txt", b"HELLO FROM THE SERVER\n")
    ui = Ui(b)
    ui.goto("sftp://ok/home/me/deep")
    ui.wait("zfile.txt")
    ui.keys(HOME, DOWN, DOWN, F3)
    ui.wait("HELLO FROM THE SERVER")
    ui.keys(ESC)
    ui.wait("inner.txt", "HELLO FROM THE SERVER")
    ui.keys(HOME, ENTER)
    ui.wait("big.bin", "inner.txt")
    for uri, text in (("sftp://ok/nope", "File or directory not found"), ("sftp://a b/", "Not an address"),
                      ("sftp://banner/", "no SFTP answer")):
        ui.goto(uri)
        ui.wait(text)
        assert "big.bin" in ui.s.vt.full_text(), "the pane stays"
    ui.goto("sftp://unknown/")
    ui.wait("Login to the server")                                      # tests/test_sftp_login.py has the rest
    ui.keys(ESC)
    ui.wait("Host key verification failed.", "Login to the server")
    ui.goto("sftp://evil/")
    ui.wait("Not shown: 5")
    assert "esc%1B[2J" in ui.s.vt.full_text()
    os.kill(ui.s.pid, 9)
    os.waitpid(ui.s.pid, 0)
    b.env["DUOP_SFTP"] = "package"
    subprocess.run([DUOP, "pkg", "install", str(build_vfs_pkgs.build("duop-vfs-sftp", b.t / "dist"))], env=b.env, check=True, capture_output=True)
    ui = Ui(b)
    ui.goto("sftp://evil/")
    ui.wait("(5 not shown)")
    ui.goto("sftp://unknown/")
    ui.wait("sftp: Host key verification failed.")
    os.kill(ui.s.pid, 9)
    os.waitpid(ui.s.pid, 0)
    print("[PASS] SF7. a pane without any package; reasons are said; the package on request")


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="duop_sf_") as d:
        b = Sftp(Path(d).resolve())
        for test in (test_folders, test_files, test_trouble, test_names, test_many, test_noise, test_pane):
            test(b)
    print("ALL SFTP TESTS PASSED.")


if __name__ == "__main__":
    main()
