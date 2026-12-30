#!/usr/bin/env python3
"""packages/duop-vfs-{sftp,docker,search}: built, installed and run as Duop runs them, against stand-ins for ssh and docker (tests/vfs_fakes.py).

VP1 build: the same bytes each time; installed and verified by `duop pkg`; `pkg vfs-list` answers
VP2 sftp: folders, links, "/~/", hosts of ~/.ssh/config; whole files, also from short answers; how ssh is called: never a prompt, no option injection
VP3 sftp: a server that is unknown, hangs, floods, drops, prints a banner or answers nonsense: exit status 1 in time, no listing, a reason without control bytes
VP4 names from outside: nothing that leaves the folder, control characters as %XX and back again, what is not shown is counted
VP5 docker: containers, folders by find / stat and by `docker cp`, files, a stream that is cut
VP6 search: names and contents, with and without rg / fd, an index of one's own, limits, nothing outside the folder
VP7 a slow provider gets its time: empty lines go out while it waits
VP8 docker: writing, folders, removing, a new name; what is in the way, a container that is stopped or has no tools, words that are no command
"""

import os
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))
import build_vfs_pkgs  # noqa: E402

DUOP = str(ROOT / "duop")
MTIME = 1_700_000_000


class Box:
    """installed packages, the stand-ins in PATH and a folder they serve"""

    def __init__(self, t: Path) -> None:
        self.t, self.bin, self.root, self.pk, self.log = t, t / "bin", t / "root", t / "pk", t / "log"
        for d in (self.bin, self.root / "home/me/deep", t / "home/.ssh", t / "run"):
            d.mkdir(parents=True)
        for name in ("ssh", "docker"):
            (self.bin / name).write_text(f"#!{sys.executable}\nimport sys\nsys.path.insert(0, {str(ROOT / 'tests')!r})\nimport vfs_fakes\nvfs_fakes.fake_{name}()\n")
            (self.bin / name).chmod(0o755)
        self.env = {"PATH": f"{self.bin}:/usr/bin:/bin", "HOME": str(t / "home"), "DUOP_PKG_DIR": str(self.pk), "FAKE_ROOT": str(self.root), "FAKE_LOG": str(self.log),
                    "XDG_RUNTIME_DIR": str(t / "run"), "LC_ALL": "C.UTF-8"}

    def call(self, scheme: str, *args: str | bytes, **env: str) -> subprocess.CompletedProcess:
        exe = self.pk / f"duop-vfs-{scheme}" / f"duop-vfs-{scheme}"
        return subprocess.run([str(exe), *args], capture_output=True, env={**self.env, **env}, cwd=self.root, stdin=subprocess.DEVNULL, timeout=40)

    def ls(self, uri: str | bytes, **env: str) -> dict[bytes, tuple[int, int, bool]]:
        scheme = os.fsdecode(uri).split(":")[0]
        r = self.call(scheme, "LIST", uri, **env)
        assert r.returncode == 0 and not r.stderr, (uri, r)
        rows = [line.split(b"\t") for line in r.stdout.split(b"\n") if line]
        assert all(len(x) == 3 or x[3] == b"d" and len(x) == 4 or x[3] in b"df" and 0 <= int(x[4]) <= 0o7777 and x[5:] in ([], [b"l"]) for x in rows), rows
        assert len({x[0] for x in rows}) == len(rows), rows
        return {x[0]: (int(x[1]), int(x[2]), x[3:4] == [b"d"]) for x in rows}

    def cat(self, uri: str | bytes, **env: str) -> bytes:
        with tempfile.NamedTemporaryFile(dir=self.t) as f:
            f.write(b"old content that is longer than nothing")
            f.flush()
            r = self.call(os.fsdecode(uri).split(":")[0], "READ", uri, f.name, **env)
            assert r.returncode == 0 and not r.stderr and not r.stdout.strip(b"\n"), (uri, r)
            return Path(f.name).read_bytes()

    def fails(self, uri: str | bytes, why: str, verb: str = "LIST", **env: str) -> float:
        t0 = time.monotonic()
        with tempfile.NamedTemporaryFile(dir=self.t) as f:
            r = self.call(os.fsdecode(uri).split(":")[0], verb, uri, *([f.name] if verb == "READ" else []), **env)
        assert r.returncode == 1 and not r.stdout.strip(b"\n") and why.encode() in r.stderr, (uri, why, r)
        assert not any(c < 32 for c in r.stderr[:-1]) and len(r.stderr.splitlines()) == 1, r.stderr
        return time.monotonic() - t0


