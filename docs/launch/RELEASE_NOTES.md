# Duop v3.11.3

**Duop** (`duop`) is a dual-pane terminal file manager for Linux, one static binary without `libc`, `ncurses` or any shared library: `613 KiB` on `x86_64`, `705 KiB` on `aarch64`.

A bug-fix release: seven faults found by a further analysis of `v3.11.2`, two of them crashes. **Please update from `v3.11.1` and older** in any case: there a Git repository from elsewhere could start a program when one of its folders was opened, which `v3.11.2` put right.

## What is new since `v3.11.2`

- **No more crashes** from `F3` and `/` in a very narrow window, and from `Alt+Y` when a symbolic link cannot be made in the other folder: it is counted as failed, and the rest is copied.
- **The terminal panel** breaks Cyrillic lines at the edge of the window, not in the middle, and `Backspace` takes a whole letter. Wide characters have their two columns.
- **Git marks** stay beside a subfolder with many changes, and one slow repository no longer turns them off everywhere.
- **Disk usage** keeps the order you chose with `Ctrl+S` when a file changes.
- **`duop l` and `duop x`** print `?` for signs that turn a name around, so `photo_<sign>gpj.exe` does not look like a picture.

## Before you update

Nothing to do: settings, languages, layouts and packages of `3.11` keep working.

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
