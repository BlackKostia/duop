# Duop v3.1.0

**Duop** (`duop`) is a dual-pane terminal file manager for Linux, one static binary without `libc`, `ncurses` or any shared library: `393 KiB` on `x86_64`, `450 KiB` on `aarch64`.

## What is new since `v3.0.0`

- **Your own keys**: `bind` in `duoprc` reaches all commands, not 19 of them. Keys can be swapped or switched off (`none`). `keymap = mc` and `keymap = vim` are built in, and your own profiles go to `~/.config/duop/keymaps/`.
- **Mistakes in the settings are shown**: `duop --check-config` lists them with line and reason, and the first one is on the status line after the start.
- **Highlighting in the viewer** (`F3`) for 22 languages and formats. New are Go, Rust, JavaScript and TypeScript, Java, Kotlin, C++, YAML, TOML, INI, SQL, HTML, CSS, Dockerfile, Lua, diffs and logs.
- **Building from source**: Duop builds with gcc 15 and 16 again. `v3.0.0` stopped with an error there, on Arch and with Nix for example. The published binaries were not affected.
- **Corrected comparison**: the numbers for other file managers in the README were partly wrong, in our favour. All but the `far2l` column are measured again; `yazi` and `lf` are close to Duop at 100,000 files.

## Before you update

- Settings, languages and packages of `3.0` keep working.
- Lines of `duoprc` that were skipped in silence before may take effect or be reported now: run `duop --check-config` once.

## Known limits

Linux only. The help (`F1`) and the bottom bar show the default keys, not your own. `.rar` is not supported, encrypted archives are read but not written, and nothing can be copied out of the `sftp://` and `docker://` panes with `F5` yet. Those two were tested against stand-ins, not against real servers.

## Install

```bash
curl -fsSL https://raw.githubusercontent.com/BlackKostia/duop/main/scripts/install.sh | bash
```

Or download `duop-linux-x86_64.tar.gz` / `duop-linux-aarch64.tar.gz` below and check it:

```bash
sha256sum -c SHA256SUMS --ignore-missing
```

All changes: [`CHANGELOG.md`](https://github.com/BlackKostia/duop/blob/main/CHANGELOG.md). Documentation: [`README.md`](https://github.com/BlackKostia/duop/blob/main/README.md), [`docs/USER_GUIDE.md`](https://github.com/BlackKostia/duop/blob/main/docs/USER_GUIDE.md), [`docs/HOTKEYS.md`](https://github.com/BlackKostia/duop/blob/main/docs/HOTKEYS.md).
