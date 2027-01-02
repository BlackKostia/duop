# Duop v3.14.0

**Duop** (`duop`) is a dual-pane terminal file manager for Linux, one static binary without `libc`, `ncurses` or any shared library: `637 KiB` on `x86_64`, `769 KiB` on `aarch64`.

Copies and other jobs go on after you quit Duop, close the terminal or lose the SSH connection, and the next Duop picks them up. **Please update from `v3.11.1` and older** in any case: there a Git repository from elsewhere could start a program when one of its folders was opened, which `v3.11.2` put right.

## What is new since `v3.13.0`

- **`F10` while something runs** offers three choices: stay in Duop (chosen first), quit and let the jobs go on in the background, or cancel them and quit. The jobs that wait in the queue go on too.
- **A closed terminal or a broken SSH connection** no longer stops the jobs.
- **The next Duop finds them.** `Alt+J` shows the progress, pauses and cancels. What ended meanwhile is told once, with the reason of a failure.
- **Questions wait for you.** A file that exists is not overwritten by itself: the job waits, and the next Duop asks. The same goes for the password of a server, also after its connection broke, for root rights and for the password of an archive.
- **Two small faults are gone**: a paused job could stay as a stopped process when Duop was killed, and a hidden `.duop-ovw.*` file when the terminal closed.
- **The manual**, in English and Ukrainian, describes all this with an example.

## Before you update

`Enter` in the window at `F10` stays in Duop now; it cancelled the job before. To let the jobs stop together with the terminal, as before, add `keep_jobs = off` to `duoprc`.

Some servers end every program of a user at the logout (`KillUserProcesses=yes` of systemd), and the jobs of Duop with them; the window at `F10` warns about it, and the [manual](https://github.com/BlackKostia/duop/blob/main/docs/MANUAL.en.md#background-jobs) says what to do. A job with a password `sftp://` server whose connection breaks while Duop is closed waits until you start Duop and type the password again. The queue is not saved to the disk: a restart of the computer ends the jobs.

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
