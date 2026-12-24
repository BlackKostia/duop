#!/usr/bin/env python3
"""src/fs/pkg_regsync.c: `duop pkg update` takes a signed registry and never goes back to an older one.

RS1 local and downloaded: a signed registry is taken byte for byte with its serial recorded; every refusal has its own result and leaves the registry
    and the record as they were: no signature, a changed byte, a cut or longer signature, another key, no or a malformed key, no / malformed / late
    serial, more than 64 KiB, a source that cannot be read
RS2 rollback: a lower serial is refused, the same or a higher one is taken; another key has a record of its own; a damaged record does not block;
    an unsigned registry neither needs nor touches the record; the record goes first, so a failed write of the registry can be repeated
RS3 the program: messages, exit codes, the flag; a signature of openssl(1)
RS6 every system call of an update failing in turn (faultlab): the registry is the old or the new one, the new one only with its record, "OK" only
    when it is there, and the next update succeeds
RS4 qemu-aarch64 gives the same;  RS5 mutants
"""

import os
import shutil
import subprocess
import sys
from pathlib import Path

import c_harness as H
import ed25519_ref as R
import test_c_pkg_registry as PR

ROOT = H.ROOT
SRC = ROOT / PR.SYNC
SEED, SEED2 = b"\x07" * 32, b"\x08" * 32
KEY, KEY2 = R.public(SEED).hex(), R.public(SEED2).hex()
OK, FAIL, UNSIGNED, BAD_SIG, NO_KEY, NO_SERIAL, OLD, BIG = 0, -1, -2, -3, -4, -5, -6, -7
PKG = "tool\t1.0.0\ttool\t" + "a" * 64 + "\thttps://good/t.tar\tA tool\n"


def reg(serial: object = 5, body: str = PKG) -> bytes:
    return f"# Duop registry\n# serial: {serial}\n{body}".encode()


class Site:
    """a package folder and a source beside it; update() is one call of pkg_registry_update"""

    def __init__(self, exe: Path, arch: str, d: Path, url: str) -> None:
        d.mkdir(parents=True)
        self.exe, self.arch, self.d, self.src = exe, arch, d, url + "good/remote.tsv" if url else str(d / "remote.tsv")

    def put(self, text: bytes, sig: bytes | None = None, seed: bytes = SEED) -> None:
        (self.d / "remote.tsv").write_bytes(text)
        (self.d / "remote.tsv.sig").write_bytes(R.sign(seed, text) if sig is None else sig)

    def update(self, key: str | None = KEY, signed: bool = True) -> int:
        env = {"PATH": "/usr/bin:/bin", "PKG_ROOT": str(self.d), "DUOP_PKG_REGISTRY": self.src}
        if key is not None:
            env["DUOP_PKG_REGISTRY_KEY"] = key
        res = subprocess.run([*H.ARCHS[self.arch]["run"], str(self.exe), "c"], input=b"U s\n" if signed else b"U\n", capture_output=True, env=env, timeout=30)
        assert res.returncode == 0, (res.returncode, res.stderr[-300:])
        assert not [p.name for p in self.d.iterdir() if ".tmp" in p.name or "download" in p.name], "nothing temporary stays"
        return int(res.stdout.decode().split("U r=")[1].split()[0])

    def state(self) -> tuple[bytes, bytes]:
        return tuple((self.d / n).read_bytes() if (self.d / n).is_file() else b"" for n in ("registry.tsv", "registry.serial"))

    def refused(self, want: int, **kw: object) -> None:
        before = self.state()
        got = self.update(**kw)
        assert got == want, f"result {got}, not {want}"
        assert self.state() == before, f"a refusal ({want}) changed something"


