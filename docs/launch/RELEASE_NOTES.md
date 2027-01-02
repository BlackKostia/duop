# Duop v3.11.4

**Duop** (`duop`) is a dual-pane terminal file manager for Linux, one static binary without `libc`, `ncurses` or any shared library: `613 KiB` on `x86_64`, `705 KiB` on `aarch64`.

A bug-fix release: fifteen faults found by a further analysis of `v3.11.3`, two of which lost something without a word. **Please update from `v3.11.1` and older** in any case: there a Git repository from elsewhere could start a program when one of its folders was opened, which `v3.11.2` put right.

## What is new since `v3.11.3`

- **Nothing is lost silently.** Bookmarks with long paths stay when another one is added, and `Alt+B` refuses a name that would be longer than 255 bytes instead of cutting its extension off.
- **Panes keep up** with a folder that was deleted and made again, with changes made before the first key, and with those that came while something was marked.
- **The cursor stays on its entry** when you change the order or show and hide hidden files.
- **Disk usage** has the right sizes in every tab, and leaving it brings your order back.
- **Windows:** `Alt+P` shows Chinese, Japanese and Korean names and emoji whole; bookmarks and `Alt+P` fit in a small terminal; long texts can be seen while they are typed; `Ctrl+F` takes emoji; `Alt+A` shows setuid, setgid and sticky.
- **The editor** makes one line end of a pasted CR LF.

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
