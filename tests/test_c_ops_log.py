#!/usr/bin/env python3
"""src/fs/ops_log.c: the journal of file operations, $XDG_STATE_HOME/duop/ops.log (else $HOME/.local/state/duop/ops.log).

OL1 one TSV line per call: unix time, COPY|MOVE|DELETE|UNPACK|TEST|PACK|TRASH, OK|ERR|CANCEL, bytes, errno, source, target ("-" when none);
    the directories are created, the file is 0600, lines are appended
OL2 names cannot break or forge a line: \\, TAB, LF, CR and other control bytes are escaped (\\x1b ...), UTF-8 passes
OL3 above g_ops_log_max the journal becomes ops.log.1 (the previous one dropped) and a new one starts; HOME is the fallback; without a home
    nothing is written (-ENOENT), an unwritable directory is an error code, never a crash
OL4 qemu-aarch64 gives the x86_64 files;  OL5 mutation check
"""

import os
import stat
import subprocess
import sys
import time
from pathlib import Path

import c_harness as H

ROOT = H.ROOT
SRC = "src/fs/ops_log.c"
CORE = ["src/core/string.c", "src/core/string_path.c", "src/core/utf8.c", "src/core/memory.c", "src/core/syscall.c", "src/core/mem_prims.c"]


def hx(s: str) -> str:
    return s.encode().hex() if s != "-" else "-"


def build(arch: str, t: Path, src: str = SRC) -> Path:
    t.mkdir(parents=True, exist_ok=True)
    return H.build(arch, t, ["tests/harness/ops_log_cli.c", src if Path(src).is_absolute() else src, *CORE], cflags=["-I", str(ROOT / "tests/harness")])


def run(exe: Path, script: str, arch: str = "x86_64") -> list[str]:
    res = H.run(arch, exe, [], script.encode(), timeout=60)
    assert res.returncode == 0, res.stderr[-300:]
    return res.stdout.decode().splitlines()


def scenario(exe: Path, base: Path, arch: str = "x86_64") -> dict:
    """Runs every case below base; returns what the checks look at (files and outputs)."""
    st, home, ro = base / "state", base / "home", base / "ro"
    ro.mkdir(parents=True)
    home.mkdir()                                                               # a home exists; its .local/state/duop is created
    ro.chmod(0o500)
    out = run(exe, "\n".join([
        f"E XDG_STATE_HOME={st}", f"E HOME={home}",
        f"W 1 0 4096 {hx('/src/a.txt')} {hx('/dst/a.txt')}", f"W 2 -13 0 {hx('/src/b')} {hx('/dst/b')}",
        f"W 3 -125 77 {hx('/src/c')} -", f"W 4 0 10 {hx('/arc.tar.gz')} {hx('/out')}", f"W 5 -74 0 {hx('/arc.zip')} -",
        f"W 6 0 5 {hx('/base')} {hx('/x.zip')}", f"W 8 0 1 {hx('/t')} {hx('/home/.local/share/Trash/files/t')}",
        f"W 1 0 1 {hx('ta' + chr(9) + 'b' + chr(10) + 'c' + chr(13) + chr(27) + chr(127) + 'бук' + chr(92))} {hx('d')}",
        "M 600", "R 6",                                                        # one rotation: the 8 lines above and the first R lines go to ops.log.1
        "E -", f"E HOME={home}", f"W 1 0 1 {hx('/via-home')} -",
        "E -", f"W 1 0 1 {hx('/nowhere')} -",
        f"E XDG_STATE_HOME={ro}", f"W 1 0 1 {hx('/ro')} -",
    ]) + "\n", arch)
    ro.chmod(0o700)
    files = {}
    for p in (st / "duop/ops.log", st / "duop/ops.log.1", home / ".local/state/duop/ops.log"):
        files[str(p.relative_to(base))] = p.read_text() if p.exists() else None
    files["mode"] = stat.S_IMODE((home / ".local/state/duop/ops.log").stat().st_mode) if (home / ".local/state/duop/ops.log").exists() else None
    return {"out": out, "files": files}


def strip_time(text: str | None) -> list[list[str]]:
    rows = [ln.split("\t") for ln in (text or "").splitlines()]
    now = time.time()
    for r in rows:
        assert len(r) == 7 and abs(int(r[0]) - now) < 600, r
    return [r[1:] for r in rows]