def check_verdicts(s: Site) -> None:
    good = reg()
    sig = R.sign(SEED, good)
    s.put(good)
    s.refused(NO_KEY, key=None)
    for bad in ("", KEY[:-1], KEY + "0", KEY[:-1] + "g"):
        s.refused(NO_KEY, key=bad)
    assert s.update() == OK and s.state() == (good, f"{KEY} 5\n".encode())
    assert s.update(key=KEY.upper()) == OK and s.state() == (good, f"{KEY} 5\n".encode())
    s.refused(BAD_SIG, key=KEY2)
    for i in (0, len(good) // 2, len(good) - 1):
        s.put(good[:i] + bytes([good[i] ^ 1]) + good[i + 1:], sig)
        s.refused(BAD_SIG)
    for text, bad in ((good + PKG.encode(), sig), (good[:-1], sig), (good, sig[:63]), (good, sig + b"\n"), (good, b""), (good, bytes([sig[0] ^ 1]) + sig[1:])):
        s.put(text, bad)
        s.refused(BAD_SIG)
    (s.d / "remote.tsv.sig").unlink()
    s.refused(UNSIGNED)
    for text in (PKG.encode(), b"", PKG.encode() + reg(9), reg(""), reg("-9"), reg("9x"), reg(" 9"), reg("9" * 19), b"# serial 9\n", b"# Serial: 9\n"):
        s.put(text)
        s.refused(NO_SERIAL)
    s.put(b"\r\n#\n\n" + reg("6\r"))
    assert s.update() == OK and s.state()[1] == f"{KEY} 6\n".encode()
    s.put(reg("9" * 18, "")[:-1])                                              # the last line without its end, the largest serial
    assert s.update() == OK and s.state()[1] == f"{KEY} {'9' * 18}\n".encode()
    full = reg("9" * 18, "# " + "z" * 80000)[:65536]
    s.put(full)
    assert s.update() == OK and s.state()[0] == full
    s.put(full + b"z")
    s.refused(BIG)
    s.refused(BIG, signed=False)
    (s.d / "remote.tsv").unlink()
    s.refused(FAIL)
    (s.d / "remote.tsv").mkdir()
    if not s.src.startswith("http"):
        s.refused(FAIL, signed=False)                                          # a read error is no empty registry


def check_rollback(s: Site) -> None:
    s.put(reg(10))
    assert s.update() == OK
    for n in (9, 1, 0, "009"):
        s.put(reg(n))
        s.refused(OLD)
    s.put(reg(10, PKG * 2))
    assert s.update() == OK and s.state()[0] == reg(10, PKG * 2)
    s.put(reg(11))
    assert s.update() == OK
    s.put(PKG.encode(), b"")
    assert s.update(signed=False) == OK and s.state() == (PKG.encode(), f"{KEY} 11\n".encode())
    s.put(reg(10))
    s.refused(OLD)
    s.put(reg(3), seed=SEED2)
    assert s.update(key=KEY2) == OK and s.state()[1] == f"{KEY2} 3\n".encode()
    for junk in (b"", b"junk", KEY2.encode() + b" \n", KEY2.encode() + b" 9x\n", b"\xff" * 500):
        (s.d / "registry.serial").write_bytes(junk)
        s.put(reg(4), seed=SEED2)
        assert s.update(key=KEY2) == OK and s.state()[1] == f"{KEY2} 4\n".encode(), junk
    (s.d / "registry.tsv").unlink()
    (s.d / "registry.tsv").mkdir()                                             # the record is written, the registry cannot be
    s.put(reg(12))
    assert s.update() == FAIL and s.state()[1] == f"{KEY} 12\n".encode()
    (s.d / "registry.tsv").rmdir()
    assert s.update() == OK and s.state()[0] == reg(12)
    if os.geteuid():
        (s.d / "registry.serial").chmod(0)                                     # a record that cannot be read: nobody knows what was seen
    else:
        (s.d / "registry.serial").unlink()
        (s.d / "registry.serial").mkdir()
    s.put(reg(13))
    assert s.update() == FAIL and (s.d / "registry.tsv").read_bytes() == reg(12)


def scenario(exe: Path, t: Path, arch: str = "x86_64") -> None:
    for i, url in enumerate(("", "http://", "https://")):
        check_verdicts(Site(exe, arch, t / f"v{i}", url))
        check_rollback(Site(exe, arch, t / f"r{i}", url))


def test_program(t: Path) -> None:
    src = t / "reg.tsv"
    env = {"PATH": "/usr/bin:/bin", "HOME": str(t), "DUOP_PKG_DIR": str(t / "pk"), "DUOP_PKG_REGISTRY": str(src), "DUOP_PKG_REGISTRY_KEY": KEY, "DUOP_LANG": "en"}

    def update(*a: str) -> tuple[int, str, str]:
        r = subprocess.run([str(ROOT / "duop"), "pkg", "update", *a], env=env, capture_output=True, text=True, timeout=30)
        return r.returncode, r.stdout, r.stderr

    src.write_bytes(reg(2))
    code, out, err = update()
    assert (code, out) == (1, "Error\n") and "no signature" in err, (code, out, err)
    assert update("--allow-unsigned")[0] == 1 and not (t / "pk/registry.tsv").exists(), "only the exact flag counts"
    assert update("--allow-unsigned-registry") == (0, "OK\n", "")
    sig = Path(f"{src}.sig")
    if shutil.which("openssl"):
        pem = t / "key.pem"
        subprocess.run(["openssl", "genpkey", "-algorithm", "ed25519", "-out", str(pem)], check=True, capture_output=True)
        env["DUOP_PKG_REGISTRY_KEY"] = subprocess.run(["openssl", "pkey", "-in", str(pem), "-pubout", "-outform", "DER"], check=True, capture_output=True).stdout[-32:].hex()
        subprocess.run(["openssl", "pkeyutl", "-sign", "-rawin", "-inkey", str(pem), "-in", str(src), "-out", str(sig)], check=True, capture_output=True)
    else:
        sig.write_bytes(R.sign(SEED, reg(2)))
    assert update() == (0, "OK\n", "")
    env["DUOP_PKG_REGISTRY_KEY"] = KEY
    assert "signature of the registry is wrong" in update()[2]
    sig.write_bytes(R.sign(SEED, reg(2)))
    assert update() == (0, "OK\n", "")
    src.write_bytes(reg(1))
    sig.write_bytes(R.sign(SEED, reg(1)))
    assert "older" in update()[2] and (t / "pk/registry.tsv").read_bytes() == reg(2)
    del env["DUOP_PKG_REGISTRY_KEY"]
    header = (ROOT / "include/duop_regkey.h").read_text()
    if '#define DUOP_REGISTRY_KEY ""' in header:
        assert "DUOP_PKG_REGISTRY_KEY" in update()[2]
    print("[PASS] RS3. the program: messages, exit codes, the flag, a signature of openssl")


FAULTS = [(0, 5), (1, 28), (1, 5), (3, 5), (9, 12), (74, 5), (257, 24), (257, 5), (258, 28), (263, 5), (316, 5), (316, 28)]   # x86-64 number, errno


def test_faults(t: Path) -> None:
    sys.path.insert(0, str(ROOT / "tools/faultlab"))
    import flab
    flab.ensure_faultlab()
    lab, old, new = flab.FAULTLAB, reg(1), reg(2, PKG * 3)
    records = {f"{KEY} 1\n".encode(): False, f"{KEY} 2\n".encode(): True}
    counts: dict[str, int] = {"refused": 0, "OK": 0}

    def job(nr: int, err: int):
        def go() -> None:
            d = t / f"f{nr}_{err}"
            (d / "pk").mkdir(parents=True)
            src = d / "reg.tsv"
            src.write_bytes(new)
            Path(f"{src}.sig").write_bytes(R.sign(SEED, new))
            env = {"PATH": "/usr/bin:/bin", "HOME": str(d), "DUOP_PKG_DIR": str(d / "pk"), "DUOP_PKG_REGISTRY": str(src), "DUOP_PKG_REGISTRY_KEY": KEY}
            call = [str(ROOT / "duop"), "pkg", "update"]
            for k in range(1, 60):
                (d / "pk/registry.tsv").write_bytes(old)
                (d / "pk/registry.serial").write_bytes(f"{KEY} 1\n".encode())
                r = subprocess.run([lab, "-o", str(d / "rep"), "-r", f"e:a:{nr}:{k}:1:{err}:any", "--", *call], env=env, capture_output=True, timeout=30)
                got, rec, where = (d / "pk/registry.tsv").read_bytes(), (d / "pk/registry.serial").read_bytes(), f"syscall {nr} #{k} errno {err}"
                assert got in (old, new) and rec in records, f"{where}: a damaged file"
                assert got == old or records[rec], f"{where}: a new registry without its record"
                assert b"OK" not in r.stdout or got == new, f"{where}: OK without the new registry"
                assert subprocess.run(call, env=env, capture_output=True, timeout=30).stdout == b"OK\n", f"{where}: the next update"
                counts["OK" if b"OK" in r.stdout else "refused"] += 1
                if not flab.parse_report(d / "rep")["hits"]:
                    return
        return go

    H.parallel([job(*f) for f in FAULTS])
    assert counts["refused"] > 15, counts
    print(f"[PASS] RS6. {sum(counts.values())} runs with a failing system call: {counts['refused']} say so, none loses the registry or its record")


MUTANTS = [
    ("signature not checked", "if (got != ED25519_SIG || !ed25519_verify(y->sig, y->key, y->text, y->len)) return PKG_REG_BAD_SIG;", ""),
    ("longer signature", "got != ED25519_SIG ||", "got < ED25519_SIG ||"),
    ("unsigned taken", "return PKG_REG_UNSIGNED;\n", "return 0;\n"),
    ("no serial taken", "if (!find_serial(y)) return PKG_REG_NO_SERIAL;", "(void)find_serial(y);"),
    ("rollback", "return y->serial < seen ? PKG_REG_OLD : 0;", "return 0;"),
    ("same serial refused", "y->serial < seen", "y->serial <= seen"),
    ("key of the record ignored", "os_mem_cmp_fast(rec, y->hex, k) ||", ""),
    ("unreadable record", "return e == -ENOENT ? 0 : -1;", "return 0;"),
    ("serial after the packages", "while (p < end && (*p == '#' || *p == '\\n' || *p == '\\r')) {", "while (p < end) {"),
    ("junk after the serial", "return n && n <= SERIAL_MAX && (p == end || *p == '\\n');", "return n && n <= SERIAL_MAX;"),
    ("empty serial", "return n && n <= SERIAL_MAX", "return n <= SERIAL_MAX"),
    ("huge serial", "return n && n <= SERIAL_MAX && ", "return n && "),
    ("cut registry taken", "if (!r && y->len > REG_CAP) r = PKG_REG_BIG; ", ""),
    ("cap", "REG_CAP = 65536", "REG_CAP = 65535"),
    ("read error", "return n < 0 ? n : 0;", "return 0;"),
    ("record not written", "        if (!r) r = put_serial(y);\n", ""),
    ("record after a failure only", "if (!r) r = put(y, \"registry.tsv\", y->text, y->len);", "if (!r) { (void)put(y, \"registry.tsv\", y->text, y->len); }"),
    ("always unsigned", "if (!r && !allow_unsigned) {", "if (0 && !allow_unsigned) {"),
    ("always signed", "if (!r && !allow_unsigned) {", "if (!r) {"),
    ("https only", 'return str_starts_with(s, "http://") || ', "return "),
    ("download stays", "    (void)os_unlinkat(AT_FDCWD, y->tmp, 0);                              /* fault-checked: ours */\n", ""),
    ("key length", "if (str_len(s) != 2 * ED25519_KEY) return false;", "if (str_len(s) < 2 * ED25519_KEY) return false;"),
    ("key digits", "        if (v < 0) return false;\n", ""),
    ("upper case", "    c |= 0x20;\n", ""),
]


def test_mutants(t: Path) -> None:
    text, alive = SRC.read_text(), []
    for name, old, _ in MUTANTS:
        assert text.count(old) == 1, f"mutation anchor vanished or not unique: {name}"

    def job(i: int, name: str, old: str, new: str):
        def go() -> None:
            d = t / f"m{i}"
            d.mkdir(parents=True)
            (d / "pkg_regsync.c").write_text(text.replace(old, new))
            try:
                scenario(PR.build("x86_64", d / "b", sync=str(d / "pkg_regsync.c")), d / "s")
                alive.append(name)
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError):
                pass
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not alive, f"mutants not noticed: {sorted(alive)}"
    print(f"[PASS] RS5. {len(MUTANTS)}/{len(MUTANTS)} mutants are noticed")


def main() -> None:
    os.umask(0o022)
    with H.workdir() as d:
        t = Path(d).resolve()
        scenario(PR.build("x86_64", t / "x86"), t / "c")
        print("[PASS] RS1. a registry is taken only with a sound signature and serial; a refusal changes nothing (local, downloaded)")
        print("[PASS] RS2. no way back to a lower serial of the same key")
        test_program(t)
        if os.uname().machine == "x86_64" and shutil.which("gcc"):
            test_faults(t)
        if H.available("aarch64"):
            scenario(PR.build("aarch64", t / "a64"), t / "q", "aarch64")
            print("[PASS] RS4. qemu-aarch64 gives the same")
        else:
            print("[SKIP] RS4: aarch64 toolchain/qemu not installed")
        test_mutants(t)
    print("ALL C PKG REGSYNC TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
