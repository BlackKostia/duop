#!/usr/bin/env python3
"""Every command can get a key (src/core/keymap.c), profiles of keys (keymaps/*.keymap, src/tui/keymap_load.c) and what is wrong in
duoprc (src/core/config_diag.c, `duop --check-config`), all through the real binary.

KM1 --check-config: line, reason and word of every kind of mistake; status 1, and 0 for a good file or none
KM2 every command name is accepted, and the documentation lists each of them
KM3 binds of commands that had no name before: panes, tabs, the palette; `none` switches a key off; two keys can be swapped
KM4 the first mistake is on the status line of the interface
KM5 keymap = mc / vim work with no file beside the binary; a bind of duoprc wins; a file of the user's replaces a built-in one
KM6 with the terminal open its letters stay letters"""

import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_pty import PtySession  # noqa: E402

REPO = Path(__file__).resolve().parent.parent
BINARY = str(REPO / "duop")
NAMES = re.findall(r'\{"([a-z_]+)", (?:0|KEY|\'|KEYMAP)', (REPO / "src/core/keymap.c").read_text().split("km_names[]")[0])


def check(tmp: str, text: str, **env: str) -> tuple[int, list[str]]:
    rc = Path(tmp, "duoprc")
    rc.write_text(text, encoding="utf-8")
    base = {"PATH": "/usr/bin:/bin", "HOME": tmp, "LANG": "C", "DUOP_CONFIG": str(rc)}
    r = subprocess.run([BINARY, "--check-config"], env={**base, **env}, capture_output=True, text=True, timeout=10)
    assert not r.stderr, r.stderr
    return r.returncode, r.stdout.splitlines()


def test_check() -> None:
    bad = ["# fine", "theme = purple", "colour accent #ffffff", "bind Ctrl+Y fly", "bind Hyper+Y copy", "bind Ctrl+I copy", "bind F5",
           "bind Alt+Y back", "bind alt+y forward", "sort = size", "keymap", "color accent red", "color nothing #ffffff", "verify_copy = maybe", "parallel_jobs = 5",
           "bind \x1b[31m copy"]
    want = ["2: wrong value: purple", "3: unknown setting: colour", "4: no such command: fly", "5: no such key, or terminals do not send it: Hyper+Y",
            "6: no such key, or terminals do not send it: Ctrl+I", "7: something is missing at the end", "9: this key already has a command: alt+y",
            "11: something is missing at the end: keymap", "12: wrong value: red", "13: wrong value: nothing", "14: wrong value: maybe", "15: wrong value: 5",
            "16: no such key, or terminals do not send it: ?[31m"]
    with tempfile.TemporaryDirectory(prefix="duop_km_") as tmp:
        rc, out = check(tmp, "\n".join(bad) + "\n")
        assert (rc, out) == (1, ["duoprc:" + w for w in want]), (rc, out)
        rc, out = check(tmp, "keymap = nosuch\n")
        assert (rc, out) == (1, ["duoprc: no such keymap: nosuch"]), (rc, out)
        rc, out = check(tmp, "keymap = ../../etc/passwd\n")
        assert (rc, out) == (1, ["duoprc: no such keymap: ../../etc/passwd"]), (rc, out)
        rc, out = check(tmp, "x\n" * 100)
        assert rc == 1 and len(out) == 33 and out[-1] == "...", out
        rc, out = check(tmp, "keymap = my\n", DUOP_KEYMAPS=tmp)
        assert out == ["duoprc: no such keymap: my"], out
        Path(tmp, "my.keymap").write_text("# own\nbind Ctrl+Y copy\r\nmap x y\nbind Q")
        rc, out = check(tmp, "bind Ctrl+Y move\nkeymap = my\n", DUOP_KEYMAPS=tmp)
        assert (rc, out) == (1, ["my.keymap:3: unknown setting: map", "my.keymap:4: something is missing at the end: Q"]) or \
            out == ["my.keymap:3: unknown setting: map", "my.keymap:4: something is missing at the end: bind"], out
        for good in ("", "keymap = default\n", "keymap = mc\n", "keymap = vim\n", "theme = 1\nbind x quit\nopen .pdf xdg-open\nmenu \"a b\" ls\n"):
            assert check(tmp, good) == (0, ["The settings are fine"]), good
        assert check(tmp, "bind F2 copy\n", DUOP_CONFIG="/nonexistent") == (0, ["The settings are fine"])
    print("[PASS] KM1. --check-config names the line, the reason and the word")


def test_names() -> None:
    assert len(NAMES) > 55 and len(set(NAMES)) == len(NAMES), NAMES
    assert "tab_next" in NAMES and "tab_prev" in NAMES, "tab switch commands must be bindable"
    keys = [f"{m}{c}" for m in ("Alt+", "Alt+Shift+", "") for c in "abcdefghijklmnopqrstuvwxyz"]
    with tempfile.TemporaryDirectory(prefix="duop_km_") as tmp:
        text = "".join(f"bind {k} {n}\n" for k, n in zip(keys, NAMES))
        assert check(tmp, text) == (0, ["The settings are fine"])
    doc = (REPO / "docs/HOTKEYS.md").read_text(encoding="utf-8")
    missing = [n for n in NAMES if f"`{n}`" not in doc]
    assert not missing, f"docs/HOTKEYS.md does not name {missing}"
    print(f"[PASS] KM2. {len(NAMES)} commands have a name, all documented")


