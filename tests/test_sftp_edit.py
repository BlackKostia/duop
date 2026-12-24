#!/usr/bin/env python3
"""F4 on a file of a server: src/fs/sftp_save.c, src/app/app_remote_edit.c, against the stand-in of tests/vfs_fakes.py.

SE1 saving: the content, rights with special bits, a link stays a link, a file that is gone, an empty one
SE2 what somebody else wrote is never replaced unasked, also when only the content tells; trouble leaves the old file and nothing unfinished
SE3 mutants
SE4 the pane: the editor gets the file under its own name, the change goes back, no copy is left; nothing changed, an editor that fails
SE5 the file changed meanwhile: a question; "No" keeps the edited copy and says where, "Yes" replaces
SE6 a server that refuses: the copy stays; a login in the middle
SE7 the same with the editor of Duop
"""

import os
import re
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import c_harness as H  # noqa: E402
import test_sftp_write as W  # noqa: E402
from test_sftp_login import ASK, TAB  # noqa: E402
from test_sftp_write_ui import Work  # noqa: E402
from test_vfs_packages import put  # noqa: E402
from test_vfs_ui import ENTER  # noqa: E402

F4 = b"\x1bOS"
OTHER = (W.EREMOTE, 0, 0, "sftp:15:0")


def save(p: W.Place, new: bytes, was: bytes | None, host: str = "ok", name: str = "f", **env: str) -> tuple[int, int, int, str]:
    put(p.here / "new", new)
    put(p.here / "was", was or b"")
    return p.run("SAVE", f"sftp://{host}/home/me/{name}", str(p.here / "new"), *([str(p.here / "was")] if was is not None else []), **env)


def test_save(p: W.Place) -> None:
    f, big = p.there / "f", os.urandom(300_000)
    put(f, b"old")
    f.chmod(0o4751)
    assert save(p, big, b"old") == (0, 0, 0, "") and f.read_bytes() == big and f.stat().st_mode & 0o7777 == 0o4751
    assert save(p, b"", big)[0] == 0 and f.read_bytes() == b""
    (p.there / "sub").mkdir()
    os.symlink("../f", p.there / "sub/link")
    assert save(p, b"by the link", b"", name="sub/link")[0] == 0 and f.read_bytes() == b"by the link" and os.readlink(p.there / "sub/link") == "../f"
    assert os.listdir(p.there / "sub") == ["link"]
    f.unlink()
    assert save(p, b"x", b"by the link") == OTHER and not f.exists()
    assert save(p, b"x", None)[0] == 0 and f.read_bytes() == b"x"
    assert save(p, b"x", None, name="sub") == (W.EREMOTE, 0, 0, "sftp:7:0")
    p.no_leftovers()
    p.clean()


def test_other(p: W.Place) -> None:
    f = p.there / "f"
    for theirs in (b"their text", b"olD", b""):
        put(f, theirs)
        assert save(p, b"mine", b"old") == OTHER and f.read_bytes() == theirs
        assert save(p, b"mine", None)[0] == 0 and f.read_bytes() == b"mine"
    data = os.urandom(200_000)
    for host, result in (("damages", W.EBADMSG), ("full", W.EREMOTE), ("cuts", W.EREMOTE), ("readonly", W.EACCES), ("plain", W.EREMOTE)):
        put(f, b"old")
        r = save(p, data, b"old", host)
        assert r[0] == result and f.read_bytes() == b"old" and (host != "plain" or r[3] == "sftp:13:0"), (host, r)
        if host != "cuts":
            p.no_leftovers()
        p.clean()
    put(f, b"old")
    put(p.here / "new", data)
    put(p.here / "was", b"old")
    run = subprocess.Popen([str(p.exe), "none", "0", "SAVE", "sftp://crawls/home/me/f", str(p.here / "new"), str(p.here / "was")], env=p.env, stdout=subprocess.PIPE, text=True)
    end = time.monotonic() + 10
    while not list(p.there.glob(".duop-ovw*")):
        assert time.monotonic() < end
    put(f, b"written while we send")
    assert "sftp:15:0" in run.communicate(timeout=30)[0] and f.read_bytes() == b"written while we send"
    p.no_leftovers()
    p.clean()


