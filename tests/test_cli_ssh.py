#!/usr/bin/env python3
"""`duop ssh [user@]host [path]` (src/app/cli_ssh*.c) against a stand-in ssh that runs the remote command in a shell with a HOME of its own.
A real server is tests/ssh_real.py; here every answer of a server can be made up.

SS1 first run: binary, language pack and layouts are copied, checked by SHA-256 and started; second run: nothing is copied
SS2 the path, --lang and COLORTERM arrive as they are: blanks, quotes, $(...), a leading '-', ~/
SS3 a damaged, foreign or half copy is replaced; a transfer cut in the middle leaves no file under the real name
SS4 what a server can lack: another system, an unknown machine, no sha256 tool, no room to write, no execution, a folder of someone else
SS5 another machine type: --binary, the kept download, the question, a wrong checksum
SS6 options of ssh are passed on, a host that looks like an option is refused, the exit status is that of the server
SS7 --clean removes what was copied and nothing else; --dir; login noise in front of the answers
SS8 every remote command is safe for sh, csh and fish quoting
SS9 what is typed ahead reaches Duop, not the steps before it
"""

import hashlib
import os
import pty
import select
import shutil
import signal
import stat
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DUOP = ROOT / "duop"
VER = (ROOT / "VERSION").read_text().strip()

FAKE = r'''#!/usr/bin/env python3
import json, os, subprocess, sys
a = sys.argv[1:]
log = os.environ["FAKE_LOG"]
opts, i = [], 0
while i < len(a) and a[i] != "--" and a[i].startswith("-"):
    two = a[i] in ("-o", "-p", "-i", "-J", "-F", "-l", "-c", "-O")
    opts.append(a[i:i + 2] if two else [a[i]])
    i += 2 if two else 1
if i < len(a) and a[i] == "--":
    i += 1
host, cmd = a[i], a[i + 1:]
with open(log, "a") as f:
    f.write(json.dumps({"opts": opts, "host": host, "cmd": cmd}) + "\n")
if ["-O", "exit"] in opts:
    sys.exit(0)
if os.environ.get("FAKE_REFUSE"):
    print("Permission denied (publickey).", file=sys.stderr)
    sys.exit(255)
assert len(cmd) == 1
env = {"HOME": os.environ["FAKE_HOME"], "PATH": os.environ.get("FAKE_PATH", "/usr/bin:/bin"), "TERM": "xterm"}
if os.environ.get("FAKE_BANNER"):
    print("Welcome! duop-ssh is not here", flush=True)
stdin = None
if "-T" in [o[0] for o in opts] and "cat >" not in cmd[0]:
    os.read(0, 4096)                                                  # ssh reads its input at once
if os.environ.get("FAKE_CUT") and "cat >" in cmd[0]:
    data = sys.stdin.buffer.read()[:1000]
    stdin = subprocess.PIPE
p = subprocess.Popen([os.environ.get("FAKE_SHELL", "/bin/sh"), "-c", cmd[0]], env=env, cwd=env["HOME"], stdin=stdin)
if stdin:
    p.communicate(data)
sys.exit(p.wait() if p.returncode is None else p.returncode)
'''


class Box:
    """a user with a stand-in ssh, and the home of a server"""

    def __init__(self, top: Path, name: str):
        self.top = top / name
        self.home, self.server, self.bin = self.top / "me", self.top / "server", self.top / "bin"
        for d in (self.home, self.server, self.bin):
            d.mkdir(parents=True)
        self.log = self.top / "log"
        self.exe("ssh", FAKE, self.bin)
        self.srv = f"{self.server}/.cache/duop/{VER}"

    def exe(self, name: str, text: str, where: Path) -> None:
        p = where / name
        p.write_text(text)
        p.chmod(0o755)

    def tools(self, names: str, **scripts: str) -> str:
        """a PATH of the server that has only these programs, and these scripts"""
        d = Path(tempfile.mkdtemp(dir=self.top))
        for n in names.split():
            (d / n).symlink_to(shutil.which(n))
        for n, text in scripts.items():
            self.exe(n, "#!/bin/sh\n" + text + "\n", d)
        return str(d)

    def run(self, *args: str, tty: str = "", **env: str) -> tuple[int, str, list]:
        import json
        self.log.write_text("")
        e = {"HOME": str(self.home), "PATH": f"{self.bin}:/usr/bin:/bin", "FAKE_LOG": str(self.log), "FAKE_HOME": str(self.server),
             "TMPDIR": str(self.top), "LANG": "en_US.UTF-8", **env}
        e = {k: v for k, v in e.items() if v != "-"}
        if tty:
            code, out = self.in_tty([str(DUOP), "ssh", *args], e, tty)
        else:
            began = time.time() - 0.1
            p = subprocess.Popen([str(DUOP), "ssh", *args], env=e, cwd=self.top, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                 stderr=subprocess.STDOUT)
            code, out = 0, p.communicate(timeout=60)[0].decode()
            code = p.returncode
            own = Path(f"/tmp/duop-{os.getuid()}-{p.pid}")              # an older one is from another Duop that had this pid
            assert not own.exists() or own.stat().st_mtime < began, "the temporary folder stayed"
        return code, out, [json.loads(x) for x in self.log.read_text().splitlines()]

    def in_tty(self, argv: list, env: dict, typed: str) -> tuple[int, str]:
        pid, fd = pty.fork()
        if pid == 0:
            os.chdir(self.top)
            os.execve(argv[0], argv, env)
        os.write(fd, typed.encode())
        out = b""
        while True:
            if not select.select([fd], [], [], 30)[0]:
                os.kill(pid, signal.SIGKILL)
                raise AssertionError(("no end after 30 s", out[-400:]))
            try:
                b = os.read(fd, 4096)
            except OSError:
                break
            if not b:
                break
            out += b
        os.close(fd)
        return os.waitstatus_to_exitcode(os.waitpid(pid, 0)[1]), out.decode()


