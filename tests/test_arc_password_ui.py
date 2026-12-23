#!/usr/bin/env python3
"""The password of an encrypted zip in the UI (src/app/app_secret.c, src/ui/password_dialog.c) and on the command line (src/app/cli_password.c).

PW1 F3 on a member asks; a wrong password asks again and says so, the right one opens it; the next member opens at once; only asterisks on screen
PW2 Alt+F9: asks before anything is written, then unpacks; an empty line unpacks the rest without the encrypted files;  Alt+Shift+F9; Esc
PW3 leaving the archive forgets the password;  an encrypted zip inside a zip asks on Enter;  Ukrainian
PW4 the password is in no file (settings, history, index cache, log), in no command line, and no other program can read Duop's memory
PW6 .7z: F3 asks and opens the file once the worker is done, also from the index cache; encrypted names ask on Enter and are cached nowhere
PW5 the command line: typed unseen, three tries, Ctrl+C;  --password-fd, wrong and unusable descriptors;  without a terminal nothing is asked
"""

import os
import pty
import select
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from par import run_parallel  # noqa: E402
from test_c_arc_7z_aes import craft  # noqa: E402
from test_arc_unpack_ui import ALT_F9, ALT_SHIFT_F9, DOWN, ENTER, ESC, Case, wait_for, wait_until  # noqa: E402
from test_pty import PtySession  # noqa: E402

BINARY = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "duop"))
F3, SECRET = b"\x1bOR", "Tr0ub4dor-xyz"
FILES = {"one.txt": b"first file\n", "two.txt": b"second file\n"}


def make(d: str, name: str = "e.zip", pw: str = SECRET, enc: str = "AES256", plain: bool = False) -> bytes:
    with tempfile.TemporaryDirectory(dir=d) as t:
        for n, b in FILES.items():
            with open(os.path.join(t, n), "wb") as f:
                f.write(b)
        subprocess.run(["7z", "a", "-tzip", f"-p{pw}", f"-mem={enc}", name, *FILES], cwd=t, check=True, capture_output=True)
        if plain:
            with open(os.path.join(t, "zopen.txt"), "w") as f:
                f.write("open\n")
            subprocess.run(["7z", "a", "-tzip", name, "zopen.txt"], cwd=t, check=True, capture_output=True)
        with open(os.path.join(t, name), "rb") as f:
            return f.read()


def gone(c: Case, text: str) -> None:
    wait_until(lambda: (c.sess.drain(0.05), text not in c.sess.vt.full_text())[1], f"{text!r} still shown")


def give(c: Case, pw: str, wait: str) -> None:
    c.keys(pw.encode(), wait=0.1)
    text = c.sess.vt.full_text()
    assert pw not in text and "*" * len(pw) in text, text
    c.keys(ENTER)
    wait_for(c.sess, wait)


def test_view(tmp: str) -> None:
    for enc in ("AES256", "ZipCrypto"):
        c = Case({"e.zip": make(tmp, enc=enc)})
        try:
            c.keys(DOWN, ENTER)
            wait_for(c.sess, "two.txt")
            c.keys(DOWN, F3)
            wait_for(c.sess, "Encrypted Archive")
            assert "e.zip" in c.sess.vt.full_text()
            c.keys(b"wrong-one", ENTER)
            wait_for(c.sess, "does not fit")
            give(c, SECRET, "first file")
            assert os.stat(f"/proc/{c.sess.pid}/environ").st_uid == 0 or os.getuid() == 0, "the memory of the process can still be read"
            try:
                with open(f"/proc/{c.sess.pid}/mem", "rb"):
                    assert os.getuid() == 0, "the memory of the process can still be read"
            except PermissionError:
                pass
            c.keys(ESC, wait=0.3)
            c.keys(DOWN, F3)
            wait_for(c.sess, "second file")                            # not asked again
            c.keys(ESC, wait=0.3)
            c.keys(b"\x1b[H", ENTER, wait=0.3)                         # out of the archive: forgotten
            wait_for(c.sess, "e.zip")
            c.keys(b"\x1b[H", DOWN, ENTER)
            wait_for(c.sess, "two.txt")
            c.keys(DOWN, F3)
            wait_for(c.sess, "Encrypted Archive")
            assert "does not fit" not in c.sess.vt.full_text()
            no_trace(c)
        finally:
            c.close()


