# Duop v3.11.2

**Duop** (`duop`) is a dual-pane terminal file manager for Linux, one static binary without `libc`, `ncurses` or any shared library: `613 KiB` on `x86_64`, `705 KiB` on `aarch64`.

A security and bug-fix release. **Please update:** up to `v3.11.1` a Git repository from elsewhere, unpacked, copied or cloned, could start a program when one of its folders was opened. Update as well if you move files while the other pane shows an archive, or work with search results: up to `v3.11.1` a move could replace the whole archive, and after a deletion the results turned into the plain folder, so a second `Delete` took something else.

## What is new since `v3.11.1`

- **Security.** Git gets only a repository that Duop has checked, and never fetches. Links from an archive cannot lead out of its folder through each other. Names from archives and folders cannot command the terminal or hide their extension.
- **The terminal panel** follows the size of the window and erases lines properly. The installer says when it failed.
- **Archives are safe from `F6`.** With an archive in the other pane the move is refused; `F5` still packs into it.
- **Search results stay** after deleting, renaming and refreshing, and `F2` and `Alt+B` rename files in their own folders.
- **The byte editor** shows its cursor, moves with the arrow keys and pages, and says when a file from an archive or a server is only a copy.
- **The viewer** shows the end of long lines with `←` and `→`, and reads files of `/proc` and `/sys`.
- **Cyrillic names** are sorted in the order of the alphabet, and long ones can be typed with the cursor in the right place.
- **Folders:** `duop .` works like any other path, `Ctrl+G` and `~` are in the history, `F7` and `Ctrl+N` take whole paths, and git marks are right in subfolders.
- **Disk usage** keeps its sizes when files change and measures again with `Ctrl+R`.
- **The package list** scrolls and asks before it removes a package. An `$EDITOR` with options works.

## Before you update

Settings, languages, layouts and packages of `3.11` keep working. To leave search results press `Backspace`; `Ctrl+R` now looks at the results again.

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
