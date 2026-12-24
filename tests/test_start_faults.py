#!/usr/bin/env python3
"""Every system call of a start fails once, and from some call on for good (tools/faultlab, ptrace): Duop either shows both folders, or names the error on
the screen, or quits with a non-zero status, a message on stderr and a usable terminal - it never quits in silence, hangs or shows an empty pane as the truth.

SF1 memory, terminal, folder and descriptor failures of the start: no bad outcome
SF2 what the user reads: out of memory, a terminal that refuses its settings, a folder that cannot be read; a missing folder given as an argument
SF3 a single failure of a listing or of the terminal is overcome: the start looks as if nothing had happened
SF4 `duop l` of an encrypted archive asks for no password when the terminal cannot hide it
"""

import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools/faultlab"))
import campaign  # noqa: E402
import flab  # noqa: E402

CALLS = {1: "write", 9: "mmap", 16: "ioctl", 217: "getdents64", 257: "openat"}
ENOMEM, EIO, EMFILE = 12, 5, 24


def job(tpl: str, tag: str, rules: list[str]) -> dict:
    return campaign.run_one({"scen": "start", "template": tpl, "tag": tag, "rules": rules, "verbose": True})


def last_words(r: dict) -> str:
    return "\n".join(x.rstrip() for x in r["screen"].splitlines() if x.strip())


def main() -> int:
    if not shutil.which("gcc"):
        print("[SKIP] no gcc for the injector")
        return 0
    flab.ensure_faultlab()
    tpl = str(campaign.template())
    try:
        base = job(tpl, "baseline", [])
        assert base["cls"] == "OK", base
        counts = {"ui": {k: v for k, v in base["counts"]["ui"].items() if k in CALLS}, "child": {}}
        assert set(counts["ui"]) == set(CALLS), counts
        plan = campaign.plan_sweep(counts, 40, True)
        with campaign.ProcessPoolExecutor(min(6, os.cpu_count() or 2)) as pool:
            msgs, pw = pool.submit(messages, tpl), pool.submit(password)
            res = list(pool.map(job, [tpl] * len(plan), [p[0] for p in plan], [p[1] for p in plan]))
            msgs.result()
            pw.result()
        bad = [(r["tag"], r["verdicts"]) for r in res if r["cls"] != "OK"]
        assert not bad, bad
        print(f"[PASS] SF1. {len(res)} failing starts: every one is overcome or explained")
        by = {r["tag"]: r for r in res}
        single = [t for t in by if not t.endswith("+") and t.split("@")[0].split(":")[1:3] in (["getdents64", "EIO"], ["ioctl", "EIO"], ["write", "EIO"])]
        for t in single:
            assert "no_initial_render" not in by[t]["notes"] and not by[t]["exit"], (t, by[t]["notes"], by[t]["exit"])
        assert len(single) >= 12, single
        print(f"[PASS] SF3. {len(single)} single failures of the terminal or a listing leave no trace")
    finally:
        shutil.rmtree(tpl, ignore_errors=True)
    print("ALL START FAULT TESTS PASSED.")
    return 0


def messages(tpl: str) -> None:
    r = job(tpl, "mmap for good", [f"e:u:9:1:0:{ENOMEM}:any"])
    assert r["exit"] == 1 and "duop: cannot start: not enough memory" in last_words(r), r
    r = job(tpl, "ioctl for good", [f"e:u:16:1:0:{EIO}:any"])
    assert r["exit"] == 1 and "duop: cannot start: the terminal refuses its settings" in last_words(r), r
    with tempfile.TemporaryDirectory(prefix="duop_sf_") as d:
        for argv, rules, want in (([str(Path(d) / "gone")], [], "File or directory not found"),
                                  ([d], [f"e:u:217:1:0:{EIO}:any"], "Filesystem operation failed")):
            args = [flab.FAULTLAB, "-o", str(Path(d) / "rep")]
            for x in rules:
                args += ["-r", x]
            s = flab.Session([*args, "--", flab.DUOP, *argv, d], d, {"HOME": d})
            try:
                assert s.wait_for(lambda w=want, t=s: t.on_screen(w), 8), s.vt.full_text()
                assert campaign.quit_app(s, []) and not s.tty_dirty()
            finally:
                s.close()
    print("[PASS] SF2. the reasons are readable")


def password() -> None:
    if not shutil.which("7z"):
        print("[SKIP] SF4: no 7z")
        return
    with tempfile.TemporaryDirectory(prefix="duop_sf_") as d:
        (Path(d) / "f").write_text("text\n")
        subprocess.run(["7z", "a", "-tzip", "-psecret", "-mem=AES256", "e.zip", "f"], cwd=d, check=True, capture_output=True)
        for rule, asked in (([], True), ([f"e:u:16:3:0:{EIO}:any"], False)):              # ioctl 1 and 2 read the mode, 3 sets it
            args = [flab.FAULTLAB, "-o", str(Path(d) / "rep"), *(x for r in rule for x in ("-r", r)), "--", flab.DUOP, "t", "e.zip"]
            s = flab.Session(args, d, {"HOME": d})
            try:
                s.wait_for(lambda t=s: b"e.zip: " in t.raw, 5 if asked else 0.5)
                if asked:
                    s.send(b"secret\r")
                assert s.wait_exit(8) and not s.tty_dirty(), bytes(s.raw)
                assert (b"Password for" in s.raw) == asked and (os.waitstatus_to_exitcode(s.status) == 0) == asked and b"secret" not in s.raw, (asked, s.status, bytes(s.raw))
            finally:
                s.close()
    print("[PASS] SF4. no password in the open")


if __name__ == "__main__":
    sys.exit(main())
