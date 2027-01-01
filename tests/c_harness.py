"""Build and run freestanding C test programs (pal_start + PAL syscalls + src/ modules) on x86_64 and aarch64.

A harness is a C file defining duop_main(); modules under test are compiled from src/ with the same ABI flags as the
product (Makefile CFLAGS). aarch64 binaries run under qemu-user. Nothing here links libc.
"""

import hashlib
import os
import shutil
import stat
import subprocess
import tempfile
import threading
import time
from collections.abc import Callable
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
COMMON = ["-std=gnu2x", "-Os", "-ffreestanding", "-fno-pic", "-fno-pie", "-fcf-protection=none", "-fno-stack-protector",
          "-fno-asynchronous-unwind-tables", "-fno-unwind-tables", "-fno-ident", "-funsigned-char", "-fno-strict-aliasing",
          "-fno-common", "-ffunction-sections", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "include")]
PAL_FILES = ["pal_start", "pal_sys_fd", "pal_sys_path", "pal_sys_proc", "pal_sys_mem", "pal_simd", "pal_crc", "pal_os", "pal_file",
             "pal_fault", "pal_time", "pal_pty", "pal_sandbox"]
SHIMS = "tests/harness/pal_shims.c"
# For x86_64 programs with their own _start, linked with the product's objects: what pal_start does for the stack guard at %fs:0x28.
GUARD_START = """_start:
    mov eax, 158                      # arch_prctl
    mov edi, 0x1002                   # ARCH_SET_FS
    lea rsi, [rip + h_guard_tls]
    syscall
    .lcomm h_guard_tls, 64
"""
ARCHS = {
    "x86_64": dict(cc=["gcc"], extra=["-fno-stack-clash-protection"], as_=["as"], ld=["ld"], run=[]),
    "aarch64": dict(cc=["clang", "--target=aarch64-linux-gnu", "-mno-outline-atomics"], extra=[],
                    as_=["aarch64-linux-gnu-as"], ld=["aarch64-linux-gnu-ld"], run=["qemu-aarch64"]),
}


JOBS = max(1, int(os.environ.get("DUOP_TEST_JOBS", "0")) or min(8, os.cpu_count() or 2))   # parallel compiler / assembler processes per build

def _private_cache() -> None:
    """Programs under test keep archive indexes in $XDG_CACHE_HOME/duop (src/fs/arc_cache.c): every test process gets its own empty one (removed at exit),
    never the user's ~/.cache. A runner that already chose one (tests/run_tests.py) keeps it."""
    if os.environ.get("DUOP_TEST_CACHE_SET"):
        return
    d = tempfile.mkdtemp(prefix="duop-xdgcache-")
    os.environ["XDG_CACHE_HOME"] = d
    os.environ["DUOP_TEST_CACHE_SET"] = "1"
    import atexit
    atexit.register(shutil.rmtree, d, True)


_private_cache()



def parallel(jobs: list[Callable[[], None]]) -> None:
    """Run independent tool invocations concurrently; the first failure is raised after all have finished."""
    with ThreadPoolExecutor(max_workers=JOBS) as pool:
        for f in [pool.submit(j) for j in jobs]:
            f.result()


def available(arch: str) -> bool:
    t = ARCHS[arch]
    return all(shutil.which(x[0]) for x in (t["cc"], t["as_"], t["ld"])) and (not t["run"] or shutil.which(t["run"][0]))


def _obj_cache_dir() -> Path:
    base = Path("/dev/shm") if Path("/dev/shm").is_dir() and os.access("/dev/shm", os.W_OK) else Path(tempfile.gettempdir())
    return base / f"duop_obj_cache_{os.getuid()}"


OBJ_CACHE = _obj_cache_dir()


def _header_stamp(arch: str) -> str:
    """Fast fingerprint of all headers under include/ and build/ so cached objects invalidate immediately on any header edit."""
    parts: list[str] = []
    for base in (ROOT / "include", ROOT / "include/os/linux", ROOT / f"include/os/linux/{arch}", ROOT / "build"):
        if not base.is_dir():
            continue
        for p in sorted(base.iterdir()):
            if p.suffix in (".h", ".inc") and p.is_file():
                st = p.stat()
                parts.append(f"{p.name}:{st.st_mtime_ns}:{st.st_size}")
    return hashlib.sha256("\n".join(parts).encode()).hexdigest()[:16]


