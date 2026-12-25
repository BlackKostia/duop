# Duop v3.10.0

**Duop** (`duop`) is a dual-pane terminal file manager for Linux, one static binary without `libc`, `ncurses` or any shared library: `518 KiB` on `x86_64`, `592 KiB` on `aarch64`.

## What is new since `v3.9.0`

**Every feature is now reachable without the mouse.** A few actions were click-only; they all have keys now (and are rebindable in `duoprc`):

- **Switch tabs**: `Ctrl+PgDn` / `Ctrl+PgUp` move to the next / previous tab of the active pane, wrapping around (`Ctrl+T` / `Ctrl+W` still open and close them). Commands: `tab_next`, `tab_prev`.
- **Sort**: `Ctrl+S` cycles the sort column (Name → Size → Modified → Permissions) and `Alt+R` reverses the order — the same as clicking a column header. Commands: `sort`, `sort_rev`.
- **Copy path**: `Ctrl+Y` copies the full path of the entry under the cursor to the clipboard (OSC 52). Command: `copy_path`.
- **Scroll the Preview pane**: `Alt+↑` / `Alt+↓`, which only the mouse wheel did before. Commands: `preview_up`, `preview_down`.
- **A full user manual as a PDF**, in English and Ukrainian (`docs/duop-manual-en.pdf`, `docs/duop-manual-uk.pdf`).

## Before you update

- Settings, languages, layouts and packages of `3.9` keep working.
- The new keys use combinations that were free before; a custom `keymap` or `bind` still wins over them.

## Known limits

Linux only. `.rar` is not supported, encrypted archives are read but not written. Real SMB and FTP servers, real cloud storages, the password prompt of a real `sudo` and editing on a real server were not tried: the tests use stand-ins there.

## Install

```bash
curl -fsSL https://raw.githubusercontent.com/BlackKostia/duop/main/scripts/install.sh | bash
```

Or download `duop-linux-x86_64.tar.gz` / `duop-linux-aarch64.tar.gz` below and check it:

```bash
sha256sum -c SHA256SUMS --ignore-missing
```

All changes: [`CHANGELOG.md`](https://github.com/BlackKostia/duop/blob/main/CHANGELOG.md). Documentation: [`README.md`](https://github.com/BlackKostia/duop/blob/main/README.md), [`docs/USER_GUIDE.md`](https://github.com/BlackKostia/duop/blob/main/docs/USER_GUIDE.md), [`docs/HOTKEYS.md`](https://github.com/BlackKostia/duop/blob/main/docs/HOTKEYS.md).