def sha(p: Path | str) -> str:
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()


def copies(log: list) -> int:
    return sum("cat >" in x["cmd"][0] for x in log if x["cmd"])


def test_first(top: Path) -> None:
    b = Box(top, "first")
    code, out, log = b.run("me@srv", "--version-please", LANG="uk_UA.UTF-8")       # the last command starts Duop: without a terminal it leaves at once
    assert code == 0, (code, out)
    assert sha(f"{b.srv}/duop") == sha(DUOP)
    assert stat.S_IMODE(os.stat(f"{b.srv}/duop").st_mode) == 0o700
    assert sha(f"{b.srv}/lang/uk.lang") == sha(ROOT / "lang/uk.lang") and sha(f"{b.srv}/layouts/uk.layout") == sha(ROOT / "layouts/uk.layout")
    assert copies(log) == 3 and all(x["host"] == "me@srv" for x in log), log
    assert "srv" in out and "Копі" in out, out
    code, out, log = b.run("me@srv", LANG="uk_UA.UTF-8")
    assert code == 0 and copies(log) == 0 and out == "", (code, out, log)
    left = [str(p.relative_to(b.srv)) for p in Path(b.srv).rglob("*") if p.is_file()]
    assert sorted(left) == ["duop", "lang/uk.lang", "layouts/uk.layout"], left
    en = Box(top, "english")
    assert en.run("srv")[0] == 0 and not Path(en.srv, "lang").exists()
    print("[PASS] SS1. copied once, checked, started; the language pack goes with it")


def spy(b: Box, code: int = 0) -> Path:
    """the server has a spy as its Duop, and a sha256sum that takes it for the real one"""
    d = Path(b.srv)
    d.mkdir(parents=True, exist_ok=True)
    seen = b.top / "seen"
    b.exe("duop", f'#!/bin/sh\nprintf "%s\\0" "$COLORTERM" "$@" > "{seen}"\nexit {code}\n', d)
    b.spy_path = b.tools("uname cat mkdir chmod mv rm rmdir env sh", 
                         sha256sum=f'/usr/bin/tee "{b.top}/in" | /usr/bin/grep -q "^printf .*COLORTERM" && echo "{sha(DUOP)}  -" || /usr/bin/sha256sum "{b.top}/in"')
    return seen


def test_args(top: Path) -> None:
    b = Box(top, "args")
    seen = spy(b)
    for given, want in (("/srv/my files", None), ("it's \"$(touch x)\" `id` \\ & ;|*?", None), ("-rf", "./-rf"), ("~/a b", f"{b.server}/a b"),
                        ("~", str(b.server)), ("~root", None), ("їжак", None), ("", "")):
        code, out, log = b.run("srv", given, FAKE_PATH=b.spy_path, COLORTERM="true'color")
        got = seen.read_bytes().decode().split("\0")[:-1]
        want = given if want is None else want
        assert code == 0 and got == ["true'color"] + ([want] if want else []), (given, got, out)
    b.run("--lang", "uk", "srv", "/x", FAKE_PATH=b.spy_path, COLORTERM="-", LANG="C")
    got = seen.read_bytes().decode().split("\0")[:-1]
    assert got[0] == "" and got[1] == "--lang" and got[2].lower() in ("uk", "ua") and got[3] == "/x", got
    assert not (b.server / "x").exists() and not (b.top / "x").exists()
    print("[PASS] SS2. path, language and colours arrive as they are")


