# Duop v3.0.0

**Duop** (`duop`) is a dual-pane terminal file manager for Linux, one static binary without `libc`, `ncurses` or any shared library: `381 KiB` on `x86_64`, `437 KiB` on `aarch64`.

## What is new since `v2.11.0`

- **Archives**
  - Read `.7z`, `.iso`, `.rpm`, `.cpio`, `.deb`, `.ar`, `.lzma`, and encrypted zip and 7z.
  - Delete, rename and add inside `.tar`, `.tar.gz`, `.tar.zst` and `.zip`. A crash leaves the old or the new archive, never a mixture.
  - Pack to `.tar.zst` with Duop's own compressor. Archives inside archives open as folders.
  - Work without the interface: `duop l | t | x | a ARCHIVE`.
  - Large compressed archives open faster and reopen at once.
- **Copying**: a queue of tasks, optional SHA-256 verification of every copied file, a journal of operations. Copies keep modes, times, attributes, ACLs, hard links and holes.
- **Every day**: the Drop Stack collects files of any folders (`Alt+X`, `Alt+Z`), the viewer follows a growing log (`F` in `F3`), two files are compared side by side, and `Alt+O` shows which programs hold a file.
- **Packages**: the registry is verified by an Ed25519 signature. Read-only panes for `sftp://`, `docker://` and `search://` are separate packages in this release: `duop pkg install duop-vfs-sftp-1.0.0.tar.gz`.
- **Starting**: about twice as fast as `v2.11.0`; a start that fails says why and restores the terminal.
- **Containers**: `packaging/oci/Dockerfile` builds an image `FROM scratch`.

## Before you update

- Settings, languages and packages of `2.x` keep working.
- `duop pkg update` now refuses an unsigned registry. This release has no built-in registry key yet: use `--allow-unsigned-registry`, or give a key in `DUOP_PKG_REGISTRY_KEY`.
- `Alt+F5` proposes `.tar.zst` instead of `.tar.gz`.

## Known limits

Linux only. `.rar` is not supported, encrypted archives are read but not written, and nothing can be copied out of the `sftp://` and `docker://` panes with `F5` yet. Those two were tested against stand-ins, not against real servers.

## Install

```bash
curl -fsSL https://raw.githubusercontent.com/BlackKostia/duop/main/scripts/install.sh | bash
```

Or download `duop-linux-x86_64.tar.gz` / `duop-linux-aarch64.tar.gz` below and check it:

```bash
sha256sum -c SHA256SUMS --ignore-missing
```

All changes: [`CHANGELOG.md`](https://github.com/BlackKostia/duop/blob/main/CHANGELOG.md). Documentation: [`README.md`](https://github.com/BlackKostia/duop/blob/main/README.md), [`docs/USER_GUIDE.md`](https://github.com/BlackKostia/duop/blob/main/docs/USER_GUIDE.md), [`docs/HOTKEYS.md`](https://github.com/BlackKostia/duop/blob/main/docs/HOTKEYS.md).
