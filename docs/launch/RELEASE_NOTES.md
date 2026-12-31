# Duop v3.10.9

**Duop** (`duop`) is a dual-pane terminal file manager for Linux, one static binary without `libc`, `ncurses` or any shared library: `518 KiB` on `x86_64`, `596 KiB` on `aarch64`.

A release of fixes. **Please update if you use `Ctrl+Z` to undo moves or renames.**

## What is new since `v3.10.5`

- **`Ctrl+Z` no longer moves somebody else's file.** After a move, another program could delete the moved file and create a different one with the same name. File systems such as ext4 can give the new file the inode number of the old one, and undo then took it for the moved file. Duop now compares the time of creation too: such a file stays where it is, and the status line says "Changed since then". Undoing a new file or folder is guarded in the same way.
- **`Ctrl+Z` after a rename (`F2`) checks the file too.** If another file has taken the new name since, Duop says "Replaced since then" and leaves it. `Ctrl+Z` once more gives it the old name all the same, because many editors save into a new file and so replace it as well.
- **A move is safer when memory fails.** One flipped bit could make a move within a file system give the file a garbage name and still report success. It now ends in an error instead.
- **`Ctrl+G` really leaves an open archive.** Before, `Ctrl+R` afterwards brought the archive back instead of reading the folder.
- **No files left behind in `/tmp`.** Viewing a file inside an archive with `F3` removes the unpacked copy when the viewer closes, and Duop removes its private folder in `/tmp` on a clean exit.

## Also new since `v3.10.0`

The pages of `v3.10.2`, `v3.10.3` and `v3.10.5` showed the notes of `v3.10.0`, so here is what those versions brought:

- **Function keys in terminals that keep them** (GNOME Console and others): `Esc` and then a digit is the function key, `Esc 1` to `Esc 9` for `F1` to `F9` and `Esc 0` for `F10`.
- **Copying and deleting report an error** instead of success when a flipped bit in memory damages the path.
- **The Zstandard decoder refuses** two kinds of malformed data that it let through before.
- **The Docker browser keeps file names** exactly as they are in the container, also when they are not valid UTF-8.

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
