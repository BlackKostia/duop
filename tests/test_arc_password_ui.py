#!/usr/bin/env python3
"""The password of an encrypted zip in the UI (src/app/app_secret.c, src/ui/password_dialog.c) and on the command line (src/app/cli_password.c).

PW1 F3 on a member asks; a wrong password asks again and says so, the right one opens it; the next member opens at once; only asterisks on screen
PW2 Alt+F9: asks before anything is written, then unpacks; an empty line unpacks the rest without the encrypted files;  Alt+Shift+F9; Esc
PW3 leaving the archive forgets the password;  an encrypted zip inside a zip asks on Enter;  Ukrainian
PW4 the password is in no file (settings, history, index cache, log), in no command line, and no other program can read Duop's memory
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
    r = run("x", "e.zip", "o5")
    assert r.returncode == 1 and os.listdir(d + "/o5") == ["zopen.txt"] and b"password is needed" in r.stdout, r


def main() -> None:
    if not shutil.which("7z"):
        print("[SKIP] 7z is missing")
        return
    with tempfile.TemporaryDirectory(prefix="pwui_") as tmp:
        run_parallel([lambda f=f: f(tmp) for f in (test_view, test_unpack, test_nested, test_ukrainian, test_cli)])
    print("[PASS] PW1-PW4. asked, retried, skipped, forgotten; the password is nowhere to be found")
    print("[PASS] PW5. the command line")
    print("ALL ARCHIVE PASSWORD TESTS PASSED.")


if __name__ == "__main__":
    main()