def _can_cache_c(src: Path) -> bool:
    """Cache only repo C modules (src/, build/, pal_shims.c); never cache harnesses/mutants under tests/harness/*_cli.c or /tmp."""
    if os.environ.get("DUOP_NO_TEST_CACHE") == "1":
        return False
    try:
        rel = src.resolve().relative_to(ROOT.resolve()).as_posix()
    except ValueError:
        return False
    return rel.startswith(("src/", "build/")) or rel == SHIMS


def _strip_harness_src_defs(flags: list[str] | None) -> list[str]:
    return [f for f in (flags or ()) if not (f.startswith("-D") and "_SRC=" in f)]


def _cached_compile(cmd_base: list[str], src: Path, out_fallback: Path, key_parts: list[str]) -> tuple[Path, Callable[[], None] | None]:
    if os.environ.get("DUOP_NO_TEST_CACHE") == "1":
        return out_fallback, lambda: subprocess.run([*cmd_base, str(src), "-o", str(out_fallback)], check=True, capture_output=True) and None
    st = src.stat()
    key = hashlib.sha256("\0".join([*key_parts, str(src), str(st.st_mtime_ns), str(st.st_size)]).encode()).hexdigest()[:24]
    OBJ_CACHE.mkdir(parents=True, exist_ok=True)
    cached = OBJ_CACHE / f"{src.stem}_{key}.o"
    if cached.is_file():
        _touch(cached)
        return cached, None

    def compile_atomic() -> None:
        if cached.is_file():
            return
        tmp = OBJ_CACHE / f".{src.stem}_{key}.{os.getpid()}.{id(cmd_base)}.tmp.o"
        try:
            subprocess.run([*cmd_base, str(src), "-o", str(tmp)], check=True, capture_output=True)
            os.replace(tmp, cached)
        finally:
            if tmp.exists():
                tmp.unlink(missing_ok=True)

    return cached, compile_atomic


def _codegen_flags(cmd: list[str]) -> list[str]:
    """The flags of a compiler command that can change the object once the source is preprocessed (-I / -D are already folded in)."""
    out, skip = [], False
    for f in cmd:
        if skip:
            skip = False
        elif f in ("-I", "-D"):
            skip = True
        elif not f.startswith(("-I", "-D")):
            out.append(f)
    return out


def _touch(cached: Path) -> None:
    """Keep a used object young: run_tests.py prunes cache entries that no build has used for days."""
    try:
        if time.time() - cached.stat().st_mtime > 43200:
            os.utime(cached)
    except OSError:
        pass


def _pp_cached_compile(cc: list[str], src: Path, slot: list[str]) -> Callable[[], None]:
    """Sources outside the repo modules (harnesses, mutant copies, generated tests) are cached by their preprocessed text: a mutant
    recompiles only the file it changed (and the ones including a changed header). No source uses __FILE__ / __LINE__, so -P is safe."""
    def go() -> None:
        pre = subprocess.run([*cc[:-1], "-E", "-P", str(src)], check=True, capture_output=True).stdout
        key = hashlib.sha256("\0".join(_codegen_flags(cc)).encode() + b"\0" + pre).hexdigest()[:32]
        cached = OBJ_CACHE / f"{src.stem}_p{key}.o"
        if not cached.is_file():
            OBJ_CACHE.mkdir(parents=True, exist_ok=True)
            tmp = OBJ_CACHE / f".{src.stem}_p{key}.{os.getpid()}.{threading.get_ident()}.tmp.o"
            try:
                subprocess.run([*cc, str(src), "-o", str(tmp)], check=True, capture_output=True)
                os.replace(tmp, cached)
            finally:
                tmp.unlink(missing_ok=True)
        else:
            _touch(cached)
        slot.append(str(cached))
    return go


