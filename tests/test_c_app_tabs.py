#!/usr/bin/env python3
"""ATB: src/app/app_tabs.c - keyboard tab switching for the active pane.

App_cmd_tab_next / App_cmd_tab_prev cycle the active pane's tabs with wraparound,
reusing FilePane_tab_switch, then refresh the preview and ask for a redraw.

ATB1 behaviour (x86_64 C, and qemu-aarch64 byte for byte):
    - next from the middle advances by one; next from the last wraps to the first
    - prev from the first wraps to the last; prev from the middle steps back
    - a single tab (count <= 1) is a no-op: no switch, no sync, no redraw
    - when FilePane_tab_switch refuses (rc 0) nothing syncs and no redraw is asked
ATB2 mutation check across src/app/app_tabs.c
"""

from pathlib import Path

import c_harness as H

ROOT = H.ROOT
SRC = "src/app/app_tabs.c"
CORE = [
    "src/core/string.c", "src/core/utf8.c", "src/core/memory.c",
    "src/core/mem_prims.c", "src/core/syscall.c",
]


def build(arch: str, t: Path, src_override: Path | None = None) -> Path:
    t.mkdir(parents=True, exist_ok=True)
    full = str(src_override if src_override else (ROOT / SRC))
    return H.build(arch, t, ["tests/harness/app_tabs_cli.c", *CORE], None,
                   cflags=["-I", str(ROOT / "tests/harness"), "-I", str(ROOT / "build"),
                           f'-DAPP_TABS_SRC="{full}"'])


SCRIPT = "\n".join([
    "T n 3 0 1",   # next from 0 -> 1
    "T n 3 2 1",   # next from last -> wrap to 0
    "T p 3 0 1",   # prev from 0 -> wrap to 2
    "T p 3 2 1",   # prev from 2 -> 1
    "T n 1 0 1",   # single tab -> no-op
    "T p 1 0 1",   # single tab -> no-op
    "T n 3 0 0",   # switch refused -> no sync, no redraw
    "T n 0 0 1",   # no tab -> no-op
    "T 3 3 0 1",   # straight to the third
    "T 2 3 1 1",   # there already -> no-op
]) + "\n"


EXPECT = "\n".join([
    "switch idx=1 p=1", "sync 1", "R active=1 nr=1",
    "switch idx=0 p=1", "sync 1", "R active=0 nr=1",
    "switch idx=2 p=1", "sync 1", "R active=2 nr=1",
    "switch idx=1 p=1", "sync 1", "R active=1 nr=1",
    "R active=0 nr=0",
    "R active=0 nr=0",
    "switch idx=1 p=1", "R active=0 nr=0",
    "R active=0 nr=0",
    "switch idx=2 p=1", "sync 1", "R active=2 nr=1",
    "R active=1 nr=0",
]) + "\n"


def test_behaviour(exe: Path) -> str:
    out = H.run_impl("x86_64", exe, "c", stdin=SCRIPT.encode())
    assert out.returncode == 0, out.stderr[-300:]
    got = out.stdout.decode()
    assert got == EXPECT, f"unexpected:\n{got}\nwant:\n{EXPECT}"
    print("[PASS] ATB1. app_tabs cycles tabs with wraparound and no-ops on a single tab")
    return got


def test_mutations(t: Path, baseline: str) -> None:
    txt = (ROOT / SRC).read_text()
    muts = [
        ("count-0", "if (count == 0) return;", "if (count == -1) return;"),
        ("wrap-mod", "((int32_t)pane->active_tab + dir + count) % count);",
         "((int32_t)pane->active_tab + dir + count));"),
        ("switch-rc", "!FilePane_tab_switch(pane, idx)) return;",
         "FilePane_tab_switch(pane, idx)) return;"),
        ("same-tab", "idx == (int32_t)pane->active_tab || ", ""),
        ("redraw", "app->need_redraw = 1;", "app->need_redraw = 0;"),
        ("next-dir", "void App_cmd_tab_next(App *app) { app_tab_cycle(app, 1); }",
         "void App_cmd_tab_next(App *app) { app_tab_cycle(app, -1); }"),
        ("prev-dir", "void App_cmd_tab_prev(App *app) { app_tab_cycle(app, -1); }",
         "void App_cmd_tab_prev(App *app) { app_tab_cycle(app, 1); }"),
    ]
    survivors: list[str] = []

    def check(idx: int, name: str, old: str, new: str) -> None:
        assert old in txt and old != new, name
        mp = t / f"m{idx}" / "app_tabs.c"
        mp.parent.mkdir(parents=True, exist_ok=True)
        mp.write_text(txt.replace(old, new, 1))
        exe = build("x86_64", t / f"mb{idx}", mp)
        r = H.run_impl("x86_64", exe, "c", stdin=SCRIPT.encode())
        if r.returncode == 0 and r.stdout.decode() == baseline:
            survivors.append(name)

    H.parallel([lambda i=i, m=m: check(i, *m) for i, m in enumerate(muts)])
    assert not survivors, f"surviving mutants: {survivors}"
    print(f"[PASS] ATB2. {len(muts)}/{len(muts)} mutants killed across app_tabs.c")


def main() -> None:
    with H.workdir() as wd:
        t = Path(wd)
        exe = build("x86_64", t / "x86")
        out = test_behaviour(exe)
        if H.available("aarch64"):
            exe_arm = build("aarch64", t / "arm64")
            r = H.run_impl("aarch64", exe_arm, "c", stdin=SCRIPT.encode())
            assert r.returncode == 0 and r.stdout.decode() == out, "aarch64 differs"
            print("[PASS] ATB1b. qemu-aarch64 matches x86_64 byte for byte")
        test_mutations(t, out)


if __name__ == "__main__":
    main()
