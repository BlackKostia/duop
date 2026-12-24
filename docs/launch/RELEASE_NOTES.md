# Duop v3.9.0

**Duop** (`duop`) is a dual-pane terminal file manager for Linux, one static binary without `libc`, `ncurses` or any shared library: `518 KiB` on `x86_64`, `592 KiB` on `aarch64`.

## What is new since `v3.1.0`

- **Servers in a pane**: `sftp://` is built in, over the system's `ssh` with its settings and keys. Copying, moving, deleting, renaming, rights and editing work there, with progress, the queue and questions about conflicts. Passwords never pass through Duop.
- **`duop ssh [user@]host`** starts Duop on a server where it is not installed: the binary is copied, checked by SHA-256 and started there.
- **Folder sync** (`Alt+Y`): the folders of both panes made alike, also with a server. Duop shows every step first and lets you change it. Broken transfers go on where they ended.
- **S3, WebDAV, SMB, FTP and clouds** through `rclone`, with the package `duop-vfs-rclone`. Provider packages can change files now; the one for Docker does.
- **Once as root**: what ends with "Permission denied" can be repeated through `sudo` or `doas`, this one operation only.
- **Logs in the viewer** (`F3`): only the lines that match an expression, levels in colour, packed files read as they are.
- **Undo** (`Ctrl+Z`) for moves, copies, renames and new folders, not only for the trash.
- **An editor** on `F4`, with undo, finding and replacing, and highlighting. `$EDITOR` still comes first when it is set.
- **Several jobs at once** when they need different disks or servers, three by default (`parallel_jobs` in `duoprc`).

## Before you update

- Settings, languages and packages of `3.1` keep working.
- `F4` opens the built-in editor when `$EDITOR` is not set; `editor = external` brings back `vi`.
- For one job after the other, as before, set `parallel_jobs = 1`.

## Known limits

Linux only. The help (`F1`) and the bottom bar show the default keys, not your own. `.rar` is not supported, encrypted archives are read but not written. The editor does not save as root and does not highlight comments over several lines. Real SMB and FTP servers, real cloud storages, the password prompt of a real `sudo` and editing on a real server were not tried: the tests use stand-ins there.

## Install

```bash
curl -fsSL https://raw.githubusercontent.com/BlackKostia/duop/main/scripts/install.sh | bash
```

Or download `duop-linux-x86_64.tar.gz` / `duop-linux-aarch64.tar.gz` below and check it:

```bash
sha256sum -c SHA256SUMS --ignore-missing
```

All changes: [`CHANGELOG.md`](https://github.com/BlackKostia/duop/blob/main/CHANGELOG.md). Documentation: [`README.md`](https://github.com/BlackKostia/duop/blob/main/README.md), [`docs/USER_GUIDE.md`](https://github.com/BlackKostia/duop/blob/main/docs/USER_GUIDE.md), [`docs/HOTKEYS.md`](https://github.com/BlackKostia/duop/blob/main/docs/HOTKEYS.md).