def build(arch: str, work: Path, c_files: list[str], extra_objs: list[Path] | None = None, cflags: list[str] | None = None,
          pal_override: dict[str, Path] | None = None) -> Path:
    """c_files: repo-relative or absolute .c paths (harness + modules under test); extra_objs: prebuilt objects to link too;
    pal_override: PAL file name -> replacement .s (mutation checks of the PAL itself)."""
    t = ARCHS[arch]
    pal = ROOT / f"src/os/linux/{arch}"
    hdr_fp = _header_stamp(arch)
    jobs: list[Callable[[], None]] = []
    objs: list[str] = []

    def tool(cmd: list[str]) -> Callable[[], None]:
        return lambda: subprocess.run(cmd, check=True, capture_output=True) and None

    as_base = [*t["as_"], "-I", str(ROOT / f"include/os/linux/{arch}"), "-I", str(ROOT / "include")]
    for name in PAL_FILES:
        o = work / f"{name}.o"
        override = (pal_override or {}).get(name)
        src = override or (pal / f"{name}.s")
        if override is None:
            cached, job = _cached_compile(as_base, src, o, [arch, "as", hdr_fp, *as_base])
            if job:
                jobs.append(job)
            objs.append(str(cached))
        else:
            jobs.append(tool([*as_base, str(src), "-o", str(o)]))
            objs.append(str(o))
    cc_base = [*t["cc"], *COMMON, *t["extra"], *(cflags or []), "-c"]
    cc_cached_base = [*t["cc"], *COMMON, *t["extra"], *_strip_harness_src_defs(cflags), "-c"]
    for i, c in enumerate(dict.fromkeys([*map(str, c_files), SHIMS])):
        src = Path(c) if Path(c).is_absolute() else ROOT / c
        o = work / f"c{i}_{src.stem}.o"
        if _can_cache_c(src):
            cached, job = _cached_compile(cc_cached_base, src, o, [arch, "cc", hdr_fp, *cc_cached_base])
            if job:
                jobs.append(job)
            objs.append(str(cached))
        elif os.environ.get("DUOP_NO_TEST_CACHE") != "1":
            slot: list[str] = []
            jobs.append(_pp_cached_compile(cc_base, src, slot))
            objs.append(slot)                                                   # type: ignore[arg-type]  # filled by the job
        else:
            jobs.append(tool([*cc_base, str(src), "-o", str(o)]))
            objs.append(str(o))
    if jobs:
        parallel(jobs)
    objs = [o[0] if isinstance(o, list) else o for o in objs]
    objs.extend(str(o) for o in extra_objs or [])
    exe = work / "prog"
    # pal_fault/pal_file reference mem_copy and try_rt helpers in some builds; --unresolved-symbols keeps unused paths gc'd
    subprocess.run([*t["ld"], "-z", "noexecstack", "--gc-sections", *objs, "-o", str(exe)], check=True, capture_output=True)
    return exe


def run(arch: str, exe: Path, args: list[str] | None = None, stdin: bytes = b"", timeout: int = 120) -> subprocess.CompletedProcess:
    return subprocess.run([*ARCHS[arch]["run"], str(exe), *(args or [])], input=stdin, capture_output=True, timeout=timeout)


def workdir() -> tempfile.TemporaryDirectory:
    return tempfile.TemporaryDirectory(prefix="duop_c_")


def rename_defined_globals(objs: list[Path], prefix: str) -> None:
    """Prefix every global symbol *defined* in any of objs (and its references inside objs); externals such as PAL
    functions stay untouched. Used to link a frozen reference .s next to the C module that replaces it."""
    names: set[str] = set()
    for o in objs:
        out = subprocess.run(["nm", "-g", "--defined-only", str(o)], capture_output=True, text=True, check=True).stdout
        names.update(line.split()[-1] for line in out.splitlines() if line.strip())
    args = [a for n in sorted(names) for a in ("--redefine-sym", f"{n}={prefix}{n}")]
    for o in objs:
        subprocess.run(["objcopy", *args, str(o)], check=True)


# ---- shared utilities for differential tests (E8) -------------------------------------------------------------------------------
OPTIONAL_PAL = ("pal_thread", "pal_du")          # PAL files `build(pal_extra=...)` links on request (most harnesses do not need them)


def version_dir(work: Path) -> Path:
    """work/ver with version.inc (asm macros) and version.h (C macro) of the current VERSION: what the Makefile writes into build/."""
    version = (ROOT / "VERSION").read_text().strip()
    ver = work / "ver"
    ver.mkdir(exist_ok=True)
    (ver / "version.inc").write_text(f'.macro DUOP_VER_ASCII\n    .ascii "{version}"\n.endm\n.macro DUOP_VER_ASCIZ\n    .asciz "{version}"\n.endm\n')
    (ver / "version.h").write_text(f'#pragma once\n#define DUOP_VERSION "{version}"\n')
    return ver


