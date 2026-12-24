#!/usr/bin/env python3
"""packages/duop-vfs-rclone, against a stand-in for rclone (tests/rclone_fake.py) and, where rclone is installed, the real one.

RC1 every call of the contract on a storage with folders and on one without empty folders
RC2 an address is a remote and a path below it, never an option, a connection or another remote; the environment does not change what is done
RC3 what is not shown is said: names that are there twice, links, names that are none; a password of the configuration, no rclone, no remotes
RC4 a file that rclone cuts, leaves out or cannot store is a failure; an rclone before 1.63 writes under another name first; progress
RC5 the worker of Duop copies and moves trees there and back
RC6 the real rclone: files of this computer, WebDAV, SFTP, S3
"""

import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rclone_fake  # noqa: E402
import test_sftp_write as W  # noqa: E402
from test_vfs_packages import DUOP, MTIME, ROOT, Box, build_vfs_pkgs, put  # noqa: E402

RCLONE = shutil.which("rclone")


def ready(b: Box) -> Box:
    shutil.rmtree(b.pk, ignore_errors=True)
    subprocess.run([DUOP, "pkg", "install", str(build_vfs_pkgs.build("duop-vfs-rclone", b.t / "dist"))], env=b.env, check=True, capture_output=True)
    (b.pk / "duop-vfs-rclone/duop-vfs-rclone").chmod(0o755)              # Duop does it at the first call
    (b.bin / "rclone").write_text(f"#!{sys.executable}\nimport sys\nsys.path.insert(0, {str(ROOT / 'tests')!r})\nimport rclone_fake\nrclone_fake.fake_rclone()\n")
    (b.bin / "rclone").chmod(0o755)
    return b


def do(b: Box, status: int, words: str, *args: str, **env: str) -> None:
    r = b.call("rclone", *args, **env)
    assert r.returncode == status and words.encode() in r.stderr and len(r.stderr.splitlines()) == bool(words or status), (args, r)
    assert all(x.isdigit() for x in r.stdout.split()), r.stdout


def contract(b: Box, at: str, flat: bool = False, times: bool = True, **env: str) -> None:
    """at: an empty folder that is there"""
    new, big = b.t / f"new{threading.get_ident()}", os.urandom(300_000)

    def go(status: int, words: str, *args: str) -> None:
        do(b, status, words, *args, **env)

    put(new, big)
    for name in ("a b;$(id)", "ünï.txt", "50% %41", "-n", "sub/deep/x"):
        uri = f"{at}/{name.replace('%4', '%254')}"
        go(0, "", "WRITE", uri, str(new), "new")
        assert b.cat(uri, **env) == big, name
    got = b.ls(at, **env)
    assert set(got) == {b"a b;$(id)", "ünï.txt".encode(), b"50% %2541", b"-n", b"sub"} and got[b"-n"][0] == len(big) and got[b"sub"][2], got
    assert not times or got[b"-n"][1] == MTIME, got
    f = f"{at}/-n"
    put(new, b"")
    go(17, "there is something", "WRITE", f, str(new), "new")
    go(17, "there is a folder", "WRITE", f"{at}/sub", str(new), "new")
    go(1, "a folder is in the way", "WRITE", f"{at}/sub", str(new), "replace")
    go(0, "", "WRITE", f, str(new), "replace")
    assert b.cat(f, **env) == b""
    put(new, b"other, as long as it was")
    go(0, "", "WRITE", f, str(new), "replace")
    put(new, b"OTHER, as long as it was")
    go(0, "", "WRITE", f, str(new), "replace")
    assert b.cat(f, **env) == b"OTHER, as long as it was", "the same size and time is no reason to leave it out"
    go(0, "no empty folders" if flat else "", "MKDIR", f"{at}/made")
    assert (b"made" in b.ls(at, **env)) != flat
    go(17, "there is something", "MKDIR", f"{at}/sub")
    go(17, "there is something", "MKDIR", f)
    go(1, "rclone: ", "REMOVE", f"{at}/sub")
    assert b.cat(f"{at}/sub/deep/x", **env) == big, "a folder that is not empty stays"
    go(17, "there is something", "RENAME", f"{at}/sub", f)
    go(1, "into itself", "RENAME", f"{at}/sub", f"{at}/sub/deep/new")
    go(0, "", "RENAME", f"{at}/sub", f"{at}/moved")
    go(0, "", "RENAME", f, f"{at}/moved/m")
    got = b.ls(at, **env)
    assert b"moved" in got and b"sub" not in got and b"-n" not in got and set(b.ls(f"{at}/moved", **env)) == {b"deep", b"m"}, got
    assert b.cat(f"{at}/moved/deep/x", **env) == big
    go(0, "", "REMOVE", f"{at}/ünï.txt")
    go(0, "", "REMOVE", f"{at}/moved", "all")
    go(1, "no such file", "REMOVE", f"{at}/moved", "all")
    go(1, "no such file", "RENAME", f"{at}/moved", f"{at}/x")
    if not flat:
        go(0, "", "REMOVE", f"{at}/made")
    got = b.ls(at, **env)
    assert set(got) == {b"a b;$(id)", b"50% %2541"}, got
    b.fails(f"{at}/none", "no such file", "READ", **env)


