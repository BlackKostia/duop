---
name: duop-ui-i18n-widget
description: >-
  Guides TUI widgets, dialogs, themes, Kitty/ANSI graphics, SGR-1006 mouse hit zones,
  and synchronized English/Ukrainian i18n strings in Duop. Use when editing or
  adding files in src/ui/ or src/tui/, adding Theme colors, or adding localized UI text.
---

# Duop UI Widget & I18n Workflow

## 1. Synchronized English + Ukrainian Localization (Default Project Languages)

Every user-visible string MUST be added/updated immediately in **both** default project languages (`en` + `uk`) in the same change — never hardcode display text inside `src/ui/` or `src/app/`, and never leave one language behind:

1. Add a `.space 8` pointer slot (or `.space N*8` array) to `LangStrings` in `include/types.inc` (new ones: at the end of `include/lang_remote.inc`, which it includes; the C view `LangStrings` in `include/duop_tui.h` is checked against it by `tests/test_abi_layouts.py`).
2. Add the English `<name> = <text>` line at the same position in `src/tui/i18n_en.lang` (same `key = value` format as `lang/*.lang`; arrays `<name>.1 .. <name>.N`; `"…"` keeps outer spaces; escapes `\n \t \" \\`, `{version}`). `tools/gen_i18n.py` compiles it with `include/types.inc` into `build/i18n_en.c` (`lang_en_table` + the key names `i18n_key_offset` searches) for every architecture, and the build fails when a slot has no text or a key is unknown/duplicate. English is the built-in base and the fallback for any key a pack omits; there is no key table to edit.
3. Add the Ukrainian `<name> = <text>` line to `lang/uk.lang` (same quoting/escape rules).
4. **Automatic Hook & Gate**: `.agents/hooks/duop_lifecycle.py` (`PostToolUse`) automatically checks EN+UA i18n symmetry via `check_modularity.py` whenever `src/ui/`, `src/tui/`, `src/app/`, `include/types.inc`, or `lang/uk.lang` is edited, and reminds to synchronize `en` + `uk` translations on UI edits. Other languages are extra `lang/<id>.lang` files — no code change.
5. Access the active language via `i18n_get()` (C: returns `const LangStrings *`; asm: `call i18n_get`, preserves every register except `rax`) and use `->field` / `[rax + LangStrings.<field>]`.

## 2. UTF-8 Column Width & Rendering

- **Column width != byte count**: Cyrillic UTF-8 takes 2 bytes per terminal column, wide glyphs take 2 columns. Measure strings and truncate via `utf8_display_width` (`src/core/utf8.c`), never raw `str_len`.
- **Render through `ScreenBuffer`**: draw only via the `ScreenBuffer_*` API of `include/duop_tui.h` (`ScreenBuffer_set_cell`, `_draw_text`, `_fill_rect`, `_draw_box`, `_draw_hline`, pen setters) so diff-rendering and `CELL_WIDE_TAIL` remain consistent.
- **TrueColor tokens only**: Load colors from `call theme_get` -> `[rax + Theme.<token>]`; never embed raw RGB constants unless adding a named `Theme` field for all themes (`src/tui/theme.c`, layout `include/duop_tui.h`).

## 3. OOP Widget / Dialog Contract & Mouse Zones

- New modal dialogs (`ProgressDialog`, `FuzzyDialog`, `ChmodDialog`, etc.) go into dedicated `src/ui/<dialog>.c` files (assembly dialogs that are not migrated yet: `<dialog>.s`) inheriting `Dialog_vtbl` (`DIALOG_VTBL` in `include/duop_ui.h`, layouts from `build/duop_classes.h`, vtable in `.rodata`). A UI module reaches the application only through the `App_*` service interface (`include/duop_app.h`).
- Register clickable controls in `HitZone` arrays with `[x1, x2)` exclusive-right column intervals calculated dynamically from `utf8_display_width` (so translated EN/UA labels remain clickable without clipping).
- Match layout-independent hotkeys against `Event.lat` (populated by `src/tui/kbd_layout.c` from `layouts/*.layout` data files — never hardcode Cyrillic letters in code).

## 4. Verification

- For a migrated widget, use `tests/harness/ui_render.h` (synthetic 29-colour theme + cell-by-cell dump), `tests/harness/ui_event.h` (scripted `Event`s), `tests/harness/ui_app_stub.h` (zeroed `App`, mutable English `i18n_get`, call recorder), and `c_harness.perf_gate` for hot-render widgets (pattern: `tests/test_c_status_bar.py`, `tests/test_c_ui_leaf1.py`).
- Add or extend a scenario in `tests/test_pty.py` testing BOTH English and Ukrainian modes (`--lang en` and `--lang ua` or `Alt+L` switch) plus mouse clicks (`\x1b[<btn;x;yM`) when applicable.
- Run `./.agents/skills/duop-pty-verify/scripts/verify_build.sh --smart` during development and `verify_build.sh` before release.