def put(path: Path, data: bytes = b"") -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    os.utime(path, (MTIME, MTIME))


def test_build(b: Box) -> None:
    one = [build_vfs_pkgs.build(n, b.t / "d1") for n in build_vfs_pkgs.NAMES]
    two = [build_vfs_pkgs.build(n, b.t / "d2") for n in build_vfs_pkgs.NAMES]
    for x, y in zip(one, two):
        assert x.read_bytes() == y.read_bytes(), x.name
        sha = Path(f"{x}.sha256").read_text().split()[0]
        subprocess.run([DUOP, "pkg", "install", str(x), "--sha256", sha], env=b.env, check=True, capture_output=True)
    put(b.root / "home/me/hello.txt", b"hi")
    for uri, want in (("sftp://ok/home/me", "hello.txt\t2\t1700000000"), ("docker://", "web\t0\t0\td"), ("search://name:hello", "home/me/hello.txt\t2\t1700000000")):
        r = subprocess.run([DUOP, "pkg", "vfs-list", uri], env=b.env, capture_output=True, text=True, cwd=b.root, timeout=30)
        assert r.returncode == 0 and want in r.stdout.splitlines(), (uri, r)
    for n in build_vfs_pkgs.NAMES:
        assert subprocess.run([DUOP, "pkg", "verify", n], env=b.env, capture_output=True).returncode == 0, f"{n}: running it changed its folder"
    print("[PASS] VP1. four packages: reproducible, installed, verified, listed through duop")


def test_sftp(b: Box) -> None:
    big = os.urandom(3_000_001)
    put(b.root / "home/me/big.bin", big)
    put(b.root / "home/me/empty")
    put(b.root / "home/me/sp ace ünï.txt", b"x")
    os.symlink("deep", b.root / "home/me/to_dir")
    os.symlink("nowhere", b.root / "home/me/dangling")
    b.log.write_text("")
    got = b.ls("sftp://user@ok:2222/home/me")
    assert got[b"hello.txt"] == (2, MTIME, False) and got[b"big.bin"][0] == len(big), got
    assert got[b"deep"][2] and got[b"to_dir"][2] and not got[b"dangling"][2] and "sp ace ünï.txt".encode() in got and len(got) == 7, got
    assert b.ls("sftp://ok/~/") == got and b.ls("sftp://ok/~") == got and b"hello.txt" in b.ls("sftp://ok/home/me/"), "the home folder"
    assert b.ls("sftp://ok/home/me/to_dir") == {} and set(b.ls("sftp://ok")) == {b"home"}
    for host in ("ok", "short"):
        assert b.cat(f"sftp://{host}/home/me/big.bin") == big and b.cat(f"sftp://{host}/~/hello.txt") == b"hi" and b.cat(f"sftp://{host}/home/me/empty") == b""
    call = eval(b.log.read_text().splitlines()[0])
    assert "BatchMode=yes" in call and call[-4:] == ["-s", "--", "ok", "sftp"] and call[call.index("-l") + 1] == "user" and call[call.index("-p") + 1] == "2222", call
    calls = len(b.log.read_text().splitlines())
    for bad in ("-oProxyCommand=x", "a b", "u@-x", "-l@h", "h:x", "h;id", "$(id)", "a@b@c", "@h"):
        b.fails(f"sftp://{bad}/x", "not an address")
    assert len(b.log.read_text().splitlines()) == calls, "ssh must not run for these"
    (b.t / "home/.ssh/config").write_text("Host web db-1 *.lan !no ?x\n  HostName 10.0.0.1\nhost=eq\nMatch host zz\n Host -bad\n")
    assert b.ls("sftp://") == {n: (0, 0, True) for n in (b"web", b"db-1", b"eq")}
    print("[PASS] VP2. sftp: folders, links, home, hosts, whole files; ssh is called without a prompt and only for an address")


