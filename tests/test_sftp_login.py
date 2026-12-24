#!/usr/bin/env python3
"""sftp:// on a server that wants a password or a confirmation of its key: Duop gives the terminal to ssh itself (tests/vfs_fakes.py).

SL1 a password: a question first, ssh asks on the terminal, then the folder is there and the next one needs no login
SL2 "No": the reason is said, the pane stays, ssh is not started
SL3 a wrong password: what ssh said can be read until Enter; Ctrl+C goes back at once; Duop goes on both times
SL4 the key of an unknown host
SL5 a file: the viewer opens after the login; a comparison that is not logged in ends
SL6 how ssh is called: interactive only for the login, over one socket, also without $XDG_RUNTIME_DIR; never an option from an address
"""

import os
import re
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_sftp import Sftp  # noqa: E402
from test_vfs_packages import put  # noqa: E402
from test_vfs_ui import DOWN, ENTER, ESC, F3, HOME, Ui  # noqa: E402

TAB, CTRL_C, CTRL_K = b"\t", b"\x03", b"\x0b"
ASK, BACK = "Login to the server", "Enter goes back to Duop"


class Case(Ui):
    def __init__(self, top: Path, name: str, **env: str) -> None:
        (top / name).mkdir()
        self.b = b = Sftp(top / name)
        b.env.update(env)
        put(b.root / "home/me/hello.txt", b"HELLO FROM THE SERVER\n")
        put(b.root / "home/me/deep/inner.txt", b"INNER CONTENT\n")
        super().__init__(b)

    def screen(self) -> str:
        """what the user sees: Duop, or what was printed since Duop gave the terminal away"""
        raw = self.s.vt.raw_stream
        given = raw.rfind("\x1b[?1049l")
        return self.s.vt.full_text() if given <= raw.rfind("\x1b[?1049h") else raw[given:]

    def calls(self) -> list[list[str]]:
        return [eval(x) for x in self.b.log.read_text().splitlines()] if self.b.log.exists() else []

    def logins(self) -> list[list[str]]:
        return [c for c in self.calls() if "BatchMode=yes" not in c]

    def end(self) -> None:
        os.kill(self.s.pid, 9)
        os.waitpid(self.s.pid, 0)

    def alive(self) -> None:
        self.wait("at_home.txt", ASK)
        self.goto(str(self.dir))
        self.wait("at_home.txt")


def test_password(top: Path) -> None:
    ui = Case(top, "one")
    ui.goto("sftp://me@pass:2200/home/me")
    ui.wait(ASK)
    assert "Permission denied (publickey,password)" in ui.screen() and not ui.logins(), ui.screen()
    ui.keys(ENTER)
    ui.wait("me@pass's password:")
    ui.keys(b"sesame\n")
    ui.wait("hello.txt", ASK)
    ui.keys(HOME, DOWN, ENTER)
    ui.wait("inner.txt", "hello.txt")
    assert len(ui.logins()) == 1 and "sesame" not in ui.b.log.read_text() + ui.screen(), ui.calls()
    login, first = ui.logins()[0], ui.calls()[0]
    socket = [a for a in login if a.startswith("ControlPath=")]
    assert len(socket) == 1 and socket[0] in first and "ControlMaster=auto" in login and "ControlPersist=900" in login, (login, first)
    assert login[-4:] == ["-s", "--", "pass", "sftp"] and login[login.index("-l") + 1] == "me" and login[login.index("-p") + 1] == "2200" and "-n" in login, login
    ui.end()
    print("[PASS] SL1. a password on the terminal, one login for all that follows")


def test_no(top: Path) -> None:
    ui = Case(top, "two")
    for keys in ((ESC,), (TAB, ENTER)):
        ui.goto("sftp://pass/home/me")
        ui.wait(ASK)
        ui.keys(*keys)
        ui.wait("✗ me@pass: Permission denied", ASK)
        ui.alive()
    assert not ui.logins(), ui.calls()
    ui.end()
    print("[PASS] SL2. a no leaves everything as it was")