MUTANTS = [
    ("not compared", "if (original && (why", "if (false && (why", test_other),
    ("size only", "sftp_get(t->to, t->last, (int)fd, SFTP_COMPARE, nullptr, there.size, UINT64_MAX)", "(t ? SFTP_OK : SFTP_PROTO)", test_other),
    ("no last look", "now.size != there.size || now.mtime != there.mtime", "false", test_other),
    ("no replace", "if (!gone && !t->to->can_replace) return SFTP_NO_REPLACE;", "", test_other),
    ("not verified", "t->verify = true;", "", test_other),
    ("leftover", "        sftp_drop(t);\n", "", test_other),
    ("special bits", "same ? 07777 : 0777", "0777", test_save),
    ("over the link", "sftp_name_of(t->to, SSH_FXP_REALPATH, t->dst, t->last, PATH_MAX)", "((void)str_copy(t->last, t->dst, PATH_MAX), SFTP_OK)", test_save),
]


def mutant(top: Path, i: int) -> bool:
    name, old, new, test = MUTANTS[i]
    text = (H.ROOT / "src/fs/sftp_save.c").read_text()
    assert old in text, f"mutation anchor vanished: {name}"
    d = top / f"m{i}"
    d.mkdir()
    (d / "sftp_save.c").write_text(text.replace(old, new, 1))
    exe = W.build("x86_64", d / "exe", sftp_save=d / "sftp_save.c")
    (d / "t").mkdir()
    try:
        test(W.Place(d / "t", exe))
    except (AssertionError, subprocess.SubprocessError, OSError):
        return True
    return False


def test_worker(top: Path) -> None:
    exe = W.build("x86_64", top / "exe")
    for test, word in ((test_save, "SE1. content, rights and links stay right"), (test_other, "SE2. nothing of others is replaced unasked, trouble leaves the old file")):
        (top / test.__name__).mkdir()
        test(W.Place(top / test.__name__, exe))
        print("[PASS]", word)
    with ThreadPoolExecutor(6) as pool:
        lost = [MUTANTS[i][0] for i, ok in enumerate(pool.map(lambda i: mutant(top, i), range(len(MUTANTS)))) if not ok]
    assert not lost, f"mutants not noticed: {lost}"
    print(f"[PASS] SE3. {len(MUTANTS)}/{len(MUTANTS)} mutants are noticed")


class Edit(Work):
    """$EDITOR notes what it got, then does what the file `do` says"""

    def __init__(self, top: Path, name: str, host: str = "ok") -> None:
        super().__init__(top, name, host)
        self.f = self.there / "hello.txt"

    def edit(self, script: str) -> str:
        (self.b.t / "do").write_text(script)
        (self.b.t / "got").unlink(missing_ok=True)
        self.on("hello.txt")
        self.keys(F4)
        self.until(lambda: (self.b.t / "got").exists(), "the editor")
        return (self.b.t / "got").read_text().strip()


def session(top: Path, name: str, host: str = "ok") -> Edit:
    ed = top / f"{name}.sh"
    ed.write_text(f'#!/bin/sh\nf=$1\necho "$1" > {top}/{name}/got_\n. {top}/{name}/do\nr=$?\nmv {top}/{name}/got_ {top}/{name}/got\nexit $r\n')
    ed.chmod(0o755)
    os.environ["EDITOR"] = str(ed)
    return Edit(top, name, host)


def folder(path: str) -> list[str]:
    return [x for x in os.listdir(Path(path).parent.parent)]


def test_pane(top: Path) -> None:
    ui = session(top, "pane")
    ui.wait("hello.txt")
    path = ui.edit('echo MORE >> "$f"')
    assert re.fullmatch(r"/tmp/duop-\d+-\d+/edit_\d+/hello\.txt", path), path
    ui.wait("Saved on the server")
    assert ui.f.read_bytes() == b"HELLO FROM THE SERVER\nMORE\n" and not folder(path), folder(path)
    ui.edit(":")
    ui.wait("Not changed")
    assert not folder(path)
    kept = ui.edit('echo LOST > "$f"; false')
    ui.wait("Your version: " + kept)
    assert "MORE" in ui.f.read_text() and Path(kept).read_text() == "LOST\n"
    ui.edit('mv "$f" "$f~"; echo NEW > "$f"; rm "$f~"')
    ui.wait("Saved on the server")
    assert ui.f.read_text() == "NEW\n"
    ui.end()
    print("[PASS] SE4. the change goes back, no copy is left; an editor that fails saves nothing")


