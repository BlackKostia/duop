#!/usr/bin/env python3
"""ELF hardening of the built binary (audit 2026-11-16).

EH1 PT_GNU_STACK is present and not executable.  Without the header, kernels older than 5.8 start the process with
    READ_IMPLIES_EXEC, which makes every readable mapping (heap arenas, .bss, the stack) executable.
EH2 no segment is writable and executable at the same time; static, no interpreter, no shared-library dependency
    (initialised `.data` is allowed since the 2026-11-17 relaxation; the size of the binary is not gated)
EH3 a static PIE with RELRO and without relocations in code; two runs are loaded at different addresses, and what was relocated is read-only then
EH4 a broken stack guard ends the program by SIGABRT, and the guard differs from run to run
"""

import os
import re
import shutil
import subprocess
import sys

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BINARY = os.environ.get("DUOP", os.path.join(REPO_ROOT, "duop"))
AUDIT = os.path.join(REPO_ROOT, ".agents/skills/duop-reliability-audit/scripts/audit_elf_hardening.py")


def program_headers() -> list[str]:
    out = subprocess.run(["readelf", "-lW", BINARY], capture_output=True, text=True, check=True).stdout
    return [ln for ln in out.splitlines() if re.match(r"\s+[A-Z_]+\s+0x", ln)]


def test_gnu_stack_present_and_nx() -> None:
    stacks = [ln for ln in program_headers() if ln.split()[0] == "GNU_STACK"]
    assert len(stacks) == 1, "binary has no PT_GNU_STACK header (executable stack/heap on kernels < 5.8)"
    flags = " ".join(stacks[0].split()[6:-1])                     # "RW", "R E", "RWE"
    assert "W" in flags and "E" not in flags, f"GNU_STACK must be RW (non-executable), got {flags!r}: {stacks[0].strip()}"
    print("[PASS] EH1. PT_GNU_STACK present and non-executable")


def test_no_wx_segment_and_audit_passes() -> None:
    for ln in program_headers():
        if ln.split()[0] == "LOAD":
            assert "RWE" not in ln, f"writable+executable segment: {ln.strip()}"
    res = subprocess.run([sys.executable, AUDIT, BINARY], capture_output=True, text=True)
    assert res.returncode == 0, f"audit_elf_hardening failed:\n{res.stdout}{res.stderr}"
    print("[PASS] EH2. No W+X segment; audit_elf_hardening.py passes (requires GNU_STACK)")


def maps_of_a_run() -> list[str]:
    """the mappings of the program at its end, loaded at a random address as usual"""
    out = subprocess.run(["gdb", "-q", "-batch", "-nx", "-ex", "set disable-randomization off", "-ex", "catch syscall exit_group", "-ex", "run",
                          "-ex", "info proc mappings", "-ex", "p/x $fs_base", "-ex", "x/gx $fs_base+0x28", "--args", BINARY, "--version"],
                         capture_output=True, text=True, timeout=60).stdout
    return out.splitlines()


def test_static_pie() -> None:
    head = subprocess.run(["readelf", "-hdW", BINARY], capture_output=True, text=True, check=True).stdout
    assert "DYN (Position-Independent Executable file)" in head and "TEXTREL" not in head and "NEEDED" not in head, head
    assert any(ln.split()[0] == "GNU_RELRO" for ln in program_headers()), "no PT_GNU_RELRO"
    machine = re.search(r"Machine:\s+(.*)", head).group(1)
    if not shutil.which("gdb") or "X86-64" not in machine or os.uname().machine != "x86_64":
        print("[SKIP] EH3: no gdb for a run")
        return
    runs = [maps_of_a_run(), maps_of_a_run()]
    mine = [[ln.split() for ln in r if ln.rstrip().endswith(BINARY)] for r in runs]
    assert all(len(m) >= 5 for m in mine), runs[0]
    assert mine[0][0][0] != mine[1][0][0], f"loaded twice at {mine[0][0][0]}"
    assert [m[4] for m in mine[0]].count("rw-p") == 1 and mine[0][-2][4] == "r--p", mine[0]        # .data alone; the relocated constants before it are locked
    guards = [r[-1].split()[-1] for r in runs]
    assert guards[0] != guards[1] and all(re.fullmatch(r"0x[0-9a-f]{14}00", g) for g in guards), guards
    print("[PASS] EH3. static PIE: random load address, relocated constants read-only, a fresh stack guard")


def test_stack_guard() -> None:
    import c_harness as H
    with H.workdir() as w:
        src = os.path.join(w, "smash.c")
        with open(src, "w") as f:
            f.write('#include "duop_sys.h"\n'
                    "__attribute__((noinline, optimize(\"no-tree-loop-distribute-patterns\"))) static void fill(volatile char *p, int n) "
                    "{ for (int i = 0; i < n; i++) p[i] = 65; }\n"
                    "__attribute__((noinline)) static int smash(int n) { char b[16]; fill(b, n); return b[3]; }\n"
                    "int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv) "
                    "{ (void)argv; (void)envp; (void)auxv; os_fault_guard_install(); return smash(argc > 1 ? 64 : 16) == 65 ? 0 : 1; }\n")
        exe = H.build("x86_64", H.Path(w), [src, "src/core/syscall.c", "src/core/string.c", "src/core/mem_prims.c", "src/core/try_rt.c", "src/core/memory.c"],
                      cflags=["-fstack-protector-strong"])
        good, bad = subprocess.run([str(exe)]), subprocess.run([str(exe), "x"])
        assert good.returncode == 0 and bad.returncode == -6, (good.returncode, bad.returncode)
    syms = subprocess.run(["make", "-pn"], cwd=REPO_ROOT, capture_output=True, text=True).stdout
    assert "-fstack-protector-strong" in syms, "the product is not built with the stack protector"
    print("[PASS] EH4. an overflown buffer ends in SIGABRT")


def main() -> None:
    test_gnu_stack_present_and_nx()
    test_no_wx_segment_and_audit_passes()
    test_static_pie()
    test_stack_guard()
    print("ALL ELF HARDENING TESTS PASSED.")


if __name__ == "__main__":
    main()