def test_sftp_trouble(b: Box) -> None:
    jobs = [("sftp://unknown/", "Host key verification failed", "LIST", 5), ("sftp://banner/", "no SFTP answer", "LIST", 5), ("sftp://wrong/", "nobody asked", "LIST", 5),
            ("sftp://hangs/", "no answer within", "LIST", 14), ("sftp://floods/", "another protocol", "LIST", 14), ("sftp://ok/nope", "no such file", "LIST", 5),
            ("sftp://drops/home/me/big.bin", "the connection ended", "READ", 5), ("sftp://ok/home/me/deep", "not a regular file", "READ", 5),
            ("sftp://ok/home/me/hello.txt/x", "failure", "LIST", 5), ("sftp://", "not an address", "READ", 5)]
    with ThreadPoolExecutor(5) as pool:
        for took, job in zip(pool.map(lambda j: b.fails(*j[:3]), jobs), jobs):
            assert took < job[3], (job, took)
    b.fails("sftp://ok/home/me/big.bin", "larger than 1 MiB", "READ", DUOP_VFS_MAX_MB="1")
    print(f"[PASS] VP3. {len(jobs) + 1} kinds of trouble with a server end in time with a reason")


def test_names(b: Box) -> None:
    got = b.ls("sftp://evil/")
    assert set(got) == {b"tab%09here", b"esc%1B[2J", b"line%0Afeed%099%099", b"50%", b"a%2541", b"ok", b"(5 not shown)"}, got
    odd = [b"tab\there", b"line\nfeed", b"a%41", b"50%", b"%%41", b"-rf", b"  two  ", b"semi;$(id)`id`'\"", b"\xff\xfe raw"]
    where = b.root / "web/odd"
    for i, n in enumerate(odd):
        put(Path(os.fsdecode(os.fsencode(where) + b"/" + n)), b"%d" % i)
    for uri in (b"sftp://ok/web/odd", b"docker://web/odd", b"search:///" + os.fsencode(where)[1:]):
        names = b.ls(uri)
        assert len(names) == len(odd) and all(v[0] == 1 for v in names.values()), (uri, names)
        assert {b.cat(uri + b"/" + n) for n in names} == {b"%d" % i for i in range(len(odd))}, uri
    print("[PASS] VP4. names from outside stay in their folder and bring no control character; each opens again")


def test_docker(b: Box) -> None:
    for c in ("web", "bare", "half"):
        put(b.root / c / "etc/conf", b"key=1")
        put(b.root / c / "etc/sub/x", b"deeper")
        (b.root / c / "etc/none").mkdir()
        os.symlink("etc", b.root / c / "lnk")
        os.symlink("nowhere", b.root / c / "etc/dangling")
        os.symlink("sub", b.root / c / "etc/to_sub")
    put(b.root / "web/cut.bin", b"z" * 5000)
    assert b.ls("docker://") == {n: (0, 0, True) for n in (b"web", b"bare", b"stopped", b"half")}, "a name that is none is left out"
    for c in ("web", "bare"):
        got = b.ls(f"docker://{c}/etc")
        assert set(got) == {b"conf", b"sub", b"none", b"dangling", b"to_sub"} and got[b"conf"] == (5, MTIME, False) and got[b"sub"][2], (c, got)
        assert got[b"to_sub"][2] == (c == "web") and b.ls(f"docker://{c}/etc/none") == {}, got
        assert b.cat(f"docker://{c}/etc/conf") == b"key=1"
    assert set(b.ls("docker://web/lnk")) == set(b.ls("docker://web/etc")) and b.cat("docker://web/lnk/conf") == b"key=1"
    assert b"etc" in b.ls("docker://web"), "the root of a container"
    assert b"(some entries could not be read)" in b.ls("docker://half/etc")
    b.fails("docker://web/none", "no such folder")
    b.fails("docker://gone/", "no such container")
    b.fails("docker://web/etc", "not a regular file", "READ")
    b.fails("docker://web/none", "no such file", "READ")
    b.fails("docker://web/cut.bin", "docker: ", "READ")
    for bad in ("-v", "a:b", "a b", "../x"):
        b.fails(f"docker://{bad}/x", "not the name of a container")
    bare = b.t / "bare_bin"                                              # only python3: the machine may have a real docker in /usr/bin
    bare.mkdir()
    (bare / "python3").symlink_to(sys.executable)
    b.fails("docker://web/", "neither docker nor podman", PATH=str(bare))
    print("[PASS] VP5. docker: containers, folders with and without tools in them, files; a cut stream is no file")


