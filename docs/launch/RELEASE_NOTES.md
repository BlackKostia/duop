# Duop v3.10.10

**Duop** (`duop`) is a dual-pane terminal file manager for Linux, one static binary without `libc`, `ncurses` or any shared library: `526 KiB` on `x86_64`, `604 KiB` on `aarch64`.

A release of ten fixes. If you come from a version older than [`v3.10.9`](https://github.com/BlackKostia/duop/releases/tag/v3.10.9), please update: that one prevents the loss of files, and this one includes it.

## What is new since `v3.10.9`

- **`F6` merges folders.** Moving a folder onto a folder of the same name on the same disk failed with "Directory not empty"; after "Overwrite" the two now become one. `Ctrl+Z` takes the merge back, except what was overwritten.
- **Links that are already there are asked about.** A copy stopped with "File exists" at a symbolic link in the target folder. Now you can overwrite, skip or rename, as with a file.
- **Nothing half done stays after a cancel.** A canceled `Ctrl+Z` or delete that has to copy to another disk removes its incomplete copy.
- **Changing a tar keeps the owners and groups** of its members; they became `0:0`.
- **A name without `/` means the folder of the pane** in `F5`, `F6` and for links, not the folder Duop was started in.
- **A bulk rename tells you what it skipped** because the new name is taken, and finishes chains such as 1 to 2, 2 to 3.
- **Two running Duops** no longer overwrite each other's bookmarks and frequent folders.
- **The hex editor takes the digit `E`.** `H` leaves the hex mode.
- **setuid and setgid** that are set together with a new owner stay set, and `verify_copy` no longer reports an error for a good copy in a folder without write permission.

## Before you update

Settings, languages, layouts and packages of `3.10` keep working.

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
