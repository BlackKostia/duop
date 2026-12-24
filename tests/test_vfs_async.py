#!/usr/bin/env python3
"""Panes of provider packages while the provider takes its time (src/fs/pkg_vfs_job.c, src/app/app_vfs.c): the interface goes on.

VA1 a folder that needs seconds: keys, the other pane and the clock of the status line go on; the folder appears when it is there
VA2 Esc gives up a LIST and a READ: the pane stays, the provider and the programs it started end, no temporary file is left
VA3 a second request takes the place of the first; the same one again does not start another provider
VA4 a pane that went elsewhere meanwhile is left alone; a window that is open is not replaced: the answer waits for it to close
VA5 a file of the pane is read without stopping the interface; two files of slow panes are compared
VA6 a copy that runs at the same time ends as usual
VA7 Ctrl+R asks the provider again and keeps the cursor; a file operation in the other pane does not empty the pane; ".." comes back to the folder it left
VA8 quitting ends the provider
"""

import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pty_session import PtySession  # noqa: E402

DUOP = str(Path(__file__).resolve().parent.parent / "duop")
UP, DOWN, HOME, ENTER, ESC, TAB = b"\x1b[A", b"\x1b[B", b"\x1b[H", b"\r", b"\x1b", b"\t"
F3, F5, F10, GOTO, CTRL_R, CTRL_K = b"\x1bOR", b"\x1b[15~", b"\x1b[21~", b"\x07", b"\x12", b"\x0b"
WAITING = "Waiting for the provider"

# slow://<anything>: every call is written down; it answers when the file "go" is there. A path with "now" answers at once
PROVIDER = '''#!/bin/sh
echo "$1 $2" >> "$VA_DIR/calls"
echo $$ >> "$VA_DIR/pids"
case "$2" in *now*) ;; *)
  sleep 987 & echo $! >> "$VA_DIR/pids"
  while [ ! -e "$VA_DIR/go" ]; do echo; sleep 0.05; done; kill $! ;;
esac
case "$1" in
LIST) printf 'alpha\\t0\\t1700000000\\td\\nnow\\t0\\t1700000000\\td\\nfile1.txt\\t5\\t1700000000\\nfile2.txt\\t5\\t1700000000\\n'
      [ -e "$VA_DIR/more" ] && printf 'added.txt\\t5\\t1700000000\\n' ;;
READ) printf 'TEXT OF %s\\nsame line\\n' "${2##*/}" > "$3" ;;
esac
exit 0
'''


class Ui:
    def __init__(self, top: Path, name: str) -> None:
        self.dir = top / name
        self.home, self.other = self.dir / "home", self.dir / "other"
        pkg = self.dir / "pkgs/slow"
        for d in (self.home / "localdir", self.other, pkg):
            d.mkdir(parents=True)
        (self.home / "at_home.txt").write_text("local\n")
        (self.other / "elsewhere.txt").write_text("other\n")
        (pkg / "manifest.ini").write_text("name = slow\nversion = 1.0.0\nkind = vfs\nvfs_scheme = slow\nexec = p.sh\n")
        (pkg / "p.sh").write_text(PROVIDER)
        (pkg / "p.sh").chmod(0o755)
        env = {"DUOP_PKG_DIR": str(self.dir / "pkgs"), "VA_DIR": str(self.dir), "HOME": str(self.dir), "XDG_CONFIG_HOME": str(self.dir),
               "XDG_STATE_HOME": str(self.dir / "state")}
        self.s = PtySession(DUOP, ["--lang", "en", str(self.home), str(self.other)], cols=120, rows=30, extra_env=env)
        self.wait("at_home.txt")

    def screen(self) -> str:
        return self.s.vt.full_text()

    def wait(self, text: str, gone: str = "", timeout: float = 10) -> None:
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            self.s.drain(0.03)
            if text in self.screen() and not (gone and gone in self.screen()):
                return
        raise AssertionError(f"timed out waiting for {text!r} (gone: {gone!r}):\n{self.screen()}")

    def keys(self, *keys: bytes) -> None:
        for k in keys:
            self.s.send(k, 0.08)

    def goto(self, uri: str) -> None:
        self.keys(GOTO)
        self.wait("Go To Directory")
        self.keys(b"\x15" + uri.encode(), ENTER)

    def go(self, on: bool = True) -> None:
        (self.dir / "go").touch() if on else (self.dir / "go").unlink(missing_ok=True)

    def calls(self) -> list[str]:
        p = self.dir / "calls"
        return p.read_text().splitlines() if p.exists() else []

    def ended(self) -> None:
        """no process the providers started is alive"""
        end = time.monotonic() + 5
        while alive := [p for p in (self.dir / "pids").read_text().split() if running(p)]:
            assert time.monotonic() < end, f"still running: {alive}"
            time.sleep(0.03)

    def quit(self) -> None:
        self.keys(F10)
        assert self.s.wait_exit(5) == 0


