#!/usr/bin/env python3
"""U2b.8: src/ui/fuzzy_dialog.c versus frozen x86_64 assembly
(tests/harness/fuzzy_dialog_reference.s): FuzzyDialog (Command Palette & Fuzzy Finder).

FZ1 differential (x86_64):
    - Mode 0 (Command Palette): 24 built-in commands + 2 pkg actions (payload 0x1000+i),
      fuzzy filtering, insertion sort by descending score, scrolling past 14 visible rows,
      UP/DOWN, Backspace, ENTER/ESC, unhandled key delegation
    - Mode 1 (Fuzzy Finder): dir_fuzzy_collect on temp tree, filtering, empty match -> NULL,
      selected relative path
FZ2 real asm bug fixes proven in C:
    - OOM on struct / items_ptr / matches_ptr returns NULL with 0 leaked blocks
      (asm dereferenced NULL items_ptr)
    - Render uses Dialog_draw_frame(d, scr, th, nullptr, nullptr), theme argument, and
      ScreenBuffer_set_cell_pen -> highlights selected row (accent_fg/cursor_active_bg) and
      matched query characters (accent/... a=1)
FZ5 the window while the folders are still read: names join the list, the best one is first, a cursor that was moved stays on its name,
    Enter without a match waits, the foot tells how many names there are, and the loop does not sleep until the end
FZ3 qemu-aarch64: matches x86_64 byte for byte (diff + render + OOM)
FZ4 mutation check across src/ui/fuzzy_dialog.c
"""

import subprocess
from pathlib import Path

import c_harness as H

ROOT = H.ROOT
SRC = "src/ui/fuzzy_dialog.c"
REF = "tests/harness/fuzzy_dialog_reference.s"
CORE = [
    "src/core/oop_rt.c", "src/core/string.c", "src/core/string_path.c", "src/core/utf8.c",
    "src/core/memory.c", "src/core/syscall.c", "src/core/mem_prims.c", "src/core/string_format.c",
    "src/tui/screen.c", "src/tui/screen_buffer.c", "src/tui/screen_text.c", "src/tui/screen_rect.c",
    "src/fs/dir_fuzzy.c", "src/fs/dir_fuzzy_walk.c",
    "build/i18n_en.c",
    "src/ui/dialog.c",
]

KEY_UP = 0x100001
KEY_DOWN = 0x100002
KEY_BACKSPACE = 0x10000B
KEY_ENTER = 0x10000E
KEY_ESC = 0x10000F


def build(arch: str, t: Path, src_override: Path | None = None) -> Path:
    t.mkdir(parents=True, exist_ok=True)
    inc = ["-I", str(ROOT / f"include/os/linux/{arch}"), "-I", str(ROOT / "include")]
    extra = []
    if arch == "x86_64":
        o = t / "fuzzy_dialog_reference.o"
        subprocess.run(["as", *inc, str(ROOT / REF), "-o", str(o)], check=True, capture_output=True)
        H.rename_defined_globals([o], "ref_")
        subprocess.run(["objcopy", "--redefine-sym", "Object_alloc=fake_object_alloc", str(o)],
                       check=True, capture_output=True)
        extra.append(o)
    full = str(src_override if src_override else (ROOT / SRC))
    return H.build(arch, t, ["tests/harness/fuzzy_dialog_cli.c", *CORE], extra,
                   cflags=["-I", str(ROOT / "tests/harness"), "-I", str(ROOT / "build"),
                           f'-DFZ_SRC="{full}"'])


def build_script(tree: Path) -> str:
    return "\n".join([
        # Mode 0: Command Palette (26 items: 24 built-in + 2 pkg)
        "N 0",
        "R",
        # Scroll down 16 times -> scroll advances past FUZ_VIS_ROWS (14) to 2, then back up to 0
        *[f"K 0x{KEY_DOWN:x} 0" for _ in range(16)],
        "R",
        *[f"K 0x{KEY_UP:x} 0" for _ in range(16)],
        # Type "pl" -> matches Plugin actions (payload 0x1000/0x1001), renders accent highlight
        f"K 0x{ord('p'):x} 0",
        f"K 0x{ord('l'):x} 0",
        "R",
        f"K 0x{KEY_DOWN:x} 0",
        f"K 0x{KEY_BACKSPACE:x} 0",
        f"K 0x{KEY_BACKSPACE:x} 0",
        f"K 0x{KEY_BACKSPACE:x} 0",  # BS on empty
        # Type "zzz" -> 0 matches -> get_selected == 0
        f"K 0x{ord('z'):x} 0",
        f"K 0x{ord('z'):x} 0",
        f"K 0x{ord('z'):x} 0",
        f"K 0x{KEY_ENTER:x} 0",
        f"K 0x{KEY_ESC:x} 0",
        # Mode 1: Fuzzy Finder on temp tree
        f"N 1 {tree}",
        "R",
        f"K 0x{ord('m'):x} 0",
        f"K 0x{ord('a'):x} 0",
        f"K 0x{ord('i'):x} 0",
        f"K 0x{ord('n'):x} 0",
        "R",
        f"K 0x{KEY_ENTER:x} 0",
    ]) + "\n"