def test_damaged(top: Path) -> None:
    b = Box(top, "damaged")
    assert b.run("srv")[0] == 0
    f = Path(b.srv, "duop")
    for bad in (b"", b"#!/bin/sh\nexit 0\n", DUOP.read_bytes()[:-1] + b"?"):
        f.write_bytes(bad)
        code, out, log = b.run("srv")
        assert code == 0 and sha(f) == sha(DUOP) and copies(log) == 1, (code, out)
    f.unlink()
    code, out, log = b.run("srv", FAKE_CUT="1")
    assert code == 2 and "SHA-256" in out, (code, out)
    assert not [p for p in Path(b.srv).rglob("duop*")], "a part of a file was left"
    code, out, _ = b.run("srv", FAKE_REFUSE="1")
    assert code == 255 and "Permission denied" in out, (code, out)
    print("[PASS] SS3. damaged and cut copies never start")


def test_lacks(top: Path) -> None:
    b = Box(top, "lacks")
    base = "cat mkdir chmod mv rm rmdir env sh"
    cases = [
        (b.tools(base + " sha256sum", uname='[ "$1" = -s ] && echo FreeBSD || echo amd64'), "FreeBSD"),
        (b.tools(base + " sha256sum", uname='[ "$1" = -s ] && echo Linux || echo riscv64'), "riscv64"),
        (b.tools(base + " sha256sum", uname='[ "$1" = -s ] && echo Linux || printf "x\\033[31m;rm"'), "x"),
        (b.tools(base + " uname"), "sha256sum"),
        (b.tools(base.replace("mkdir ", "") + " uname sha256sum", mkdir="exit 1"), ".cache/duop"),
        (b.tools(base.replace("cat ", "") + " uname sha256sum", cat="exit 1"), ".cache/duop"),
    ]
    for path, word in cases:
        code, out, _ = b.run("srv", FAKE_PATH=path)
        assert code == 2 and word in out and "\033" not in out, (word, code, out)
        assert not list(b.server.rglob("duop*/**/*")) or not [p for p in b.server.rglob("*") if p.is_file()], word
    # execution forbidden: the copy is right, but does not start
    code, out, _ = b.run("srv", FAKE_PATH=b.tools(base.replace("chmod ", "") + " uname sha256sum", chmod="exit 0"))
    assert code == 2 and "--dir" in out and "sftp://" in out, (code, out)
    # neither a shell nor an answer
    code, out, _ = b.run("srv", FAKE_SHELL="/bin/true")
    assert code == 2 and out.strip(), (code, out)
    # /proc belongs to root
    if os.getuid():
        (b.top / "root").symlink_to("/")
        code, out, _ = b.run("--dir", "/proc/1/nowhere", "srv")
        assert code == 2, (code, out)
    code, out, _ = b.run("srv", PATH="/nonexistent")
    assert code == 2 and "ssh" in out, (code, out)
    print("[PASS] SS4. a server that cannot run Duop is told apart, nothing is left there")


def other_arch() -> tuple[str, int]:
    return ("aarch64", 183) if os.uname().machine == "x86_64" else ("x86_64", 62)


def test_other_machine(top: Path) -> None:
    arch, code_ = other_arch()
    b = Box(top, "machine")
    data = bytearray(DUOP.read_bytes())
    struct.pack_into("<H", data, 18, code_)
    alien = b.top / "alien"
    alien.write_bytes(data)
    path = b.tools("cat mkdir chmod mv rm rmdir env sh sha256sum", uname=f'[ "$1" = -s ] && echo Linux || echo {arch}')
    # a server of the other machine: the file arrives whole (its sum is checked before it is started), then cannot start here
    code, out, log = b.run("--binary", str(alien), "srv", FAKE_PATH=path)
    assert code == 2 and copies(log) == 1 and "--dir" in out, (code, out)
    code, out, log = b.run("--binary", str(DUOP), "srv", FAKE_PATH=path)
    assert code == 2 and copies(log) == 0 and arch in out, (code, out)
    code, out, log = b.run("--binary", str(ROOT / "README.md"), "srv", FAKE_PATH=path)
    assert code == 2 and copies(log) == 0, (code, out)
    # without a terminal nobody is asked and nothing is downloaded
    code, out, log = b.run("srv", FAKE_PATH=path)
    assert code == 2 and copies(log) == 0 and "--binary" in out, (code, out)
    code, out, log = b.run("srv", FAKE_PATH=path, tty="n\n")
    assert code == 2 and copies(log) == 0 and "github.com" in out, (code, out)
    # kept from an earlier download: checked against its sums every time
    kept = b.home / ".cache/duop" / VER
    kept.mkdir(parents=True)
    (kept / f"duop-linux-{arch}").write_bytes(data)
    (kept / "SHA256SUMS").write_text(f"{'0' * 64}  duop-linux-other\n{sha(alien)}  duop-linux-{arch}\n")
    code, out, log = b.run("srv", FAKE_PATH=path)
    assert code == 2 and copies(log) == 1 and "github.com" not in out, (code, out)
    (kept / "SHA256SUMS").write_text(f"{'0' * 64}  duop-linux-{arch}\n")
    code, out, log = b.run("srv", FAKE_PATH=path)
    assert code == 2 and copies(log) == 0, (code, out)
    print("[PASS] SS5. another machine type: only a file that fits and whose sum is right")