def test_changed(top: Path) -> None:
    ui = session(top, "changed")
    ui.wait("hello.txt")
    theirs = f'echo THEIRS > {ui.f}; echo MINE > "$f"'
    kept = ui.edit(theirs)
    ui.wait("Replace it with your version?")
    ui.keys(TAB, ENTER)
    ui.wait("Your version: " + kept, "Replace it")
    assert ui.f.read_text() == "THEIRS\n" and Path(kept).read_text() == "MINE\n" and folder(kept) == [Path(kept).parent.name]
    path = ui.edit(theirs.replace('THEIRS', 'AGAIN'))
    ui.wait("Replace it with your version?")
    ui.keys(ENTER)
    ui.wait("Saved on the server", "Replace it")
    assert ui.f.read_text() == "MINE\n" and not Path(path).exists()
    ui.end()
    print("[PASS] SE5. a file that changed meanwhile: a question, and no work is lost")


def test_trouble(top: Path) -> None:
    ui = session(top, "refused", "readonly")
    ui.wait("hello.txt")
    kept = ui.edit('echo MINE > "$f"')
    ui.wait("Your version: " + kept)
    assert Path(kept).read_text() == "MINE\n" and "HELLO" in ui.f.read_text()
    ui.end()
    ui = session(top, "login")
    ui.wait("hello.txt")
    ui.goto("sftp://me@pass/home/me")
    ui.wait(ASK)
    ui.keys(ENTER)
    ui.wait("password:")
    ui.keys(b"sesame\n")
    ui.wait("me@pass", ASK)
    ui.edit(f'rm {ui.b.t}/connected-pass; echo MINE > "$f"')            # the connection ends while the editor is open
    ui.wait(ASK)
    ui.keys(ENTER)
    ui.wait("password:")
    ui.keys(b"sesame\n")
    ui.wait("Saved on the server", ASK)
    assert ui.f.read_text() == "MINE\n"
    ui.end()
    print("[PASS] SE6. a server that refuses, a login in the middle: the work is kept")


def test_own(top: Path) -> None:
    os.environ["EDITOR"] = ""
    ui = Edit(top, "own2")
    ui.wait("hello.txt")

    def change(*keys: bytes) -> None:
        ui.on("hello.txt")
        ui.keys(F4)
        ui.wait("^S ")
        assert "sftp://" in ui.s.vt.row_text(0)
        ui.keys(*keys)

    change(b"MY ", b"\x13", b"\x1b[21~")
    ui.wait("Saved on the server", "^S ")
    assert ui.f.read_bytes() == b"MY HELLO FROM THE SERVER\n"
    change(b"\x1b[21~")
    ui.wait("Not changed", "^S ")
    change(b"x", b"\x1b[21~", b"n")
    ui.wait("Not changed", "^S ")
    change(b"x", b"\x1b[21~")
    ui.f.write_text("THEIRS\n")
    ui.keys(ENTER)
    ui.wait("Replace it with your version?")
    ui.keys(ENTER)
    ui.wait("Saved on the server", "Replace it")
    assert ui.f.read_bytes() == b"xMY HELLO FROM THE SERVER\n"
    ui.end()
    print("[PASS] SE7. the editor of Duop on a file of a server")


def main() -> None:
    for test in (test_worker, test_pane, test_changed, test_trouble, test_own):
        if len(sys.argv) < 2 or test.__name__ in sys.argv[1:]:
            with tempfile.TemporaryDirectory(prefix="se_") as d:
                test(Path(d).resolve())
    print("ALL SFTP EDIT TESTS PASSED.")


if __name__ == "__main__":
    main()