def check(res: dict) -> None:
    out, files = res["out"], res["files"]
    assert out[:8] == ["W r=0"] * 8, out[:8]
    assert out[8] == "R r=0" and out[9] == "W r=0" and out[10] == "W r=-2" and out[11].startswith("W r=-") and len(out) == 12, out[8:]
    cur, old = strip_time(files["state/duop/ops.log"]), strip_time(files["state/duop/ops.log.1"])
    assert old[:8] == [["COPY", "OK", "4096", "0", "/src/a.txt", "/dst/a.txt"], ["MOVE", "ERR", "0", "13", "/src/b", "/dst/b"],
                       ["DELETE", "CANCEL", "77", "125", "/src/c", "-"], ["UNPACK", "OK", "10", "0", "/arc.tar.gz", "/out"],
                       ["TEST", "ERR", "0", "74", "/arc.zip", "-"], ["PACK", "OK", "5", "0", "/base", "/x.zip"],
                       ["TRASH", "OK", "1", "0", "/t", "/home/.local/share/Trash/files/t"],
                       ["COPY", "OK", "1", "0", "ta\\tb\\nc\\r\\x1b\\x7fбук\\\\", "d"]], old[:8]
    assert all(r[0] == "COPY" for r in old[8:] + cur) and len(old) > 8 and 0 < len(cur) < 6 and len(old) + len(cur) == 14, (len(old), len(cur))
    assert len(files["state/duop/ops.log"]) < 600 + 120, "the rotation threshold was not honoured"
    assert strip_time(files["home/.local/state/duop/ops.log"]) == [["COPY", "OK", "1", "0", "/via-home", "-"]] and files["mode"] == 0o600


MUTANTS = [
    ("tab not escaped", "else if (c == '\\t') { o[n++] = '\\\\'; o[n++] = 't'; }", ""),
    ("newline not escaped", "else if (c == '\\n') { o[n++] = '\\\\'; o[n++] = 'n'; }", ""),
    ("control kept", "else if (c < 0x20 || c == 0x7f) {", "else if (false) {"),
    ("backslash kept", "if (c == '\\\\') { o[n++] = '\\\\'; o[n++] = '\\\\'; }", "if (false) {}"),
    ("no rotation", "st.size < (int64_t)g_ops_log_max) return fd;", "true) return fd;"),
    ("cancel is error", 'result == -ECANCELED ? "CANCEL" : "ERR"', '"ERR"'),
    ("no home fallback", 'if (!home || home[0] != \'/\' || path_join(out, home, ".local", PATH_MAX) < 0) return false;', "return false;"),
    ("errno sign", "n += u64_to_dec((uint64_t)(result < 0 ? -result : result), o + n);", "n += u64_to_dec(0, o + n);"),
    ("empty target", 'n += put_escaped(o + n, dst && dst[0] ? dst : "-");', 'n += put_escaped(o + n, dst ? dst : "");'),
]


def test_mutants(t: Path, want: dict) -> None:
    src = (ROOT / SRC).read_text()
    survivors = []

    def job(i: int, name: str, old: str, new: str):
        def go() -> None:
            assert old in src, f"mutation anchor vanished: {name}"
            p = t / f"m{i}" / "ops_log.c"
            p.parent.mkdir(parents=True)
            p.write_text(src.replace(old, new, 1))
            try:
                got = scenario(build("x86_64", t / f"mb{i}", str(p)), t / f"mrun{i}")
                check(got)
                survivors.append(name)
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired, AssertionError, OSError, ValueError):
                pass
        return go

    H.parallel([job(i, *m) for i, m in enumerate(MUTANTS)])
    assert not survivors, f"mutants not noticed: {survivors}"
    print(f"[PASS] OL5. {len(MUTANTS)}/{len(MUTANTS)} mutants of ops_log.c are noticed")


def main() -> int:
    with H.workdir() as d:
        t = Path(d).resolve()
        res = scenario(build("x86_64", t / "x86"), t / "run")
        check(res)
        print("[PASS] OL1. one TSV line per item (time, op, OK/ERR/CANCEL, bytes, errno, source, target), directories made, 0600, appended")
        print("[PASS] OL2. tabs, newlines, CR, backslashes and control bytes in names are escaped; UTF-8 passes")
        print("[PASS] OL3. rotation to ops.log.1 above the threshold, HOME fallback, no home -> nothing written, unwritable -> an error code")
        if H.available("aarch64"):
            check(scenario(build("aarch64", t / "a64"), t / "run64", "aarch64"))
            print("[PASS] OL4. qemu-aarch64 writes the same journal")
        else:
            print("[SKIP] OL4: aarch64 toolchain / qemu-user missing")
        test_mutants(t, res)
    print("ALL C OPS LOG TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