def running(pid: str) -> bool:
    try:
        return Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[0] != "Z"
    except OSError:
        return False


def temp_files(ui: Ui) -> list[str]:
    d = Path(f"/tmp/duop-{os.getuid()}-{ui.s.pid}")
    return [p.name for p in d.glob("vfs_view*")]


def test_alive(ui: Ui) -> None:
    t0 = time.monotonic()
    ui.goto("slow://x")
    ui.wait(WAITING)
    ui.keys(DOWN, TAB, TAB)
    ui.keys(b"/", b"at_h", ENTER)                                          # the filter works
    ui.wait("at_home.txt", "localdir")
    ui.keys(b"/", b"\x15", ENTER)
    ui.wait("localdir")
    ui.wait(f"{WAITING}, 2 s", timeout=6)
    assert time.monotonic() - t0 > 1.8 and "alpha" not in ui.screen(), ui.screen()
    ui.go()
    ui.wait("alpha", WAITING)
    assert "slow://x" in ui.screen() and "at_home.txt" not in ui.screen(), ui.screen()
    ui.ended()
    print("[PASS] VA1. the interface goes on while a folder is asked for")


def test_cancel(ui: Ui) -> None:
    ui.go(False)
    ui.keys(HOME, DOWN, ENTER)                                              # into alpha
    ui.wait(WAITING)
    ui.keys(ESC)
    ui.wait("ancel", WAITING)
    ui.ended()
    assert "file1.txt" in ui.screen() and "slow://x/alpha" not in ui.screen(), ui.screen()
    n = len(ui.calls())
    ui.keys(HOME, DOWN, DOWN, DOWN, F3)
    ui.wait(WAITING)
    ui.keys(ESC)
    ui.wait("file1.txt", WAITING)
    ui.ended()
    assert len(ui.calls()) == n + 1 and not temp_files(ui) and "TEXT OF" not in ui.screen(), (ui.calls(), temp_files(ui))
    print("[PASS] VA2. Esc gives up, nothing stays behind")


def test_second(ui: Ui) -> None:
    n = len(ui.calls())
    ui.keys(HOME, DOWN, ENTER, ENTER, ENTER)
    ui.wait(WAITING)
    assert len(ui.calls()) == n + 1, ui.calls()
    ui.keys(HOME, DOWN, DOWN, ENTER)                                        # "now" answers at once
    ui.wait("slow://x/now", WAITING)
    ui.ended()
    assert ui.calls()[n:] == ["LIST slow://x/alpha", "LIST slow://x/now"], ui.calls()
    ui.go()
    ui.keys(HOME, ENTER)                                                    # VA7: back on the folder it left
    ui.wait("slow://x ", "slow://x/now")
    ui.keys(ENTER)
    ui.wait("slow://x/now")
    ui.keys(HOME, ENTER)
    ui.wait("slow://x ", "slow://x/now")
    print("[PASS] VA3. a new request replaces the old one, the same one is asked once")


