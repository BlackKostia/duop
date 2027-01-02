# Duop v3.16.1

**Duop** (`duop`) is a dual-pane terminal file manager for Linux, one static binary without `libc`, `ncurses` or any shared library: `645 KiB` on `x86_64`, `769 KiB` on `aarch64`.

`Alt+F` jumps to a name by its first letters, and the fuzzy finder (`Alt+P`) opens at once. The mouse can be switched off, and the permissions window (`Alt+A`) can set setuid, setgid and sticky. **Please update from `v3.11.1` and older** in any case: there a Git repository from elsewhere could start a program when one of its folders was opened, which `v3.11.2` put right.

## What is new since `v3.14.0`

- **`Alt+F` jumps to a name by its beginning**: type the first letters and the cursor goes to that file, in this folder only, with all files still on the screen. `Enter`, `F3`, `F4` or `F5` then act on it at once. `Alt+F` or `↓` goes to the next such name. `bind Alt+S quick_search` in `duoprc` gives it the key of Midnight Commander, which makes a symlink otherwise.
- **`Alt+P` opens at once**, in a large home folder or on a slow disk too. You type while it still reads, and the names come in by themselves. It also no longer stops after two seconds, so files deep down are found.
- **`mouse = off`** in `duoprc` leaves the mouse to the terminal: you select text without `Shift`, and a click does nothing.
- **Nothing needs the mouse any more.** `Alt+M` opens the menu of the right click. `Alt+W` moves the keys between the terminal panel and the panes while both are on show.
- **`Ctrl+U` swaps the panes**, as in Midnight Commander and FAR, with their tabs and marks. In the `vim` profile the key stays a page up; the palette (`Ctrl+K`) has the swap there.
- **`Shift+Tab` chooses the button before** in every window. It did nothing in the confirmations, so that `Shift+Tab` and `Enter` after `F8` deleted the file instead of choosing "No".
- **setuid, setgid and sticky** have a row of their own in `Alt+A`. Switch them with `u`, `g` and `t`, with the arrows and `Space`, or with the mouse.
- **The owner and the group** are on `o` now, and a cursor shows where you type.
- **setgid that Linux refuses without a word**, because the group of the file is not one of yours, is reported, or done with root rights if you agree.
- **The manual**, in English and Ukrainian, names the new keys.
- **[zaza42](https://github.com/zaza42)** is named among the developers, for testing and debugging.

## Fixed since `v3.14.0`

- **A tab keeps its filter** when you go to another tab and back.
- **Rows stay straight** when a name has damaged or unusual characters. Combining marks are not drawn, which changes the look of Thai, Hindi and vocalized Arabic names.
- **`F8` and other windows that find no memory** say so, instead of leaving the next key to the panel.

## Before you update

`u` and `g` in `Alt+A` led to the owner and the group before; the key for that is `o`.

If you come from a version before `v3.14.0`: copies and other jobs go on after you quit Duop, close the terminal or lose the SSH connection, and `Enter` in the window at `F10` stays in Duop. The [manual](https://github.com/BlackKostia/duop/blob/main/docs/MANUAL.en.md#background-jobs) has the details.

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