def no_trace(c: Case) -> None:
    seen = 0
    for root in (c.tmp, f"/tmp/duop-{os.getuid()}-{c.sess.pid}"):
        for d, _, names in os.walk(root):
            for n in names:
                with open(os.path.join(d, n), "rb") as f:
                    data = f.read()
                seen += 1
                assert SECRET.encode() not in data, f"the password is in {d}/{n}"
    assert seen, "nothing was searched"
    with open(f"/proc/{c.sess.pid}/cmdline", "rb") as f:
        assert SECRET.encode() not in f.read()


def arrived(c: Case, sub: str = "") -> list[str]:
    d = os.path.join(c.right, sub)
    return sorted(os.listdir(d)) if os.path.isdir(d) else []


def test_unpack(tmp: str) -> None:
    c = Case({"e.zip": make(tmp, plain=True)})
    try:
        c.keys(DOWN, ALT_SHIFT_F9)
        wait_for(c.sess, "Encrypted Archive")
        assert "Leave it empty" in c.sess.vt.full_text()
        give(c, SECRET, "Archive is OK")
        c.keys(ALT_F9)                                                 # nothing needed the password any more
        wait_for(c.sess, "Unpack")
        c.keys(ENTER)
        wait_for(c.sess, "Encrypted Archive")
        assert arrived(c) == [], "written before the password was given"
        c.keys(ESC, wait=0.3)
        assert arrived(c) == []
        c.keys(ALT_F9, ENTER)
        wait_for(c.sess, "Encrypted Archive")
        c.keys(ENTER)                                                  # empty: the rest
        wait_until(lambda: arrived(c, "e") == ["zopen.txt"], "the plain file")
        wait_for(c.sess, "2 member(s)")
        c.keys(ALT_F9, ENTER)
        wait_for(c.sess, "Encrypted Archive")
        c.keys(b"nope", ENTER)
        wait_for(c.sess, "does not fit")
        c.keys(SECRET.encode(), ENTER)
        wait_for(c.sess, "File Conflict")                              # zopen.txt is there already
        c.keys(b"s", wait=0.3)
        wait_until(lambda: arrived(c, "e") == ["one.txt", "two.txt", "zopen.txt"], "all files")
        with open(os.path.join(c.right, "e/two.txt"), "rb") as f:
            assert f.read() == FILES["two.txt"]
        no_trace(c)
    finally:
        c.close()


def test_nested(tmp: str) -> None:
    inner = make(tmp, "in.zip", pw="inner-pw")
    with tempfile.TemporaryDirectory(dir=tmp) as t:
        with open(os.path.join(t, "in.zip"), "wb") as f:
            f.write(inner)
        subprocess.run(["7z", "a", "-tzip", f"-p{SECRET}", "-mem=AES128", "out.zip", "in.zip"], cwd=t, check=True, capture_output=True)
        with open(os.path.join(t, "out.zip"), "rb") as f:
            c = Case({"out.zip": f.read()})
    try:
        c.keys(DOWN, ENTER)
        wait_for(c.sess, "in.zip")
        c.keys(DOWN, ENTER)
        wait_for(c.sess, "Encrypted Archive")
        give(c, SECRET, "one.txt")
        c.keys(DOWN, F3)
        wait_for(c.sess, "does not fit")                               # the inner archive has another one
        give(c, "inner-pw", "first file")
    finally:
        c.close()


def make7(d: str, *opts: str, big: bool = False) -> bytes:
    with tempfile.TemporaryDirectory(dir=d) as t:
        for n, b in {**FILES, "zz.bin": bytes(3 << 20)}.items():
            with open(os.path.join(t, n), "wb") as f:
                f.write(b)
        if big:                                                        # readable data, enough for the index cache
            subprocess.run(["7z", "a", "s.7z", "zz.bin"], cwd=t, check=True, capture_output=True)
        subprocess.run(["7z", "a", f"-p{SECRET}", *opts, "s.7z", *FILES], cwd=t, check=True, capture_output=True)
        with open(os.path.join(t, "s.7z"), "rb") as f:
            return f.read()