def build_with_refs(arch: str, work: Path, c_files: list[str], refs: list[str], cflags: list[str] | None = None,
                    asflags: list[str] | None = None, prefix: str = "ref_", pal_extra: tuple[str, ...] = ()) -> Path:
    """Assemble every frozen reference .s of `refs` (repo-relative) with the product include paths and the real version.inc,
    prefix its defined globals with `prefix`, and link it next to `c_files` (the C replacement keeps the original names)."""
    t = ARCHS[arch]
    ver = version_dir(work)
    objs: list[Path] = []
    for i, ref in enumerate(refs):
        o = work / f"ref{i}_{Path(ref).stem}.o"
        subprocess.run([*t["as_"], *(asflags or []), "-I", str(ROOT / f"include/os/linux/{arch}"), "-I", str(ROOT / "include"), "-I", str(ver),
                        str(ROOT / ref), "-o", str(o)], check=True, capture_output=True)
        objs.append(o)
    if objs:
        rename_defined_globals(objs, prefix)
    for name in pal_extra:
        assert name in OPTIONAL_PAL, name
        o = work / f"{name}.o"
        subprocess.run([*t["as_"], "-I", str(ROOT / f"include/os/linux/{arch}"), "-I", str(ROOT / "include"),
                        str(ROOT / f"src/os/linux/{arch}/{name}.s"), "-o", str(o)], check=True, capture_output=True)
        objs.append(o)
    return build(arch, work, c_files, objs, cflags=["-I", str(ver), *(cflags or [])])


def snapshot(root: Path, scrub: Callable[[bytes], bytes] | None = None, skip: tuple[str, ...] = ()) -> list[tuple]:
    """Deterministic picture of a tree for comparing what two implementations did to identical copies: (relative path, kind,
    mode, content / link target). A FIFO, socket or device is recorded by mode only - opening a FIFO would block forever.
    skip: directory names recorded themselves but never walked into, at any level (a 600-level chain costs seconds of path lookups)."""
    def walk(d: Path):                                                  # rglob("*") with pruning: no symlinked dirs, unreadable dirs skipped
        try:
            children = list(d.iterdir())
        except OSError:
            return
        for c in children:
            yield c
            if c.name not in skip and c.is_dir() and not c.is_symlink():
                yield from walk(c)

    snap: list[tuple] = []
    for p in sorted(walk(root) if skip else root.rglob("*")):
        rel, st = str(p.relative_to(root)), p.lstat()
        if p.is_symlink():
            snap.append((rel, "l", os.readlink(p)))
        elif p.is_dir():
            snap.append((rel, "d", oct(st.st_mode & 0o7777)))
        elif not stat.S_ISREG(st.st_mode):
            snap.append((rel, "s", oct(st.st_mode)))
        else:
            data = p.read_bytes()
            snap.append((rel, "f", oct(st.st_mode & 0o7777), scrub(data) if scrub else data))
    return snap


def mutcheck(source: Path, mutants: list[tuple[str, str, str]], detected: Callable[[Path, int], bool], work: Path) -> list[str]:
    """Mutation check: for each (name, old, new) write source with the first `old` replaced by `new` to work/mut<i><suffix> and ask
    `detected(path, i)` whether the test suite notices. Returns the names of surviving mutants (the caller asserts the list is empty,
    or documents each survivor as behaviourally equivalent). A vanished anchor or a mutant identical to the source fails loudly."""
    text = source.read_text()
    survivors: list[str] = []
    for i, (name, old, new) in enumerate(mutants):
        assert old in text, f"mutation anchor vanished: {name}"
        assert old != new, f"mutation '{name}' changes nothing"
        path = work / f"mut{i}{source.suffix}"
        path.write_text(text.replace(old, new, 1))
        if not detected(path, i):
            survivors.append(name)
    return survivors