def test_options(top: Path) -> None:
    b = Box(top, "options")
    seen = spy(b, 7)
    code, _, log = b.run("-p", "2222", "-i", "key file", "-J", "jump", "-o", "Compression=yes", "-4", "me@srv", "/etc", FAKE_PATH=b.spy_path)
    assert code == 7 and seen.exists()
    for x in log:
        for want in (["-p", "2222"], ["-i", "key file"], ["-J", "jump"], ["-o", "Compression=yes"], ["-4"]):
            assert want in x["opts"], x
        assert x["host"] == "me@srv"
    assert ["-t"] in [x for x in log if x["cmd"]][-1]["opts"]
    masters = {tuple(o) for x in log for o in x["opts"] if o[0] == "-o" and o[1].startswith("ControlPath=")}
    assert len(masters) == 1 and log[-1]["opts"].count(["-O", "exit"]) == 1, log
    for bad in ((), ("-p",), ("--wrong", "srv"), ("srv", "a", "b"), ("",), ("--", "-oProxyCommand=touch x")):
        code, out, log = b.run(*bad)
        assert code == 64 and not log and out.strip(), (bad, code, out, log)
    code, out, log = b.run("--help")
    assert code == 0 and "duop ssh" in out and not log
    assert not (b.top / "x").exists()
    print("[PASS] SS6. options go to ssh, one connection serves all, wrong use is refused")


def test_typed_ahead(top: Path) -> None:
    b = Box(top, "typed")
    spy(b)
    # the first line makes the made-up sha256sum of spy() take it for Duop
    b.exe("duop", f'#!/bin/sh\nprintf "" "$COLORTERM"\nread x; echo "$x" > "{b.top}/typed"\n', Path(b.srv))
    code, out, _ = b.run("srv", FAKE_PATH=b.spy_path, tty="hello\n")
    assert code == 0 and (b.top / "typed").read_text() == "hello\n", (code, out)
    print("[PASS] SS9. what is typed ahead reaches Duop, not the steps before it")


def test_clean(top: Path) -> None:
    b = Box(top, "clean")
    code, out, _ = b.run("--clean", "srv", LANG="uk_UA", FAKE_BANNER="1")
    assert code == 0, (code, out)
    assert not Path(b.srv).parent.exists() and (b.server / ".cache").exists(), list(b.server.rglob("*"))
    assert b.run("srv")[0] == 0
    Path(b.srv, "mine.txt").write_text("keep")
    assert b.run("--clean", "srv")[0] == 0
    assert [p.name for p in Path(b.srv).rglob("*")] == ["mine.txt"]
    d = b.server / "a b's"
    assert b.run("--dir", str(d), "srv")[0] == 0
    assert sha(d / "duop" / VER / "duop") == sha(DUOP)
    print("[PASS] SS7. --clean, --dir, a banner before the answers")


def test_quoting(top: Path) -> None:
    b = Box(top, "quoting")
    _, _, log = b.run("--clean", "srv", "/x", LANG="uk_UA")
    n = 0
    for x in log:
        if not x["cmd"]:
            continue
        c = x["cmd"][0]
        script = c.split("'")[1]
        assert c.startswith("exec sh -c '") and not set(script) & set("!\\\n"), c
        n += 1
        for shell in ("dash", "bash", "busybox"):
            if shutil.which(shell):
                argv = [shell, *(["sh"] if shell == "busybox" else []), "-n", "-c", script]
                assert subprocess.run(argv, capture_output=True).returncode == 0, (shell, script)
    assert n >= 6, n
    print("[PASS] SS8. remote commands are plain for every login shell")


def main() -> None:
    top = Path(tempfile.mkdtemp(prefix="cli_ssh_"))
    try:
        for t in (test_first, test_args, test_damaged, test_lacks, test_other_machine, test_options, test_typed_ahead, test_clean, test_quoting):
            t(top)
    finally:
        shutil.rmtree(top, ignore_errors=True)
    print("ALL DUOP SSH TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