def test_differential(exe: Path, tree: Path) -> tuple[str, str]:
    s = build_script(tree).encode()
    out = H.diff_impls(exe, stdin=s).decode()
    for needle in ("tot=26 mc=26", "scr=2", "sel=4096", "sel=4097",
                   "q=zzz sel=0", "sel=src/main.c",
                   "call App_close_dialog 1 1", "call App_close_dialog 1 2"):
        assert needle in out, f"coverage missing: {needle}"
    print(f"[PASS] FZ1. fuzzy_dialog state/sort/keys/selection match frozen asm ({len(out.splitlines())} lines)")

    r_oom = H.run_impl("x86_64", exe, "oom")
    assert r_oom.returncode == 0 and "OOM k=7 null=1 live=0" in r_oom.stdout.decode(), r_oom.stdout.decode()
    r_ren = H.run_impl("x86_64", exe, "R", stdin=s)
    assert r_ren.returncode == 0
    ro = r_ren.stdout.decode()
    for needle in ("> pl", "Plugin: Format Code", "accent_fg/cursor_active_bg",
                   "accent/cursor_active_bg a=1", "accent/dialog_bg a=1", "text/dialog_bg a=0"):
        assert needle in ro, f"render coverage missing: {needle}"
    print("[PASS] FZ2. C fixes OOM crash/leaks and renders matched chars & selection via ScreenBuffer_set_cell_pen")
    return out, ro


def slow_script(tree: Path, down: bool) -> str:
    """the finder with the smallest steps: Enter at once, "main", what the root holds, then the folder below"""
    return "\n".join(["S 1", f"N 1 {tree}", f"K 0x{KEY_ENTER:x} 0", *[f"K 0x{ord(c):x} 0" for c in "main"], "T", "R",
                      *([f"K 0x{KEY_DOWN:x} 0"] if down else []), *["T"] * 8, "R", f"K 0x{KEY_ENTER:x} 0"]) + "\n"


def slow_states(exe: Path, arch: str, tree: Path, down: bool) -> list[dict[str, str]]:
    r = H.run_impl(arch, exe, "c", stdin=slow_script(tree, down).encode())
    assert r.returncode == 0, r
    return [dict(w.split("=", 1) for w in ln.split() if "=" in w) for ln in r.stdout.decode().splitlines() if " tot=" in ln]


def test_while_reading(exe: Path, arch: str, t: Path) -> None:
    tree = t / f"slow_{arch}"
    (tree / "sub").mkdir(parents=True)
    for n in ("xmain1", "xmain2", "sub/main", "sub/other"):
        (tree / n).write_text("x")
    for down in (False, True):
        st = slow_states(exe, arch, tree, down)
        enter, typed, root, end = st[1], st[5], st[6], st[-1]
        assert enter["res"] == "0" and enter["tot"] == "0", ("Enter waits for the first match", enter)
        assert typed["q"] == "main" and typed["tot"] == "0", typed
        assert root["tot"] == "3" and root["mc"] == "2" and root["wait"] == "0" and root["redr"] == "1", root
        assert end["tot"] == "5" and end["mc"] == "3" and end["res"] == "1" and end["cur"] == ("2" if down else "0"), end
        assert end["sel"] == (st[7]["sel"] if down else "sub/main"), (down, st[7], end)
        last = st[-2]
        assert last["wait"] == "500" and last["redr"] == "0", ("at the end the loop sleeps again", last)
    r = H.run_impl(arch, exe, "R", stdin=slow_script(tree, False).encode()).stdout.decode()
    first, last = r.split("\nR\n")[1:3]
    assert "Names so far: 3" in first and "Names so far" not in last and "Esc: Close" in last, r
    print(f"[PASS] FZ5. names come in while the window is open ({arch})")