class KillMemo:
    """Which check noticed each mutant last time (a script tag, a record index), kept in .test-state/mutkills/<suite>.json (outside build/,
    which `make release` cleans): the next run tries that check first, so a mutant usually costs one check instead of all the ones before
    it. Only the order changes - a mutant still survives only when every check passes - and a stale or missing memo merely costs time.
    Thread safe; saved when the process exits."""

    def __init__(self, suite: str):
        import atexit
        import json
        self.path = ROOT / ".test-state/mutkills" / f"{Path(suite).stem}.json"
        try:
            self.hints: dict[str, object] = json.loads(self.path.read_text())
        except (OSError, ValueError):
            self.hints = {}
        self.lock, self.dirty = threading.Lock(), False
        atexit.register(self.save)

    def hint(self, name: str) -> object:
        with self.lock:
            return self.hints.get(name)

    def put(self, name: str, hint: object) -> None:
        with self.lock:
            if self.hints.get(name) != hint:
                self.hints[name], self.dirty = hint, True

    def order(self, name: str, checks: list) -> list:
        h = self.hint(name)
        return [h, *(c for c in checks if c != h)] if h in checks else list(checks)

    def noticed(self, name: str, checks, differs: Callable[[object], bool]) -> bool:
        """True at the first check for which differs(check) holds (remembered for the next run); False when none does. A check that
        raises (a crash, a timeout) is remembered too, and the exception goes on to the caller, which counts it as noticed."""
        for c in self.order(name, list(checks)):
            try:
                hit = differs(c)
            except BaseException:
                self.put(name, c)
                raise
            if hit:
                self.put(name, c)
                return True
        return False

    def save(self) -> None:
        import json
        with self.lock:
            if not self.dirty:
                return
            try:
                self.path.parent.mkdir(parents=True, exist_ok=True)
                tmp = self.path.with_suffix(f".{os.getpid()}.tmp")
                tmp.write_text(json.dumps(self.hints, sort_keys=True, indent=0))
                os.replace(tmp, self.path)
                self.dirty = False
            except OSError:
                pass


def run_impl(arch: str, exe: Path, impl: str, *args: str, stdin: bytes = b"", env: dict[str, str] | None = None,
             timeout: int = 120) -> subprocess.CompletedProcess:
    """One run of a script_cli-style harness: argv = [impl, *args], script on stdin, a clean environment plus `env`."""
    e = {"PATH": "/usr/bin:/bin", **(env or {})}
    return subprocess.run([*ARCHS[arch]["run"], str(exe), impl, *args], input=stdin, capture_output=True, env=e, timeout=timeout)


def diff_impls(exe: Path, *args: str, stdin: bytes = b"", env: dict[str, str] | None = None, arch: str = "x86_64",
               impls: tuple[str, str] = ("ref", "c")) -> bytes:
    """Run the oracle and the C implementation (one per process) on the same script and require identical exit status, stdout and
    stderr; the failure message shows the first differing lines. Returns the C implementation's stdout."""
    a = run_impl(arch, exe, impls[0], *args, stdin=stdin, env=env)
    b = run_impl(arch, exe, impls[1], *args, stdin=stdin, env=env)
    assert a.returncode == 0 and b.returncode == 0, (args, a.returncode, a.stderr[-200:], b.returncode, b.stderr[-200:])
    if (a.stdout, a.stderr) != (b.stdout, b.stderr):
        pairs = [(x, y) for x, y in zip(a.stdout.splitlines(), b.stdout.splitlines()) if x != y][:3]
        raise AssertionError(f"{impls[0]} and {impls[1]} differ for {args[:3]}: {pairs or (a.stderr[:200], b.stderr[:200])}")
    return b.stdout


def perf_gate(exe: Path, *args: str, stdin: bytes = b"", max_ratio: float = 1.15, repeats: int = 3, retries: int = 2,
              arch: str = "x86_64") -> tuple[float, float]:
    """Compare best-of-`repeats` wall time of C vs frozen asm oracle (hot-render perf gate, plan U0b); retries on host jitter."""
    import time
    best_ref = best_c = float("inf")
    for attempt in range(retries + 1):
        refs, cs = [], []
        for _ in range(repeats):
            for impl, bucket in (("ref", refs), ("c", cs)):
                t0 = time.perf_counter()
                res = run_impl(arch, exe, impl, *args, stdin=stdin)
                dt = time.perf_counter() - t0
                assert res.returncode == 0, (impl, res.returncode, res.stderr[-200:])
                bucket.append(dt)
        best_ref, best_c = min(refs), min(cs)
        if best_c <= best_ref * max_ratio:
            return best_ref, best_c
        if attempt == retries:
            raise AssertionError(f"perf regression: C {best_c * 1e3:.2f} ms > {max_ratio:.2f}x asm {best_ref * 1e3:.2f} ms")
    return best_ref, best_c