def test_7z(tmp: str, big: bool) -> None:
    c = Case({"s.7z": make7(tmp, big=big)})
    try:
        for lap in range(2):                                           # big: the second time from the index cache
            c.keys(DOWN, ENTER)
            wait_for(c.sess, "two.txt")                                # the names are readable
            assert "Encrypted Archive" not in c.sess.vt.full_text()
            c.keys(DOWN, F3)
            wait_for(c.sess, "Encrypted Archive")
            c.keys(b"wrong-one", ENTER)
            wait_for(c.sess, "does not fit")
            give(c, SECRET, "first file")                              # no second key press
            c.keys(ESC, wait=0.3)
            c.keys(DOWN, F3)
            wait_for(c.sess, "second file")
            c.keys(ESC, wait=0.3)
            c.keys(b"\x1b[H", ENTER, wait=0.3)
            wait_for(c.sess, "s.7z")
            c.keys(b"\x1b[H", wait=0.2)
            assert os.path.isdir(os.path.join(c.tmp, "cache/duop/arcidx")) == big, "the index cache"
        c.keys(DOWN, ALT_F9)
        wait_for(c.sess, "Unpack")
        c.keys(ENTER)
        wait_for(c.sess, "Encrypted Archive")
        assert arrived(c) == []
        c.keys(b"nope", ENTER)
        wait_for(c.sess, "does not fit")
        c.keys(SECRET.encode(), ENTER)
        wait_until(lambda: "two.txt" in arrived(c, "s.7z"), "all files")
        no_trace(c)
    finally:
        c.close()


def test_7z_names(tmp: str) -> None:
    c = Case({"s.7z": make7(tmp, "-mhe=on", big=True)})
    try:
        for lap in range(2):
            c.keys(DOWN, ENTER)
            wait_for(c.sess, "Encrypted Archive")
            assert "two.txt" not in c.sess.vt.full_text()
            c.keys(b"wrong-one", ENTER)
            wait_for(c.sess, "does not fit")
            give(c, SECRET, "two.txt")
            c.keys(DOWN, F3)
            wait_for(c.sess, "first file")
            c.keys(ESC, wait=0.3)
            c.keys(b"\x1b[H", ENTER, wait=0.3)
            gone(c, "two.txt")
            c.keys(b"\x1b[H", wait=0.2)
        c.keys(DOWN, ENTER)
        wait_for(c.sess, "Encrypted Archive")
        c.keys(ESC, wait=0.3)
        gone(c, "Encrypted Archive")
        no_trace(c)
        for d, _, names in os.walk(c.tmp):
            for n in names:
                with open(os.path.join(d, n), "rb") as f:
                    assert b"two.txt" not in f.read() or n == "two.txt", f"an encrypted name is in {d}/{n}"
    finally:
        c.close()


def test_7z_names_only(tmp: str) -> None:
    """readable data, encrypted names: they are not cached either"""
    with tempfile.TemporaryDirectory(dir=tmp) as t:
        with open(os.path.join(t, "zz.bin"), "wb") as f:
            f.write(bytes(3 << 20))
        with open(os.path.join(t, "hidden-name"), "wb"):
            pass
        subprocess.run(["7z", "a", "s.7z", "zz.bin"], cwd=t, check=True, capture_output=True)
        subprocess.run(["7z", "a", f"-p{SECRET}", "-mhe=on", "s.7z", "hidden-name"], cwd=t, check=True, capture_output=True)
        with open(os.path.join(t, "s.7z"), "rb") as f:
            c = Case({"s.7z": f.read()})
    try:
        c.keys(DOWN, ENTER)
        wait_for(c.sess, "Encrypted Archive")
        give(c, SECRET, "hidden-name")
        for d, _, names in os.walk(c.tmp):
            for n in names:
                with open(os.path.join(d, n), "rb") as f:
                    assert b"hidden-name" not in f.read(), f"an encrypted name is in {d}/{n}"
    finally:
        c.close()


def test_7z_work(tmp: str) -> None:
    """a key that takes 424 MiB of hashing: the worker does it"""
    long = "long" * 50
    c = Case({"w.7z": craft([b"abc"], long, 20, bytes(16))})
    try:
        c.keys(DOWN, ALT_SHIFT_F9)
        wait_for(c.sess, "Encrypted Archive")
        c.keys(long.encode(), ENTER)
        wait_until(lambda: (c.sess.drain(0.1), "Archive is OK" in c.sess.vt.full_text())[1], "the test of the archive")
    finally:
        c.close()


