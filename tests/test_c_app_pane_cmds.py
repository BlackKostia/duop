#!/usr/bin/env python3
"""APC: src/app/app_pane_cmds.c - pane commands that used to need the mouse.

App_cmd_sort cycles the sort column and re-sorts; App_cmd_sort_rev flips the order;
App_cmd_copy_path copies the current entry's path via OSC 52; App_cmd_preview_up/_down
scroll the Preview pane only while it is shown; App_cmd_swap lets the panes change places.

APC1 behaviour (x86_64 C, and qemu-aarch64 byte for byte)
APC2 mutation check across src/app/app_pane_cmds.c
"""

from pathlib import Path

import c_harness as H

ROOT = H.ROOT
SRC = "src/app/app_pane_cmds.c"
CORE = [
    "src/core/string.c", "src/core/string_path.c", "src/core/utf8.c",
    "src/core/memory.c", "src/core/mem_prims.c", "src/core/syscall.c",
]


def build(arch: str, t: Path, src_override: Path | None = None) -> Path:
    t.mkdir(parents=True, exist_ok=True)
    full = str(src_override if src_override else (ROOT / SRC))
    return H.build(arch, t, ["tests/harness/app_pane_cmds_cli.c", *CORE], None,
                   cflags=["-I", str(ROOT / "tests/harness"), "-I", str(ROOT / "build"),
                           f'-DAPP_PANE_SRC="{full}"'])


SCRIPT = "\n".join([
    "S 0 0",   # sort cycle Name(0)->Size(1), desc reset
    "S 3 1",   # sort cycle Ext(3)->Name(0) wrap, desc reset to 0
    "R 0",     # reverse: desc 0->1
    "R 1",     # reverse: desc 1->0
    "Y 1",     # copy path, valid cursor
    "Y 0",     # copy path, empty pane -> no-op
    "P n 1 5", # preview up, preview shown
    "P p 1 5", # preview down, preview shown
    "P n 0 5", # preview up, preview OFF -> no-op
    "W 0 0",   # swap: the active pane goes to the right and stays active
    "W 0 1",   # the same from the right
    "W 1 0",   # beside the Preview the pane that comes out is the active one
]) + "\n"

EXPECT = "\n".join([
    "entry", "sort", "back 7", "sync", "R mode=1 desc=0 cur=0 scr=0 nr=1",
    "entry", "sort", "back 7", "sync", "R mode=0 desc=0 cur=0 scr=0 nr=1",
    "entry", "sort", "back 7", "sync", "R desc=1 nr=1",
    "entry", "sort", "back 7", "sync", "R desc=0 nr=1",
    "osc |/dir/file.txt|", "status", "R nr=1",
    "R nr=0",
    "scroll d=-3", "R nr=1",
    "scroll d=3", "R nr=1",
    "R nr=0",
    "events", "vfs", "layout l=2", "R l=2 r=1 a=1 hover=-1 -1 drag=0 nr=1",
    "events", "vfs", "layout l=2", "R l=2 r=1 a=2 hover=-1 -1 drag=0 nr=1",
    "events", "vfs", "layout l=2", "active 2", "R l=2 r=1 a=2 hover=-1 -1 drag=0 nr=1",
]) + "\n"


def test_behaviour(exe: Path) -> str:
    out = H.run_impl("x86_64", exe, "c", stdin=SCRIPT.encode())
    assert out.returncode == 0, out.stderr[-400:]
    got = out.stdout.decode()
    assert got == EXPECT, f"unexpected:\n{got}\nwant:\n{EXPECT}"
    print("[PASS] APC1. sort, reverse, copy-path, preview scroll and swap behave and guard correctly")
    return got


def test_mutations(t: Path, baseline: str) -> None:
    txt = (ROOT / SRC).read_text()
    muts = [
        ("sort-cycle", "m->sort_mode = (m->sort_mode + 1) % (SORT_EXT + 1);",
         "m->sort_mode = (m->sort_mode + 0) % (SORT_EXT + 1);"),
        ("sort-descreset", "m->sort_desc = 0;", "m->sort_desc = 1;"),
        ("rev-xor", "m->sort_desc ^= 1;", "m->sort_desc ^= 0;"),
        ("copy-guard", "if ((uint64_t)pane->cursor >= m->count) return;",
         "if ((uint64_t)pane->cursor > m->count) return;"),
        ("prev-guard", "if (app->right_mode != RIGHT_MODE_PREVIEW) return;",
         "if (app->right_mode == RIGHT_MODE_PREVIEW) return;"),
        ("prev-up-delta", "void App_cmd_preview_up(App *app) { app_preview_scroll(app, -3); }",
         "void App_cmd_preview_up(App *app) { app_preview_scroll(app, 3); }"),
        ("swap-left", "app->left_pane = app->right_pane;", ""),
        ("swap-hover", "pane->hovered_row = pane->hovered_col_hdr = (uint32_t)-1;", ""),
        ("swap-drag", "pane->dragging_scroll = 0;", ""),
        ("swap-active", "if (app->right_mode == RIGHT_MODE_PREVIEW) App_set_active_pane", "if (0) App_set_active_pane"),
    ]
    survivors: list[str] = []

    def check(idx: int, name: str, old: str, new: str) -> None:
        assert old in txt and old != new, name
        mp = t / f"m{idx}" / "app_pane_cmds.c"
        mp.parent.mkdir(parents=True, exist_ok=True)
        mp.write_text(txt.replace(old, new, 1))
        exe = build("x86_64", t / f"mb{idx}", mp)
        r = H.run_impl("x86_64", exe, "c", stdin=SCRIPT.encode())
        if r.returncode == 0 and r.stdout.decode() == baseline:
            survivors.append(name)

    H.parallel([lambda i=i, m=m: check(i, *m) for i, m in enumerate(muts)])
    assert not survivors, f"surviving mutants: {survivors}"
    print(f"[PASS] APC2. {len(muts)}/{len(muts)} mutants killed across app_pane_cmds.c")


def main() -> None:
    with H.workdir() as wd:
        t = Path(wd)
        exe = build("x86_64", t / "x86")
        out = test_behaviour(exe)
        if H.available("aarch64"):
            exe_arm = build("aarch64", t / "arm64")
            r = H.run_impl("aarch64", exe_arm, "c", stdin=SCRIPT.encode())
            assert r.returncode == 0 and r.stdout.decode() == out, "aarch64 differs"
            print("[PASS] APC1b. qemu-aarch64 matches x86_64 byte for byte")
        test_mutations(t, out)


if __name__ == "__main__":
    main()
