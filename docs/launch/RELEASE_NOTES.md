# Duop v3.11.1

**Duop** (`duop`) is a dual-pane terminal file manager for Linux, one static binary without `libc`, `ncurses` or any shared library: `601 KiB` on `x86_64`, `705 KiB` on `aarch64`.

A bug-fix release. **Please update if you use the terminal panel (``Ctrl+` ``):** up to `v3.11.0` Duop could type its `cd` and an Enter into a command you had only half typed, and a half-typed `rm -r` then ran with the folder you had entered.

## What is new since `v3.11.0`

- **The terminal panel** follows the pane only when the shell waits at an empty prompt. A half-typed command and a running program get nothing typed. After `exit`, `Enter` starts a new shell.
- **`Delete` takes everything you marked,** not only the entry under the cursor, and one `Ctrl+Z` brings it all back.
- **The search (`Ctrl+F`) reads whole files** and goes 256 folders deep. It says how many matches there are and whether any were left out, and `Esc` stops it. What it found in subfolders can be copied, moved, trashed and packed.
- **Comparing folders (`Alt+=`) looks at every row,** also those that were never on the screen. `Alt+P` lists up to 131,072 entries instead of 1,024.
- **Cyrillic and accented letters** can be typed in the palette, `Alt+P` and the bulk rename, and are found in upper and lower case alike.
- **Tabs and bookmarks** of servers and archives open again, and `Backspace` goes up on a server.

## Before you update

Settings, languages, layouts and packages of `3.11` keep working. `Ctrl+F` and `Alt+P` now say that they do not work inside archives and on servers; before, they left an empty pane there.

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
