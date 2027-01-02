# Duop v3.13.0

**Duop** (`duop`) is a dual-pane terminal file manager for Linux, one static binary without `libc`, `ncurses` or any shared library: `617 KiB` on `x86_64`, `705 KiB` on `aarch64`.

`Alt+1` to `Alt+9` go to a tab, all keys work in `rxvt-unicode`, and hidden files can be hidden on servers and in archives. Thanks to the user who wrote about all three. **Please update from `v3.11.1` and older** in any case: there a Git repository from elsewhere could start a program when one of its folders was opened, which `v3.11.2` put right.

## What is new since `v3.12.0`

- **`Alt+1` to `Alt+9`** open the first, second, third tab and so on, as in a browser. The commands for `bind` are `tab_1` to `tab_9`.
- **`rxvt-unicode`**: `Ctrl+PgUp` and `Ctrl+PgDn` change the tab, `Shift` with the arrows, `Home` and `End` selects text in the editor, and `Ctrl`, `Alt` and the function keys work together.
- **`st`, the Linux console and `xterm`** with its own settings: `Delete`, `Insert`, `F1`-`F5` and `Alt` with a letter work there.
- **Hidden files** are hidden on servers and in archives too; `.` shows and hides them everywhere.
- **In an archive** `Delete` asks and deletes, as `F8` does, and a command that does not work in an archive or on a server says so.
- **`Alt+F5`** puts the cursor in the right place in a Cyrillic name.
- **The help** no longer names `Ctrl+H` for hidden files: most terminals send `Backspace` for it. The key is `.`.
- **A longer manual**, in English and Ukrainian: a quick start, 14 worked examples with pictures, the reference in tables, and answers to common troubles. It also says that jobs end together with Duop, and how to keep a long copy running with `tmux`.

## Before you update

`Alt` with a digit opened `F1`-`F10` before. Now `Alt+1` to `Alt+9` go to a tab and `Alt+0` does nothing; for a function key press `Esc`, then the digit, with up to three seconds between them. Panes on servers and in archives follow `show_hidden` now, so a file that begins with a dot may be out of sight: press `.`. Everything else keeps working.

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