def test_contract(b: Box) -> None:
    for remote in ("disk", "flat"):
        (b.root / remote / "top").mkdir(parents=True)
        put(b.root / remote / "top/keep", b"") if remote == "flat" else None
        if remote == "flat":
            (b.root / "flat/w").mkdir()
        contract(b, f"rclone://{remote}/{'w' if remote == 'flat' else 'top'}", remote == "flat")
    print("[PASS] RC1. every call, on a storage with folders and on one without")


def test_address(b: Box) -> None:
    (b.root / "disk").mkdir()
    put(b.root / "disk/f", b"f")
    put(b.t / "new", b"x")
    b.log.unlink(missing_ok=True)
    for bad in ("-v/x", "disk:/x", ":local:/x", ":local,copy_links/x", "disk,x=y/x", "disk:x/y"):
        b.fails(f"rclone://{bad}", "not the name of a remote")
    for bad in ("..", "../x", "a/%2e%2e/b", "a//b", "a/./b"):
        do(b, 1, "not a path below", "REMOVE", f"rclone://disk/{bad}", "all")
    b.fails(b"rclone://disk/\xff", "UTF-8")
    assert not b.log.exists(), "rclone was not even started"
    for verb in (["REMOVE", "rclone://disk", "all"], ["REMOVE", "rclone://disk/", "all"], ["MKDIR", "rclone://disk"], ["RENAME", "rclone://disk/f", "rclone://disk/"]):
        do(b, 1, "rclone config", *verb)
    do(b, 1, "same remote", "RENAME", "rclone://disk/f", "rclone://other/f")
    assert (b.root / "disk/f").exists()
    do(b, 0, "", "WRITE", "rclone://disk/g", str(b.t / "new"), "new", RCLONE_DRY_RUN="true", RCLONE_FILTER_FROM="/x", RCLONE_LOG_FILE="/x")
    assert (b.root / "disk/g").read_bytes() == b"x"
    print("[PASS] RC2. an address names a remote and a path below it")


def test_shown(b: Box) -> None:
    d = b.root / "twice"
    put(d / "same", b"1")
    put(d / "one", b"1")
    os.symlink("one", d / "link")
    got = b.ls("rclone://twice")
    note = [n.decode() for n in got if n.startswith(b"(")]
    assert set(got) - {n.encode() for n in note} == {b"one"} and all(w in note[0] for w in ("1 names are there more than once", "1 names are not UTF-8", "1 links")) and "1 not shown" in note[1], got
    r = b.call("rclone", "LIST", "rclone://twice", DUOP_VFS_JOB="1")
    assert r.returncode == 0 and b"more than once" in r.stderr and r.stdout.count(b"\t0\t0\n") == 0, r
    (b.root / "bad:name").mkdir()
    assert b.ls("rclone://") == {b"twice": (0, 0, True)}
    b.fails("rclone://gone/x", "didn't find section")
    b.fails("rclone://", "RCLONE_PASSWORD_COMMAND", FAKE_LOCKED="1")
    os.symlink(sys.executable, b.t / "python3")
    b.fails("rclone://", "rclone is not installed", PATH=str(b.t))
    (b.t / "none").mkdir()
    b.fails("rclone://", "rclone config", FAKE_ROOT=str(b.t / "none"))
    print("[PASS] RC3. what is not shown is said")


def test_trouble(b: Box) -> None:
    for d in ("cut", "skips", "full", "slow", "disk"):
        put(b.root / d / "f", b"old content")
    new = b.t / "new"
    put(new, b"new")
    b.fails("rclone://cut/f", "ended early", "READ")
    b.fails("rclone://cut", "not a regular file", "READ")
    do(b, 1, "did not copy", "WRITE", "rclone://skips/f", str(new), "replace")
    for version in ("v1.68.2", "v1.60.1-DEV"):
        do(b, 1, "no space left", "WRITE", "rclone://full/f", str(new), "replace", FAKE_VERSION=version)
        assert (b.root / "full/f").read_bytes() == b"old content" and os.listdir(b.root / "full") == ["f"]
        b.log.unlink()
        do(b, 0, "", "WRITE", "rclone://disk/f", str(new), "replace", FAKE_VERSION=version)
        assert (b.root / "disk/f").read_bytes() == b"new" and os.listdir(b.root / "disk") == ["f"]
        assert (".duop-part." in b.log.read_text()) == (version == "v1.60.1-DEV")
        put(b.root / "disk/f", b"old content")
    r = b.call("rclone", "WRITE", "rclone://slow/f", str(new), "replace")
    assert r.returncode == 0 and {b"1000", b"3000"} & set(r.stdout.split()), r
    b.fails("rclone://disk/f", "larger than", "READ", DUOP_VFS_MAX_MB="-1")
    print("[PASS] RC4. no file that is not whole")