def test_7z_nested(tmp: str) -> None:
    with tempfile.TemporaryDirectory(dir=tmp) as t:
        for n, opts in (("in.7z", ["-mhe=on"]), ("plain.7z", [])):
            with open(os.path.join(t, n), "wb") as f:
                f.write(make7(tmp, *opts))
        subprocess.run(["7z", "a", "-pouter-pw", "out.7z", "in.7z", "plain.7z"], cwd=t, check=True, capture_output=True)
        with open(os.path.join(t, "out.7z"), "rb") as f:
            c = Case({"out.7z": f.read()})
    try:
        c.keys(DOWN, ENTER)
        wait_for(c.sess, "in.7z")
        c.keys(DOWN, ENTER)
        wait_for(c.sess, "Encrypted Archive")
        give(c, "outer-pw", "does not fit")                            # the outer one is open; the inner one has another
        give(c, SECRET, "one.txt")
        c.keys(DOWN, F3)
        wait_for(c.sess, "first file")
        c.keys(ESC, wait=0.3)
        c.keys(b"\x1b[H", ENTER, wait=0.3)
        gone(c, "one.txt")
        c.keys(b"\x1b[H", DOWN, DOWN, ENTER)
        wait_for(c.sess, "one.txt")
        c.keys(DOWN, F3)
        wait_for(c.sess, "first file")
    finally:
        c.close()


def test_ukrainian(tmp: str) -> None:
    c = Case({"e.zip": make(tmp)})
    s = PtySession(BINARY, ["--lang", "uk", c.left, c.right], cols=80, rows=24, extra_env={"HOME": c.tmp})
    try:
        s.send(DOWN, wait=0.2)
        s.send(ALT_SHIFT_F9, wait=0.2)
        for t in ("Зашифрований архів", "Порожньо: пропустити зашифровані файли"):
            wait_for(s, t)
        s.send("ні".encode() + ENTER, wait=0.2)
        wait_for(s, "Пароль не підходить")
    finally:
        os.kill(s.pid, 9)
        os.waitpid(s.pid, 0)
        c.close()


def cli(args: list[str], typed: list[tuple[str, bytes]], cwd: str) -> tuple[int, str]:
    """duop on a terminal of its own; every (text to wait for, keys to type)"""
    pid, fd = pty.fork()
    if pid == 0:
        os.chdir(cwd)
        os.execv(BINARY, [BINARY, *args, "--lang", "en"])
    out, todo, end = "", list(typed), time.monotonic() + 15
    while time.monotonic() < end:
        if select.select([fd], [], [], 0.1)[0]:
            try:
                out += os.read(fd, 65536).decode(errors="replace")
            except OSError:
                break
        if todo and out.count(todo[0][0]) > len(typed) - len(todo):
            time.sleep(0.05)
            os.write(fd, todo.pop(0)[1])
    os.close(fd)
    return os.waitstatus_to_exitcode(os.waitpid(pid, 0)[1]), out