def test_docker_write(b: Box) -> None:
    web, new = b.root / "web/w", b.t / "new"
    web.mkdir()
    put(new, b"\0binary\n" * 50_000)
    new.chmod(0o640)

    def do(status: int, words: str, *args: str | bytes) -> None:
        r = b.call("docker", *args)
        assert r.returncode == status and words.encode() in r.stderr and len(r.stderr.splitlines()) == (status != 0), (args, r)
        assert all(x.isdigit() for x in r.stdout.split()), r.stdout
        assert not [p for p in (b.root / "web").rglob(".duop-part*")], args

    f = web / "a b;$(id)"
    uri = "docker://web/w/a b;$(id)"
    do(0, "", "WRITE", uri, str(new), "new")
    assert f.read_bytes() == new.read_bytes() and f.stat().st_mode & 0o777 == 0o640 and int(f.stat().st_mtime) == MTIME
    put(new, b"")
    do(17, "there is something", "WRITE", uri, str(new), "new")
    assert f.stat().st_size
    do(0, "", "WRITE", uri, str(new), "replace")
    assert f.stat().st_size == 0
    os.symlink("a b;$(id)", web / "link")
    put(new, b"by the link")
    do(17, "there is something", "WRITE", "docker://web/w/link", str(new), "new")
    do(0, "", "WRITE", "docker://web/w/link", str(new), "replace")
    assert (web / "link").is_symlink() and f.read_bytes() == b"by the link"
    do(0, "", "WRITE", "docker://web/w/-n%0Ax", str(new), "new")
    assert (web / "-n\nx").exists()
    do(0, "", "MKDIR", "docker://web/w/-d")
    do(17, "there is something", "MKDIR", "docker://web/w/-d")
    do(1, "a folder is in the way", "WRITE", "docker://web/w/-d", str(new), "replace")
    put(web / "-d/x", b"x")
    do(1, "docker: ", "REMOVE", "docker://web/w/-d")
    assert (web / "-d/x").exists()
    os.symlink("-d", web / "to_d")
    do(17, "there is something", "RENAME", "docker://web/w/-d", "docker://web/w/link")
    do(17, "there is something", "RENAME", "docker://web/w/link", "docker://web/w/-d")
    do(0, "", "REMOVE", "docker://web/w/to_d", "all")
    assert (web / "-d/x").exists(), "only the link went"
    do(0, "", "RENAME", "docker://web/w/-d", "docker://web/w/-e")
    do(0, "", "REMOVE", "docker://web/w/-e", "all")
    do(1, "no such file", "REMOVE", "docker://web/w/-e")
    do(1, "no such file", "RENAME", "docker://web/w/-e", "docker://web/w/-f")
    do(1, "same container", "RENAME", uri, "docker://bare/x")
    for top in ("docker://web", "docker://web/", "docker://web//", "docker://"):
        do(1, "docker: ", "REMOVE", top, "all")
    for up in ("docker://web/w/..", "docker://web/w/%2e%2e/w", "docker://web/."):
        do(1, "docker: ", "REMOVE", up, "all")
    do(1, "is not running", "MKDIR", "docker://stopped/x")
    do(1, "does not run", "WRITE", "docker://bare/x", str(new), "new")
    for words in (["WRITE", uri, str(new)], ["WRITE", uri, str(new), "maybe"], ["REMOVE", uri, "most"], ["RENAME", uri], ["MKDIR"], ["MKDIR", "sftp://x/y"], ["TOUCH", uri], []):
        assert b.call("docker", *words).returncode == 2, words
    assert b.call("search", "MKDIR", "search:///x").returncode == 2
    assert sorted(p.name for p in web.iterdir()) == ["-n\nx", "a b;$(id)", "link"]
    print("[PASS] VP8. docker: files are written whole, nothing is replaced unasked, a link stays, a container is never removed")