def trees(b: Box, exe: Path, at: str, flat: bool, **env: str) -> None:
    """RC5: at is a folder that is there"""
    here = b.t / f"here{threading.get_ident()}"
    files = {"t/big": os.urandom(400_000), "t/s/ü 1": b"one", "t/s/d/50%25": b"", "t/z": b"z"}
    for name, data in files.items():
        put(here / name, data)

    def run(op: str, src: str, dst: str) -> str:
        return subprocess.run([str(exe), "none", "0", op, src, dst, "t"], env={**b.env, **env, "XDG_STATE_HOME": str(b.t / "state")}, capture_output=True, text=True, timeout=110).stdout

    def same(top: Path) -> bool:
        return {str(p.relative_to(top)): p.read_bytes() for p in top.rglob("*") if p.is_file()} == files

    out = run("MOVE", str(here), at)
    assert out.startswith("result 0 skipped 0 ") and not (here / "t").exists(), out
    out = run("COPY", at, str(here))
    assert out.startswith("result 0 skipped 0 ") and same(here), out
    shutil.rmtree(here / "t")
    out = run("MOVE", at, str(here))
    assert out.startswith("result 0 skipped 0 ") and same(here) and b"t" not in b.ls(at, **env), out


def test_worker(b: Box) -> None:
    exe = W.build("x86_64", b.t / "x")
    for remote in ("disk", "flat"):
        put(b.root / remote / "w/keep", b"")
        trees(b, exe, f"rclone://{remote}/w", remote == "flat")
    print("[PASS] RC5. trees there and back")


def free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def test_real(b: Box) -> None:
    if not RCLONE:
        print("[SKIP] RC6. rclone is not installed")
        return
    (b.bin / "rclone").unlink()
    (b.bin / "rclone").symlink_to(RCLONE)
    served, conf = b.t / "served", b.t / "rclone.conf"
    s3 = rclone_fake.serve_s3()
    threading.Thread(target=s3.serve_forever, daemon=True).start()
    text, procs = f"[files]\ntype = alias\nremote = {b.t}/files\n[s3]\ntype = s3\nprovider = Other\nendpoint = http://127.0.0.1:{s3.server_port}\naccess_key_id = a\nsecret_access_key = b\nregion = x\n", []
    try:
        for kind in ("webdav", "sftp"):
            port = free_port()
            (served / kind / "w").mkdir(parents=True)
            call = [RCLONE, "--config", "/dev/null", "serve", kind, "--addr", f"127.0.0.1:{port}", *(["--user", "u", "--pass", "p"]), str(served / kind)]
            procs.append(subprocess.Popen(call, env=b.env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
            secret = subprocess.run([RCLONE, "obscure", "p"], capture_output=True, text=True, check=True).stdout.strip()
            text += f"[{kind}]\ntype = {kind}\nuser = u\npass = {secret}\n" + (f"url = http://127.0.0.1:{port}\nvendor = other\n" if kind == "webdav" else f"host = 127.0.0.1\nport = {port}\n")
            end = time.monotonic() + 15
            while socket.socket().connect_ex(("127.0.0.1", port)):
                assert time.monotonic() < end, kind
                time.sleep(0.05)
        (b.t / "files/w").mkdir(parents=True)
        conf.write_text(text)
        env = {"RCLONE_CONFIG": str(conf)}
        assert set(b.ls("rclone://", **env)) == {b"files", b"s3", b"webdav", b"sftp"}
        put(b.t / "one", b"")
        do(b, 0, "", "WRITE", "rclone://s3/b/w/keep", str(b.t / "one"), "new", **env)
        do(b, 0, "", "REMOVE", "rclone://s3/b/w/keep", **env)
        exe = W.build("x86_64", b.t / "x")

        def one(remote: str) -> None:
            at = "rclone://s3/b" if remote == "s3" else f"rclone://{remote}/w"
            contract(b, at, remote == "s3" and old, remote != "webdav", **env)
            trees(b, exe, at, remote == "s3", **env)

        version = subprocess.run([RCLONE, "version"], capture_output=True, text=True).stdout.split()[1].lstrip("v").split(".")
        old = int(version[1]) < 63                                      # no markers for empty folders yet
        with ThreadPoolExecutor(4) as pool:
            list(pool.map(one, ("files", "s3", "webdav", "sftp")))
        print(f"[PASS] RC6. rclone {'.'.join(version)}: files, WebDAV, SFTP, S3")
    finally:
        for p in procs:
            p.kill()
            p.wait()
        s3.shutdown()


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="rc_") as d:
        for test in (test_contract, test_address, test_shown, test_trouble, test_worker, test_real):
            if len(sys.argv) < 2 or test.__name__ in sys.argv[1:]:
                (top := Path(d).resolve() / test.__name__).mkdir()
                b = ready(Box(top))
                shutil.rmtree(b.root)
                b.root.mkdir()
                test(b)
    print("ALL VFS RCLONE TESTS PASSED.")


if __name__ == "__main__":
    main()