def test_elsewhere(ui: Ui) -> None:
    ui.go(False)
    ui.keys(TAB)
    ui.goto("slow://y")
    ui.wait(WAITING)
    ui.goto(str(ui.home))
    ui.wait("localdir")
    ui.go()
    ui.wait("localdir", WAITING)
    ui.s.drain(0.4)
    assert "─ slow://y" not in ui.screen(), ui.screen()
    ui.goto(str(ui.other))
    ui.wait("elsewhere.txt")
    ui.go(False)
    ui.goto("slow://z")
    ui.wait(WAITING)
    ui.keys(b"\x1b[18~")                                                    # F7
    ui.wait("Create")
    ui.go()
    ui.ended()
    ui.s.drain(0.4)
    assert "─ slow://z" not in ui.screen() and "Create" in ui.screen(), ui.screen()
    ui.keys(ESC)
    ui.wait("─ slow://z")
    print("[PASS] VA4. other folders and open windows are not disturbed")


def test_read(ui: Ui) -> None:
    ui.go(False)
    ui.keys(HOME, DOWN, DOWN, DOWN, F3)
    ui.wait(WAITING)
    ui.keys(UP, DOWN)
    ui.go()
    ui.wait("TEXT OF file1.txt")
    ui.keys(ESC)
    ui.wait("slow://z", "TEXT OF")
    ui.go(False)
    ui.keys(TAB, HOME, DOWN, DOWN, DOWN, DOWN, CTRL_K)                      # left pane: slow://x, file2.txt
    ui.keys(b"under Both", ENTER)
    ui.wait(WAITING)
    ui.go()
    ui.wait("TEXT OF file2.txt")
    assert "TEXT OF file1.txt" in ui.screen(), ui.screen()
    ui.keys(ESC)
    ui.wait("slow://x", "TEXT OF")
    left = [f for f in temp_files(ui)]
    assert len(left) <= 1, left                                             # the one of the viewer, as before
    print("[PASS] VA5. files are read in the background, for the viewer and for the comparison")


def test_copy(ui: Ui) -> None:
    ui.go(False)
    big = ui.home / "big.bin"
    big.write_bytes(os.urandom(1 << 20) * 64)
    ui.goto(str(ui.home))
    ui.wait("big.bin")
    ui.keys(TAB)
    ui.goto(str(ui.other))
    ui.wait("elsewhere.txt")
    ui.keys(TAB, HOME, DOWN, DOWN, DOWN, F5)
    ui.wait("Copy")
    ui.keys(ENTER, TAB)
    ui.goto("slow://during")
    ui.wait(WAITING)
    end = time.monotonic() + 10
    while not ((ui.other / "big.bin").exists() and (ui.other / "big.bin").stat().st_size == 64 << 20):
        ui.s.drain(0.05)
        assert time.monotonic() < end, ui.screen()
    ui.go()
    ui.wait("─ slow://during")
    print("[PASS] VA6. a copy and a provider run side by side")


def test_refresh(ui: Ui) -> None:
    ui.keys(HOME, DOWN, DOWN, DOWN)                                        # right pane: slow://during, file1.txt
    (ui.dir / "more").touch()
    ui.keys(CTRL_R)
    ui.wait("added.txt")
    ui.keys(F3)
    ui.wait("TEXT OF file1.txt")
    ui.keys(ESC)
    ui.wait("added.txt", "TEXT OF")
    ui.keys(TAB, b"\x1b[18~")
    ui.wait("Create Directory")
    ui.keys(b"fresh", ENTER)
    ui.wait("fresh")
    ui.s.drain(1.0)
    assert "added.txt" in ui.screen(), ui.screen()
    print("[PASS] VA7. refreshed on demand, not emptied by other operations")


def test_quit(ui: Ui) -> None:
    ui.go(False)
    ui.keys(TAB)
    ui.goto("slow://last")
    ui.wait(WAITING)
    ui.quit()
    ui.ended()
    print("[PASS] VA8. the provider ends with Duop")


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="duop_va_") as d:
        ui = Ui(Path(d).resolve(), "a")
        try:
            for t in (test_alive, test_cancel, test_second, test_elsewhere, test_read, test_copy, test_refresh, test_quit):
                t(ui)
        finally:
            subprocess.run(["kill", "-9", *[p for p in (ui.dir / "pids").read_text().split() if running(p)]], capture_output=True) if (ui.dir / "pids").exists() else None
    print("ALL ASYNC PROVIDER TESTS PASSED.")


if __name__ == "__main__":
    main()
