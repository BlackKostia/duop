# Duop v3.12.0

**Duop** (`duop`) is a dual-pane terminal file manager for Linux, one static binary without `libc`, `ncurses` or any shared library: `617 KiB` on `x86_64`, `705 KiB` on `aarch64`.

The `F3` viewer can wrap long lines. **Please update from `v3.11.1` and older** in any case: there a Git repository from elsewhere could start a program when one of its folders was opened, which `v3.11.2` put right.

## What is new since `v3.11.4`

- **Wrapped lines in the `F3` viewer**: press `W`, and a line longer than the window goes on in the next row, broken between words. Only the beginning of a line has a number. It works together with the filter (`/`), the levels (`L`) and a followed file (`F`).
- The choice lasts until you leave Duop. To begin with wrapped lines every time, write `wrap_lines = on` in `~/.config/duop/duoprc`.

## Before you update

Nothing to do: settings, languages, layouts and packages of `3.11` keep working. `Ctrl+S` no longer moves the cursor to the top of the list: press `Home` for that.

## Known limits

Linux only. `.rar` is not supported, encrypted archives are read but not written. Real SMB and FTP servers, real cloud storages, the password prompt of a real `sudo` and editing on a real server were not tried: the tests use stand-ins there. Preview programs that you install yourself run with your rights. On a kernel without seccomp and Landlock the decoder is a separate process, but not a locked one.

## Install

```bash
curl -fsSL https://raw.githubusercontent.com/BlackKostia/duop/main/scripts/install.sh | bash
```

Or download `duop-linux-x86_64.tar.gz` / `duop-linux-aarch64.tar.gz` below and check it:

```bash
sha256sum -c SHA256SUMS --ignore-missing
```

All changes: [`CHANGELOG.md`](https://github.com/BlackKostia/duop/blob/main/CHANGELOG.md). Documentation: [`README.md`](https://github.com/BlackKostia/duop/blob/main/README.md), [`docs/USER_GUIDE.md`](https://github.com/BlackKostia/duop/blob/main/docs/USER_GUIDE.md), [`docs/HOTKEYS.md`](https://github.com/BlackKostia/duop/blob/main/docs/HOTKEYS.md).
