# Duop v3.11.0

**Duop** (`duop`) is a dual-pane terminal file manager for Linux, one static binary without `libc`, `ncurses` or any shared library: `593 KiB` on `x86_64`, `705 KiB` on `aarch64`.

A security release: pictures and archives are now read by processes without rights, so a crafted file that breaks such a reader gets almost nothing. If you come from a version older than [`v3.10.9`](https://github.com/BlackKostia/duop/releases/tag/v3.10.9), please update: that one prevents the loss of files, and this one includes it.

## What is new since `v3.10.10`

- **Pictures and compressed text are decoded without rights.** The `F9` preview, `F3` and Properties use a separate process that can read that one file and answer. It cannot open another file, change the disk, start a program, or reach the network or the terminal (seccomp, and Landlock from Linux 5.13).
- **Archives too:** entering, viewing, unpacking, testing and changing them, `duop x|t|l` and packages of extensions. The process that writes your files only copies bytes and checks what it is told.
- **A decoder that crashes costs one member** of the archive, and the rest is unpacked.
- **`Esc` stops the unpacking of a large compressed tar** while it is still being decompressed.
- **A hardened binary.** It is loaded at a random address (static PIE), its tables are read-only after the start (RELRO), and an overflown buffer on the stack ends the program instead of letting it go on.

## Before you update

Settings, languages, layouts and packages of `3.10` keep working. The binary is about 13 % larger on `x86_64` and 17 % on `aarch64`. A zip of very many small files unpacks about a third slower; other archives are about as fast as before.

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