class Ui:
    def __init__(self, tmp: str, rc: str, **env: str):
        left = Path(tmp, "left")
        (left / "sub").mkdir(parents=True, exist_ok=True)
        (left / "sub" / "inner.txt").write_text("x")
        (left / "zfile.txt").write_text("hello of zfile\n")
        Path(tmp, "right").mkdir(exist_ok=True)
        cfg = Path(tmp, "duoprc")
        cfg.write_text(rc)
        self.s = PtySession(BINARY, ["--lang", "en", str(left), str(Path(tmp, "right"))], extra_env={"DUOP_CONFIG": str(cfg), "HOME": tmp, "SHELL": "/bin/sh", **env})
        self.see("zfile.txt")

    def see(self, text: str, present: bool = True) -> None:
        end = time.monotonic() + 4
        while time.monotonic() < end:
            self.s.drain(0.05)
            if (text in self.s.vt.full_text()) == present:
                return
        raise AssertionError(f"{text!r} present={present}:\n{self.s.vt.full_text()}")

    def key(self, data: bytes) -> "Ui":
        self.s.send(data, wait=0.05)
        return self

    def quit(self, data: bytes = b"\x1b[21~") -> None:
        self.s.send(data, wait=0.1)
        assert self.s.wait_exit(3.0) == 0

    def __enter__(self) -> "Ui":
        return self

    def __exit__(self, *_: object) -> None:
        try:
            self.s.wait_exit(0.2)
        except Exception:
            pass


def test_binds() -> None:
    rc = ("bind J down\nbind Ctrl+E enter\nbind Alt+N parent\nbind Ctrl+Y palette\nbind Ctrl+] tab_new\nbind Q none\nbind Shift+F3 view\n"
          "bind F3 help\nbind F1 view\nbind Alt+M compare_files\n")
    with tempfile.TemporaryDirectory(prefix="duop_km_") as tmp, Ui(tmp, rc) as u:
        u.key(b"J").key(b"\x05").see("inner.txt")
        u.key(b"\x1bn").see("zfile.txt")
        u.key(b"\x19").see("Command Palette")
        u.key(b"\x1b").see("Command Palette", False)
        u.key(b"\x1bm").see("Command Palette", False)                       # a command without a key of its own: no crash, whatever it says
        u.key(b"\x1b[F")                                                   # End: zfile.txt
        u.key(b"\x1b[1;2R").see("hello of zfile")
        u.key(b"\x1b").see("hello of zfile", False)
        u.key(b"\x1bOP").see("hello of zfile")                              # F1 and F3 swapped
        u.key(b"\x1b").see("hello of zfile", False)
        u.key(b"\x1d")
        u.key(b"Q")
        u.see("zfile.txt")                                                 # Q would have quit
        u.key(b"\x17").see("zfile.txt")                                    # there is a second tab to close
        assert "last tab" not in u.s.vt.full_text().lower(), u.s.vt.full_text()
        u.quit()
    print("[PASS] KM3. new names, swapped keys and `none` work in the interface")


def test_status() -> None:
    with tempfile.TemporaryDirectory(prefix="duop_km_") as tmp, Ui(tmp, "theme = 1\nbind F5 fly\n") as u:
        u.see("duoprc:2: no such command: fly  (duop --check-config)")
        u.quit()
    print("[PASS] KM4. the first mistake is on the status line")


def test_profiles() -> None:
    with tempfile.TemporaryDirectory(prefix="duop_km_") as tmp:
        alone = {"DUOP_KEYMAPS": str(Path(tmp, "none"))}
        with Ui(tmp, "keymap = vim\nbind u quit\n", **alone) as u:
            u.key(b"g").key(b"j").key(b"l").see("inner.txt")
            u.key(b"h").see("zfile.txt")
            u.key(b":").see("Command Palette")
            u.key(b"\x1b").see("Command Palette", False)
            u.quit(b"u")                                                   # the bind of duoprc, not undo
        with Ui(tmp, "keymap = mc\n", **alone) as u:
            u.key(b"\x1b[20~").see("Command Palette")
            u.key(b"\x1b").see("Command Palette", False)
            u.key(b"\x1b[F").key(b"\x1b[17;2~").see("Rename")
            u.key(b"\x1b").see("zfile.txt")
            u.quit()
        Path(tmp, "vim.keymap").write_text("bind X quit\n")
        with Ui(tmp, "keymap = vim\n", DUOP_KEYMAPS=tmp) as u:
            u.key(b":")
            u.see("Command Palette", False)
            u.quit(b"X")
    print("[PASS] KM5. mc and vim are built in, duoprc and files of the user win")


def test_terminal() -> None:
    with tempfile.TemporaryDirectory(prefix="duop_km_") as tmp, Ui(tmp, "keymap = vim\nbind Ctrl+Y terminal\n") as u:
        u.key(b"\x19")
        time.sleep(0.3)
        u.key(b"echo delt$((40+2))\r").see("delt42")
        u.key(b"\x00")                                                     # Ctrl+`
        u.quit()
    print("[PASS] KM6. letters typed into the terminal are not commands")


def main() -> None:
    test_check()
    test_names()
    test_binds()
    test_status()
    test_profiles()
    test_terminal()
    print("ALL KEYMAP TESTS PASSED.")


if __name__ == "__main__":
    main()
