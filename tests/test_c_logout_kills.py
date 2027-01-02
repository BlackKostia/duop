#!/usr/bin/env python3
"""src/fs/logout_kills.c: does this system end the processes of a user at the logout? (the warning in the window at F10)

LK1 KillUserProcesses in logind.conf and in the files beside it, the last one counts; a comment names what is built in and counts only without them
LK2 root is spared, and what runs under the service manager of a user who may linger; a plain session of that user is not
LK3 qemu-aarch64 gives the same;  LK4 mutation check
"""

import sys
from pathlib import Path

import c_harness as H

SRC = "src/fs/logout_kills.c"
CORE = ["src/core/string.c", "src/core/string_path.c", "src/core/utf8.c", "src/core/memory.c", "src/core/syscall.c", "src/core/mem_prims.c"]
CONF, USR, LINGER, GROUP = "etc/systemd/logind.conf", "usr/lib/systemd/logind.conf", "var/lib/systemd/linger/me", "proc/self/cgroup"
YES, NO = "[Login]\nKillUserProcesses=yes\n", "[Login]\nKillUserProcesses=no\n"
SESSION, MANAGER = "0::/user.slice/user-1000.slice/session-3.scope\n", "0::/user.slice/user-1000.slice/user@1000.service/app.slice/run-1.scope\n"

# files, uid, expected
CASES: list[tuple[dict[str, str], int, int]] = [
    ({}, 1000, 0), ({CONF: YES}, 1000, 1), ({CONF: NO}, 1000, 0), ({CONF: "[Login]\n#KillUserProcesses=no\n"}, 1000, 0), ({CONF: "[Login]\n#KillUserProcesses=yes\n"}, 1000, 1),
    ({CONF: "#KillUserProcesses=yes\n" + NO}, 1000, 0), ({CONF: NO + "#KillUserProcesses=yes\n"}, 1000, 0), ({CONF: "#KillUserProcesses=yes\n", CONF + ".d/a.conf": NO}, 1000, 0), ({CONF: "[Login]\nKillUserProcesses = on"}, 1000, 1),
    ({CONF: "KillUserProcesses=True\n"}, 1000, 1), ({CONF: "KillUserProcesses=1\n"}, 1000, 1), ({CONF: "KillUserProcesses=off\n"}, 1000, 0), ({CONF: "KillUserProcesses=\n"}, 1000, 0),
    ({CONF: "KillOnlyUsers=yes\n"}, 1000, 0), ({CONF: YES + NO}, 1000, 0), ({CONF: NO + YES}, 1000, 1), ({USR: YES, CONF: NO}, 1000, 0), ({USR: YES}, 1000, 1),
    ({CONF: NO, CONF + ".d/10-a.conf": YES}, 1000, 1), ({CONF + ".d/20-b.conf": NO, CONF + ".d/10-a.conf": YES}, 1000, 0), ({CONF + ".d/20-b.conf": YES, CONF + ".d/10-a.conf": NO}, 1000, 1),
    ({CONF + ".d/20-b.conf": "[Login]\n", CONF + ".d/10-a.conf": YES}, 1000, 1),
    ({CONF + ".d/10-a.conf.off": YES}, 1000, 0), ({CONF: YES}, 0, 0), ({CONF: YES, LINGER: "", GROUP: SESSION}, 1000, 1), ({CONF: YES, LINGER: "", GROUP: MANAGER}, 1000, 0),
    ({CONF: YES, GROUP: MANAGER}, 1000, 1),
]
MUTANTS = [
    ("the last one does not count", "was = c == 'y'", "was |= c == 'y'"),
    ("on is unknown", " || (c == 'o' && d == 'n')", " || (d == 'q')"),
    ("order of the names", "str_cmp(name, next) < 0", "str_cmp(name, next) > 0"),
    ("a comment counts always", "(*p == '#' && was < 0)", "*p == '#'"),
    ("any file", 'str_cmp(name + len - 5, ".conf")', "false"),
    ("root is not spared", "if (!os_getuid()) return false;", ""),
    ("linger alone is enough", '!slurp("/proc/self/cgroup") || !str_contains_ci(g_text, "/user@")', "false"),
    ("linger is not asked for", "path, &st, 0) < 0) return true;", "path, &st, 0) < -9999) return true;"),
]


def build(arch: str, t: Path, src: Path) -> Path:
    t.mkdir(parents=True, exist_ok=True)
    return H.build(arch, t, ["tests/harness/logout_kills_cli.c", *CORE], cflags=["-I", str(H.ROOT / "tests/harness"), f'-DLK_SRC="{src}"'])


def wrong(exe: Path, top: Path, arch: str = "x86_64") -> list[str]:
    """the cases with another answer"""
    out = []
    for i, (files, uid, want) in enumerate(CASES):
        root = top / f"{arch}{i}"
        root.mkdir(parents=True, exist_ok=True)
        for name, text in files.items():
            (root / name).parent.mkdir(parents=True, exist_ok=True)
            (root / name).write_text(text)
        res = H.run_impl(arch, exe, str(root), str(uid), env={"USER": "me"}, timeout=20)
        if res.stdout != f"{want}\n".encode():
            out.append(f"{i} {files} uid {uid}: {res.stdout!r}, not {want}")
    return out


def main() -> None:
    text = (H.ROOT / SRC).read_text()
    with H.workdir() as d:
        t = Path(d)
        for arch in ("x86_64", "aarch64") if H.available("aarch64") else ("x86_64",):
            bad = wrong(build(arch, t / arch, H.ROOT / SRC), t / "c", arch)
            assert not bad, "\n".join(bad)
            print(f"[PASS] {'LK1-LK2' if arch == 'x86_64' else 'LK3'}. {len(CASES)} setups on {arch}")
        for i, (name, old, new) in enumerate(MUTANTS):
            assert text.count(old) == 1, f"mutation anchor vanished: {name}"
            (t / f"m{i}").mkdir()
            (t / f"m{i}/logout_kills.c").write_text(text.replace(old, new))
            assert wrong(build("x86_64", t / f"m{i}/x", t / f"m{i}/logout_kills.c"), t / "c"), f"mutant not noticed: {name}"
        print(f"[PASS] LK4. {len(MUTANTS)}/{len(MUTANTS)} mutants are noticed")
    print("ALL LOGOUT TESTS PASSED.")


if __name__ == "__main__":
    sys.exit(main())
