#!/usr/bin/env python3
"""`duop ssh` against a real sshd: not in `make test`, because it needs one.

    python3 tests/ssh_real.py                              starts /usr/sbin/sshd as this user on 127.0.0.1, files go to a temporary --dir
    python3 tests/ssh_real.py PORT KEY USER                a server that is already there, files go to its ~/.cache

Visits the server twice in a terminal, looks for the interface, leaves with F10; then --clean; then a connection cut while Duop runs.
"""

import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pty_session import PtySession  # noqa: E402

DUOP = str(Path(__file__).resolve().parent.parent / "duop")
F10 = b"\x1b[21~"


def own_server(top: Path) -> tuple[subprocess.Popen, str, str]:
    for name in ("host", "me"):
        subprocess.run(["ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-f", str(top / name)], check=True)
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        port = str(s.getsockname()[1])
    (top / "conf").write_text(f"Port {port}\nListenAddress 127.0.0.1\nHostKey {top}/host\nAuthorizedKeysFile {top}/me.pub\nStrictModes no\n"
                              f"UsePAM no\nPidFile none\nPasswordAuthentication no\nSubsystem sftp internal-sftp\n")
    p = subprocess.Popen(["/usr/sbin/sshd", "-D", "-e", "-f", str(top / "conf")], stderr=open(top / "log", "w"))
    for _ in range(100):
        with socket.socket() as s:
            if s.connect_ex(("127.0.0.1", int(port))) == 0:
                return p, port, str(top / "me")
        time.sleep(0.05)
    raise RuntimeError((top / "log").read_text())


def visit(args: list[str], env: dict, during=None) -> tuple[int, float]:
    """one session until the panes of /etc are drawn; the exit status and the seconds to that frame"""
    start = time.monotonic()
    s = PtySession(DUOP, ["ssh", *args], cols=110, rows=30, extra_env=env)
    while not ("0Quit" in s.vt.full_text() and "<DIR>" in s.vt.full_text()):
        s.drain(0.05)
        assert time.monotonic() - start < 12, s.vt.full_text()
    shown = time.monotonic() - start
    if during:
        during(s)
    else:
        s.send(F10, 0.3)
    return s.wait_exit(15), shown


def masters(pid: int) -> list[int]:
    """the shared connection of the Duop with this pid (its socket is /tmp/duop-<uid>-<pid>/ssh-<pid>)"""
    out = subprocess.run(["pgrep", "-f", f"^ssh: /tmp/duop-{os.getuid()}-{pid}/"], capture_output=True, text=True).stdout
    return [int(x) for x in out.split()]


def main() -> None:
    top = Path(tempfile.mkdtemp(prefix="ssh_real_"))
    server = None
    try:
        if sys.argv[1:]:
            port, key, user = sys.argv[1:4]
            place, base = [], "$HOME/.cache"
        else:
            server, port, key = own_server(top)
            user = subprocess.check_output(["id", "-un"], text=True).strip()
            place, base = ["--dir", str(top / "server")], str(top / "server")
        env = {"COLORTERM": "truecolor"}
        ssh = ["-F", "/dev/null", "-p", port, "-i", key, "-o", "StrictHostKeyChecking=no", "-o", "UserKnownHostsFile=/dev/null", "-o", "LogLevel=ERROR"]
        to = [*place, *ssh, f"{user}@127.0.0.1", "/etc"]

        def files() -> list[str]:
            cmd = f'find {base}/duop -type f'
            return subprocess.run(["ssh", *ssh, f"{user}@127.0.0.1", cmd], stdin=subprocess.DEVNULL, capture_output=True, text=True).stdout.split()

        code, t1 = visit(to, env)
        assert code == 0, code
        there = files()
        assert any(re.search(r"/duop/[\d.]+/duop$", f) for f in there), there
        code, t2 = visit(to, env)
        assert code == 0 and files() == there, code
        print(f"[PASS] R1. first visit: {t1:.2f} s to the first frame, second: {t2:.2f} s")
        code, _ = visit(["--clean", *to], env)
        assert code == 0 and files() == [], (code, files())
        print("[PASS] R2. --clean leaves no file")

        pids = []

        def cut(s: PtySession) -> None:
            found = masters(s.pid)
            pids.append(s.pid)
            assert found, "no shared connection"
            for pid in found:
                os.kill(pid, signal.SIGKILL)

        code, _ = visit(to, env, cut)
        assert code != 0, code
        time.sleep(0.3)
        assert not masters(pids[0]), "an ssh stayed behind"
        assert not Path(f"/tmp/duop-{os.getuid()}-{pids[0]}").exists(), "a temporary folder stayed behind"
        print(f"[PASS] R3. a cut connection ends Duop here with {code}, no ssh stays behind")
    finally:
        if server:
            server.terminate()
            server.wait()
        shutil.rmtree(top, ignore_errors=True)


if __name__ == "__main__":
    main()