def test_search(b: Box) -> None:
    where = b.root / "src"
    put(where / "one/Needle.c", b"nothing")
    put(where / "two/b.txt", b"a needle in the hay\n")
    put(where / "two/upper.txt", b"a NEEDLE in the hay\n")
    put(where / "bin.dat", b"\0needle")
    (where / "needle_dir").mkdir()
    put(where / "needle_dir/x", b"y")
    os.symlink("gone", where / "needle_link")
    base = f"search://{where}?"
    got = b.ls(base + "needle")
    assert set(got) == {b"one/Needle.c", b"two/b.txt", b"two/upper.txt", b"needle_dir"} and got[b"needle_dir"][2] and got[b"two/b.txt"] == (20, MTIME, False), got
    assert set(b.ls(base + "NEEDLE")) == {b"two/upper.txt"} and set(b.ls(base + "name:needle")) == {b"one/Needle.c", b"needle_dir"}
    assert set(b.ls("search://text:needle", DUOP_SEARCH_ROOT=str(where))) == {b"two/b.txt", b"two/upper.txt"}
    assert b.ls(base + "needle/needle_dir") == {b"x": (1, MTIME, False)} and b.cat(base + "needle/two/b.txt") == b"a needle in the hay\n"
    assert b.ls("search://") == {} and b.ls(base + "nowhere to be found") == {} and b.ls(base + "-e") == {} and set(b.ls(f"search://{where}")) >= {b"one", b"two"}
    assert set(b.ls(base + "in%20the%2F")) == set() and b.ls(base) == {}
    b.fails(base + "needle/../home/me/hello.txt", "not a path below", "READ")
    b.fails(base + "needle/%2e%2e/x", "not a path below", "READ")
    b.fails(base + "needle/needle_dir", "not a regular file", "READ")
    b.fails(f"search://{where}/none?x", "No such file")
    own = b.bin / "own"
    own.write_text(f'#!/bin/sh\nprintf "%s\\n" two/b.txt "{where}/one/Needle.c" /etc/passwd ../up two/b.txt gone; [ "$2" = "a b" ] || exit 3\n')
    own.chmod(0o755)
    assert set(b.ls(base + "a b", DUOP_SEARCH_CMD=f"{own} -x")) == {b"two/b.txt", b"one/Needle.c", b"(2 outside the folder)"}
    assert b"(some files could not be read; 2 outside the folder)" in b.ls(base + "c", DUOP_SEARCH_CMD=f"{own} -x")
    own.write_text("#!/bin/sh\nyes | head -c 1 >/dev/null; i=0; seq -f 'needle_dir/../two/n%.0f' 1 9000\n")
    for i in range(1, 5002):
        (where / f"two/n{i}").touch()
    got = b.ls(base + "x", DUOP_SEARCH_CMD=str(own))
    assert len(got) == 5001 and b"(stopped at 5000: there may be more)" in got, len(got)
    for name, text in (("rg", 'printf "./two/b.txt\\0"; echo "$@" > "$FAKE_LOG.rg"'), ("fd", 'printf "one/Needle.c\\0"; echo "$@" > "$FAKE_LOG.fd"')):
        (b.bin / name).write_text(f"#!/bin/sh\n{text}\n")
        (b.bin / name).chmod(0o755)
    assert set(b.ls(base + "-z")) == {b"two/b.txt", b"one/Needle.c"}
    assert Path(f"{b.log}.rg").read_text().endswith("-e -z .\n") and Path(f"{b.log}.fd").read_text().endswith("-- -z\n"), "the text is never an option"
    print("[PASS] VP6. search: names, contents, rg / fd, an index of one's own; limits are said, nothing outside the folder")


def test_beats(b: Box) -> None:
    t0 = time.monotonic()
    r = subprocess.run([DUOP, "pkg", "vfs-list", "sftp://slowly/web/etc/none"], env=b.env, capture_output=True, timeout=30)
    assert r.returncode == 0 and time.monotonic() - t0 > 5, ("three answers of 1.8 s each, duop waits 1 s for a sign of life", r)
    print("[PASS] VP7. a slow server gets its time")


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="duop_vp_") as d:
        b = Box(Path(d).resolve())
        test_build(b)
        test_sftp(b)
        test_docker(b)
        test_docker_write(b)
        test_names(b)
        with ThreadPoolExecutor(3) as pool:
            for job in [pool.submit(f, b) for f in (test_sftp_trouble, test_search, test_beats)]:
                job.result()
    print("ALL VFS PACKAGE TESTS PASSED.")


if __name__ == "__main__":
    main()
