# Duop v3.12.0

**Duop** (`duop`) is a dual-pane terminal file manager for Linux, one static binary without `libc`, `ncurses` or any shared library: `617 KiB` on `x86_64`, `705 KiB` on `aarch64`.

The `F3` viewer can wrap long lines, 15 faults are put right, and the manuals are up to date. **Please update from `v3.11.1` and older** in any case: there a Git repository from elsewhere could start a program when one of its folders was opened, which `v3.11.2` put right.

## What is new since `v3.11.3`

- **Wrapped lines in the `F3` viewer**: press `W`, and a line longer than the window goes on in the next row, broken between words. Only the beginning of a line has a number. It works together with the filter (`/`), the levels (`L`) and a followed file (`F`). The choice lasts until you leave Duop; to begin with wrapped lines every time, write `wrap_lines = on` in `~/.config/duop/duoprc`.
- **Bookmarks with long paths are kept.** A list longer than 16 KB lost its end with the next change; the list of `z` too.
- **Panes keep up:** a folder that is deleted and made again is watched again, and what changed while something was marked is shown when the last mark is gone.
- **The cursor stays on its file** when the order changes or hidden files come and go.
- **Bulk rename (`Alt+B`)** refuses a name longer than 255 bytes instead of cutting it with its extension.
- **Disk usage** has the right sizes in every tab, and leaving it brings back the order from before.
- **Small windows, emoji and long texts** work in `Ctrl+F`, `Alt+P`, `z` and the bookmarks. `Alt+A` shows setuid, setgid and sticky.
- **The manuals** list every setting, and say plainly that `F8` deletes for good and `Delete` moves to the trash.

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