def test_cli(tmp: str) -> None:
    d = os.path.join(tmp, "cli")
    os.makedirs(d)
    with open(os.path.join(d, "e.zip"), "wb") as f:
        f.write(make(tmp, plain=True))
    ask, pw = "Password for e.zip: ", SECRET.encode()
    rc, out = cli(["x", "e.zip", "o1"], [(ask, b"bad\r"), (ask, b"zz\x7f\x7f" + pw + b"\r")], d)
    assert rc == 0 and SECRET not in out and "Wrong password" in out and len(os.listdir(d + "/o1")) == 3, (rc, out)
    rc, out = cli(["t", "e.zip"], [(ask, b"1\r"), (ask, b"2\r"), (ask, b"3\r")], d)
    assert rc == 2 and out.count(ask) == 3, (rc, out)
    rc, out = cli(["x", "e.zip", "o2"], [(ask, b"x\x03")], d)
    assert rc == 130 and not os.path.exists(d + "/o2"), (rc, out)

    def run(*a: str, inp: bytes = b"", **kw) -> subprocess.CompletedProcess:
        return subprocess.run([BINARY, *a, "--lang", "en"], cwd=d, input=inp, capture_output=True, timeout=20, **kw)

    r = run("x", "e.zip", "o3", "--password-fd", "0", inp=pw + b"\r\nsecond line\n")
    assert r.returncode == 0 and len(os.listdir(d + "/o3")) == 3, r
    rd, wr = os.pipe()
    os.write(wr, pw)
    os.close(wr)
    r = run("t", "e.zip", "e.zip", f"--password-fd={rd}", pass_fds=(rd,))
    assert r.returncode == 0 and r.stdout.count(b"OK, 3 members") == 2, r
    r = run("x", "e.zip", "o4", "--password-fd=0", inp=b"wrong\n")
    assert r.returncode == 2 and b"Wrong password" in r.stderr and not os.path.exists(d + "/o4"), r
    for bad in ("77", "x", "", "-1"):
        assert run("t", "e.zip", f"--password-fd={bad}").returncode == 64, bad
    assert run("t", "e.zip", "--password-fd=0", inp=b"\n").returncode == 64
    assert run("t", "e.zip", "--password-fd=0", inp=b"y" * 5000).returncode == 64
    for name, opts in (("d.7z", []), ("h.7z", ["-mhe=on"])):
        with open(os.path.join(d, name), "wb") as f:
            f.write(make7(tmp, *opts))
    rc, out = cli(["l", "h.7z"], [("Password for h.7z: ", b"bad\r"), ("Password for h.7z: ", pw + b"\r")], d)
    assert rc == 0 and "Wrong password" in out and "two.txt" in out, (rc, out)
    rc, out = cli(["l", "h.7z"], [("Password for h.7z: ", b"\x03")], d)
    assert rc == 130 and "two.txt" not in out, (rc, out)
    assert b"two.txt" in run("l", "h.7z", "--password-fd=0", inp=pw).stdout and run("l", "h.7z").returncode == 2
    r = run("l", "d.7z")
    assert r.returncode == 0 and b"two.txt" in r.stdout, r
    rc, out = cli(["x", "d.7z", "o6"], [("Password for d.7z: ", b"bad\r"), ("Password for d.7z: ", pw + b"\r")], d)
    assert rc == 0 and sorted(os.listdir(d + "/o6")) == ["one.txt", "two.txt"], (rc, out)
    with open(os.path.join(d, "c.7z"), "wb") as f:
        f.write(craft([b"abc"], SECRET, 25))                           # more rounds than 7-Zip allows: refused, not tried for minutes
    r = run("t", "c.7z", "--password-fd=0", inp=pw)
    assert r.returncode == 2 and b"unsupported encryption" in r.stderr, r
    long = "long" * 50                                                 # 424 MiB to hash: too much for the UI, not for a worker, which can be cancelled
    with open(os.path.join(d, "w.7z"), "wb") as f:
        f.write(craft([b"abc"], long, 20, bytes(16)))
    r = run("t", "w.7z", "--password-fd=0", inp=long.encode())
    assert r.returncode == 0, r
    with open(os.path.join(d, "r.rar"), "wb") as f:
        f.write(b"Rar!\x1a\x07\x00" + bytes(40))
    assert b"archive format" in run("l", "r.rar").stderr
    r = run("x", "e.zip", "o5")
    assert r.returncode == 1 and os.listdir(d + "/o5") == ["zopen.txt"] and b"password is needed" in r.stdout, r


def main() -> None:
    if not shutil.which("7z"):
        print("[SKIP] 7z is missing")
        return
    with tempfile.TemporaryDirectory(prefix="pwui_") as tmp:
        run_parallel([lambda f=f: f(tmp) for f in (test_view, test_unpack, test_nested, test_7z_names, test_7z_names_only, test_7z_work, test_7z_nested, test_ukrainian, test_cli)]
                     + [lambda b=b: test_7z(tmp, b) for b in (False, True)])
    print("[PASS] PW1-PW4. asked, retried, skipped, forgotten; the password is nowhere to be found")
    print("[PASS] PW5. the command line")
    print("[PASS] PW6. 7z: the listing without a password, the file at once with it, encrypted names, nested archives; no name in the index cache")
    print("ALL ARCHIVE PASSWORD TESTS PASSED.")


if __name__ == "__main__":
    main()