def test_refused(top: Path) -> None:
    ui = Case(top, "three")
    ui.goto("sftp://pass/home/me")
    ui.wait(ASK)
    ui.keys(ENTER)
    ui.wait("password:")
    ui.keys(b"wrong\n")
    ui.wait(BACK)
    ui.s.drain(0.4)
    assert "Permission denied" in ui.screen() and "│" not in ui.screen(), ui.screen()
    ui.keys(ENTER)
    ui.alive()
    ui.goto("sftp://pass/home/me")
    ui.wait(ASK)
    ui.keys(ENTER)
    ui.wait("password:")
    ui.keys(CTRL_C)
    ui.wait("at_home.txt", BACK)
    ui.alive()
    assert len(ui.logins()) == 2, ui.calls()
    ui.end()
    print("[PASS] SL3. a wrong password can be read about, Ctrl+C goes back at once")


def test_host_key(top: Path) -> None:
    ui = Case(top, "four")
    ui.goto("sftp://newkey/home/me")
    ui.wait(ASK)
    assert "Host key verification failed." in ui.screen()
    ui.keys(ENTER)
    ui.wait("(yes/no)?")
    ui.keys(b"yes\n")
    ui.wait("hello.txt", ASK)
    ui.end()
    print("[PASS] SL4. the key of an unknown host")


def test_files(top: Path) -> None:
    ui = Case(top, "five")
    gone = ui.b.root / "../connected-pass"
    gone.touch()
    ui.goto("sftp://pass/home/me")
    ui.wait("hello.txt")
    gone.unlink()                                                      # the connection has timed out
    ui.keys(HOME, DOWN, DOWN, F3)
    ui.wait(ASK)
    ui.keys(ENTER)
    ui.wait("password:")
    ui.keys(b"sesame\n")
    ui.wait("HELLO FROM THE SERVER", ASK)
    ui.keys(ESC)
    ui.wait("hello.txt", "HELLO FROM")
    gone.unlink()
    ui.keys(TAB, HOME, DOWN, CTRL_K, b"under Both")
    ui.wait("Compare")
    ui.keys(ENTER)
    ui.wait(ASK)
    ui.keys(ESC)
    ui.wait("Permission denied", ASK)
    gone.touch()
    ui.keys(CTRL_K, b"under Both")
    ui.wait("Compare")
    ui.keys(ENTER)
    ui.wait("HELLO FROM THE SERVER")
    ui.end()
    print("[PASS] SL5. a file for the viewer after the login; a comparison given up and done")


def test_socket(top: Path) -> None:
    for name, run in (("six", ""), ("seven", "/nowhere/at/all")):
        ui = Case(top, name, XDG_RUNTIME_DIR=run)
        ui.goto("sftp://pass/home/me")
        ui.wait(ASK)
        ui.keys(ENTER)
        ui.wait("password:")
        ui.keys(b"sesame\n")
        ui.wait("hello.txt", ASK)
        sockets = {a for c in ui.calls() for a in c if a.startswith("ControlPath=")}
        assert len(ui.calls()) == 3 and len(sockets) == 1, ui.calls()
        assert re.fullmatch(rf"ControlPath=/tmp/duop-{os.getuid()}-{ui.s.pid}(-\d+)?/duop-%C", sockets.pop()), ui.calls()
        ui.end()
    b = Sftp(top)
    r = b.call("sftp", "LOGIN", "sftp://-oProxyCommand=x/", "hello", "bye")
    assert r.returncode == 1 and not b.log.exists(), r
    print("[PASS] SL6. one private socket, also without a runtime folder; an address is no option")


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="sl_") as d:
        top = Path(d).resolve()
        for test in (test_password, test_no, test_refused, test_host_key, test_files, test_socket):
            if len(sys.argv) < 2 or test.__name__ == sys.argv[1]:
                test(top)
    print("ALL SFTP LOGIN TESTS PASSED.")


if __name__ == "__main__":
    main()