def test_mutations(t: Path, exe0: Path, tree: Path, base_diff: str, base_ren: str) -> None:
    slow = slow_script(t / "slow_x86_64", True).encode()
    base_slow = H.run_impl("x86_64", exe0, "c", stdin=slow).stdout.decode()
    s = build_script(tree).encode()
    muts = [
        ("pkg-base", "items[d->total_cnt].pad = (int32_t)(0x1000 + i);",
                     "items[d->total_cnt].pad = (int32_t)(0x2000 + i);", "c", base_diff),
        ("sort-skip", "if (d->query_buf[0] && d->match_cnt > had) fuz_sort(matches, d->match_cnt);", "(void)fuz_sort, (void)had;", "c", base_diff),
        ("sort-dir", "by[at[rank]++] = m[i];", "by[n - 1 - at[rank]++] = m[i];", "c", base_diff),
        ("score-neg", "if (sc < 0) continue;", "if (sc <= 0) continue;", "c", base_diff),
        ("row-mask", "if (ch_idx < 64 && (mask & (1ULL << ch_idx)))",
                     "if (0 && ch_idx < 64 && (mask & (1ULL << ch_idx)))", "R", base_ren),
        ("row-sel", "if (selected) {", "if (0 && selected) {", "R", base_ren),
        ("key-dn-scr", "if (c >= (int)d->scroll + fuz_rows(d))",
                       "if (c > (int)d->scroll + fuz_rows(d))", "c", base_diff),
        ("key-up-scr", "if (c < (int)d->scroll) d->scroll = (uint32_t)c;",
                       "if (0 && c < (int)d->scroll) d->scroll = (uint32_t)c;", "c", base_diff),
        ("key-bs", "if (line_key(d->query_buf, &d->query_len, 126, key)) fuz_refilter(d);",
                   "if (key != KEY_BACKSPACE && line_key(d->query_buf, &d->query_len, 126, key)) fuz_refilter(d);", "c", base_diff),
        ("key-esc", "if (key == KEY_ESC) { Dialog_on_cancel(&d->base); return 1; }",
                    "if (key == KEY_ESC) { Dialog_on_confirm(&d->base); return 1; }", "c", base_diff),
        ("sel-mode0", "if (self->mode == 0) return (uintptr_t)(uint32_t)it->pad;",
                      "if (self->mode == 9) return (uintptr_t)(uint32_t)it->pad;", "c", base_diff),
        ("sel-empty", "if ((int)self->match_cnt <= 0 || self->cursor >= self->match_cnt) return 0;",
                      "if (0 && ((int)self->match_cnt <= 0 || self->cursor >= self->match_cnt)) return 0;", "c", base_diff),
        ("new-follow", "while (m[d->cursor].item_idx != own) d->cursor++;", "(void)own;", "slow", base_slow),
        ("new-line", "d->scroll = d->cursor - line;", "d->scroll = d->cursor; (void)line;", "slow", base_slow),
        ("new-wait", "if (key == KEY_ENTER && fuz_reading(d) && !d->match_cnt) return 1;", "", "slow", base_slow),
        ("new-sleep", "return d && fuz_reading(d) ? 0 : ms;", "return d ? 0 : ms;", "slow", base_slow),
    ]
    survivors: list[str] = []
    txt = (ROOT / SRC).read_text()

    def check(idx: int, name: str, old: str, new: str, mode: str, base: str) -> None:
        assert old in txt and old != new, name
        mp = t / f"m{idx}" / "fuzzy_dialog.c"
        mp.parent.mkdir(parents=True, exist_ok=True)
        mp.write_text(txt.replace(old, new, 1))
        exe = build("x86_64", t / f"mb{idx}", mp)
        r = H.run_impl("x86_64", exe, "c" if mode == "slow" else mode, stdin=slow if mode == "slow" else s)
        if r.returncode == 0 and r.stdout.decode() == base:
            survivors.append(name)

    H.parallel([lambda i=i, m=m: check(i, *m) for i, m in enumerate(muts)])
    assert not survivors, f"surviving mutants: {survivors}"
    print(f"[PASS] FZ4. {len(muts)}/{len(muts)} mutants killed across fuzzy_dialog.c")


def main() -> None:
    with H.workdir() as wd:
        t = Path(wd)
        tree = t / "proj"
        (tree / "src").mkdir(parents=True)
        (tree / "src" / "main.c").write_text("int main(){}\n")
        (tree / "src" / "domain.c").write_text("int x;\n")
        (tree / "README.md").write_text("# readme\n")

        exe = build("x86_64", t / "x86")
        out, ren = test_differential(exe, tree)
        test_while_reading(exe, "x86_64", t)
        if H.available("aarch64"):
            exe_arm = build("aarch64", t / "arm64")
            test_while_reading(exe_arm, "aarch64", t)
            s = build_script(tree).encode()
            r1 = H.run_impl("aarch64", exe_arm, "c", stdin=s)
            r2 = H.run_impl("aarch64", exe_arm, "R", stdin=s)
            r3 = H.run_impl("aarch64", exe_arm, "oom")
            assert r1.returncode == 0 and r1.stdout.decode() == out, "aarch64 diff mismatch"
            assert r2.returncode == 0 and r2.stdout.decode() == ren, "aarch64 render mismatch"
            assert r3.returncode == 0 and "OOM k=7 null=1 live=0" in r3.stdout.decode(), "aarch64 oom mismatch"
            print("[PASS] FZ3. qemu-aarch64 matches x86_64 byte for byte (diff + render + OOM)")
        test_mutations(t, exe, tree, out, ren)


if __name__ == "__main__":
    main()
