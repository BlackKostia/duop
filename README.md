# Duop (`duop`)

[![CI](https://github.com/BlackKostia/duop/actions/workflows/ci.yml/badge.svg)](https://github.com/BlackKostia/duop/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/BlackKostia/duop?label=release)](https://github.com/BlackKostia/duop/releases/latest)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![Static ELF](https://img.shields.io/badge/static_ELF-645_KiB_(x86__64)_%7C_769_KiB_(aarch64)-success)](#benchmarks)

**English** | [Українська](README.uk.md)

**A ~640 KiB zero-`libc` dual-pane terminal file manager for Linux (`x86_64` & `aarch64`).**
One static binary — no `libc`, no `ncurses`, no runtime dependencies. Opens a 4.8-million-file directory in **30 ms** (3.2 MiB of memory at the first frame) and packs fuzzy search, pixel-exact image preview, git badges, hex/ELF inspection, a text editor, an archive VFS that unpacks and packs, `sftp://` panes with folder sync, and an embedded PTY terminal out of the box.

![Duop in half a minute: preview, viewer, an archive as a folder, command palette, themes, languages](docs/media/demo.svg)

<details>
<summary><strong>Screenshots: Live Preview, Command Palette, Catppuccin Theme, Ukrainian UI</strong></summary>

#### Live Code Preview (`F9`)
![Duop live preview](docs/media/preview.svg)

#### Command Palette (`Ctrl+K`)
![Duop command palette](docs/media/palette.svg)

#### Catppuccin Theme (`Alt+T`) & Ukrainian Localization (`Alt+L`)
| Catppuccin Theme | Український інтерфейс (`--lang ua`) |
| --- | --- |
| ![Catppuccin](docs/media/theme.svg) | ![Ukrainian UI](docs/media/ukrainian.svg) |

*(All screenshots above are generated deterministically from a real PTY session via [`tools/screenshot_svg.py`](tools/screenshot_svg.py) and [`tools/demo_svg.py`](tools/demo_svg.py).)*
</details>

---

## Why Duop?

- **Undo that is safe**: `Ctrl+Z` takes back a move, a copy, a rename (`F2` and bulk), a new folder or file, or the trash; a copy goes to the trash and only while nobody changed it, and nothing is ever overwritten.
- **Drop-in anywhere (Containers, Servers, Rescue environments)**: single static ELF64 (`660,512` B / `645 KiB` on `x86_64`, `787,520` B / `769 KiB` on `aarch64`, NX-safe). Copy it with `scp` or `docker cp` into a minimal container or embedded board and it runs immediately.
- **Careful with other people's files**: pictures, compressed text and whole archives (listing, unpacking, testing, changing) are decoded in a process that may only read that one file (seccomp + Landlock); a Git repository from elsewhere cannot start a program when you open its folder; names with control or direction-turning characters are shown harmlessly. The binary is a static PIE with RELRO and stack guards.
- **On a server without installing anything**: `duop ssh user@host /var/log` copies this same binary into `~/.cache/duop/` of the server, checks it by SHA-256 and starts it there through your own `ssh` (keys, agent, `~/.ssh/config`, jump hosts). The next visit copies nothing; `--clean` removes it afterwards ([how it works](docs/MANUAL.en.md#duop-on-a-server-duop-ssh)).
- **Built for extreme directories**:
  - Compact 32-byte `FileEntry` + contiguous `name_pool` + 4-byte `order[]` index sorting (Introsort + LSD Radix Sort).
  - Lazy `d_type` open + rolling `io_uring` (`IORING_OP_STATX`) batch statting + `copy_file_range` / `FICLONE` fast-path copy.
  - Non-blocking background tasks (`fork` + `MAP_SHARED` atomic progress, Pause/Resume/Background, Conflict resolution); jobs on different disks or servers run at the same time (three by default, `parallel_jobs` in `duoprc`). They go on when you quit or the SSH connection breaks, and the next Duop shows them.
  - After "Permission denied" Duop asks and repeats exactly that operation as root through `sudo` or `doas`; the interface never runs as root.
  - Event-driven main loop (`ppoll` with infinite idle timeout — **0 wake-ups when idle**, `inotify` live refresh, debounced async preview, `DEC 2026` synchronized frames).
- **Rich TUI & Developer Tooling**:
  - TrueColor RGB diff-renderer, 3 built-in themes (`Tokyo Night`, `Catppuccin`, `Emerald`), live EN/UA localization (`--lang en|ua`, `Alt+L`), SGR-1006 mouse & drag-and-drop.
  - Command Palette (`Ctrl+K`), Recursive Fuzzy Finder (`Alt+P`), Recursive Name/Grep Virtual Panel (`Ctrl+F`), Bookmarks (`Ctrl+D`), Frecency (`z`), Tabs (`Ctrl+T`/`Ctrl+W`), History (`Alt+Left`/`Alt+Right`), Package Manager (`Alt+K`) & User Menu (`Alt+U`).
  - Archive VFS and packer (browse, unpack `Alt+F9`, test `Alt+Shift+F9`, pack `Alt+F5`, change in place: `.tar`, `.zip`, `.7z`, `.iso`, `.rpm`, `.deb`, `.gz`, `.xz`, `.bz2`, `.zst` and the `.tar.*` forms; encrypted zip and 7z are read), Git branch/status badges, Disk Usage analyzer (`Alt+D`), Bulk Rename (`Alt+B`), Dir Diff (`Alt+=`), Right-click Context Menu + `OSC 52` clipboard.
  - Syntax highlighting (22 languages and formats: C, C++, Rust, Go, Python, JS/TS, Java, SQL, YAML, TOML, HTML, CSS, shell, asm, diff, logs…), ELF64 inspector, logs (only the lines that match an expression, only warnings and errors, whole lines in the colour of their level; `.gz`, `.zst`, `.xz`, `.bz2` shown unpacked while they are being unpacked), following a growing file (`F` in the `F3` viewer, like `tail -F`), wrapping long lines (`W`), Text editor (`F4`: undo, find and replace, highlighting, atomic saving; or your `$EDITOR`), In-place Hex editor (`e`, `Ctrl+Z`, `Ctrl+S`), Pixel-exact image preview — Kitty graphics (`f=32`) or Sixel (auto-detected via DA1, cell size from `TIOCGWINSZ` / `CSI 16 t`), 2×2 quadrant blocks elsewhere, `DUOP_IMG_MODE=kitty|sixel|blocks|halfblock` to force (PNG incl. palette/16-bit/Adam7, baseline JPEG, GIF, BMP, TGA, PNM, QOI; `Alt+V` and the `F3` "Open as" dialog switch Image / Hex / Text), and Embedded PTY Terminal (``Ctrl+` ``).
- **Hybrid Zero-`libc` Architecture**: 100% portable freestanding C23 (`src/core/`, `src/tui/`, `src/fs/`, `src/ui/`, `src/app/`, 351 `.c` files) over a compile-time assembly PAL + SIMD layer (`src/os/`, 32 `.s` files across `linux/x86_64` and `linux/aarch64`), verified by **325 automated test suites**, fault-injection (`tools/faultlab/`), SEU bit-flip tests, and real PTY sessions ([HYBRID_PORTABILITY_PLAN.md](docs/HYBRID_PORTABILITY_PLAN.md)).

---

## Install

### One-line installer (prebuilt static binary + SHA-256 check, falls back to source build)

```bash
curl -fsSL https://raw.githubusercontent.com/BlackKostia/duop/main/scripts/install.sh | bash
```

### Prebuilt Static Binaries (`x86_64` & `aarch64`)

Download `duop-linux-x86_64.tar.gz` or `duop-linux-aarch64.tar.gz` (plus `SHA256SUMS`) from [**GitHub Releases**](https://github.com/BlackKostia/duop/releases/latest).

### Package Managers

| Platform | Command / Recipe |
| --- | --- |
| **Arch Linux (AUR)** | `makepkg -si` in [`packaging/aur/`](packaging/aur/PKGBUILD) |
| **Debian / Ubuntu (`.deb`)** | `./packaging/deb/build-deb.sh && sudo dpkg -i build/deb/duop_*.deb` |
| **Nix (Flakes)** | `nix run github:BlackKostia/duop` or `nix profile install github:BlackKostia/duop` |
| **Homebrew (Linux)** | `brew tap blackkostia/duop https://github.com/BlackKostia/duop`, then `brew install blackkostia/duop/duop` |
| **Docker / Podman image** (`FROM scratch`) | `docker build -f packaging/oci/Dockerfile -t duop . && docker run --rm -it -v "$PWD:/work" duop /work` |

### Build from Source

Requires Linux (`x86_64` or `aarch64`), `binutils`, `make`, `python3`, and `gcc >= 13` (on `x86_64`) or `clang` (on `aarch64`):

```bash
make release                        # Stripped static Linux x86-64 ELF64 (./duop)
make ARCH=aarch64 release           # Cross-compile static Linux AArch64 ELF64 (clang + aarch64-linux-gnu-binutils)
make ARCH=aarch64 AS=as LD=ld release  # Native build on an AArch64 host
make verify                         # Run modularity, lean-gate, ELF hardening, and 326 test suites
```

Optional shell integration: `dcd` starts Duop and leaves the shell in the last directory on exit:

```bash
source /usr/local/share/duop/duop-cd.sh
```

---

## Comparison & Benchmarks

### Duop vs. Popular Terminal File Managers

| Feature / Metric | **Duop** | `mc` 4.8.30 | `yazi` 26.9.1 | `lf` 31 | `nnn` 4.9 | `far2l` 2.9 |
| --- | --- | --- | --- | --- | --- | --- |
| **Binary (`x86_64`)** | **645 KiB**, static | 1.1 MiB + libs | 23 MiB, static | 3.5 MiB | 126 KiB + libs | not measured |
| **Runtime dependencies** | **none** | `glib2`, `slang` / `ncurses` | none; optional helpers for previews and archives | `libc` | `libc`, `ncurses`, `readline` | several, more for the GUI |
| **Layout** | Two panes, tabs, preview | Two panes | Miller columns, tabs | Miller columns | One pane, contexts | Two panes |
| **4,798,976 files, first frame** | **30 ms** | > 60 s | > 60 s | > 60 s | > 60 s | not measured |
| **100,000 files, first frame** | **30 ms** | 302 ms | 39 ms | 44 ms | 356 ms | not measured |
| **10 files, first frame** | **3 ms** | 15 ms | 44 ms | 49 ms | 5 ms | not measured |
| **Memory at the first frame, 100,000 files** | **3.2 MiB** | 49 MiB | 111 MiB | 11 MiB | 12 MiB | not measured |
| **Images without helper programs** | Kitty, Sixel, Unicode blocks | no | Kitty, iTerm2, Sixel | no | no | in the GUI, by plugin |
| **Hex editor, ELF inspector** | both, with undo | hex editor | no | no | no | hex editor |
| **Text editor of its own** | **yes**, or `$EDITOR` | **yes** | no (`$EDITOR`) | no (`$EDITOR`) | no (`$EDITOR`) | **yes** |
| **Archives** | browse, unpack, test, create, change in place; no helper programs | browse and change, by helper programs | by `7z` | by scripts | by helper programs | yes |
| **Copy checked by SHA-256** | **yes**, on request | no | no | no | no | not checked |
| **Files on a server (SFTP)** | **read and write** | **read and write** | **read and write** | mount it yourself | `sshfs` | **read and write**, also FTP, SMB, NFS, WebDAV, S3 |
| **Run on a server where it is not installed** | **one command**: `duop ssh host` | install it there | install it there | install it there | install it there | install it there |
| **Plugins** | programs in any language, user menu | user menu, scripts | **Lua, a large catalogue** | shell commands | shell scripts | binary plugins |
| **Systems** | Linux | **Linux, macOS, BSD** | **Linux, macOS, Windows, BSD** | **Linux, macOS, BSD, Windows** | **Linux, macOS, BSD** | **Linux, macOS, BSD** |

The times and the memory were measured on 2026-12-24 with [`scripts/bench_compare.py`](scripts/bench_compare.py): the median of five starts in a 120x40 terminal until the first file name is on the screen (one attempt of 60 s for the others at 4.8 million files, cached). The memory is the peak of a program that was closed right after its first frame, the same for all of them; Duop then reads the rest of the list in the background and keeps about 50 bytes a file (v3.10.8, one pane: 6.6 MiB with 100,000 files loaded, 25 MiB with 500,000). `mc`, `lf` and `nnn` are the packages of Linux Mint 22.3, `yazi` is its official build. Up to v3.0.0 this table gave `mc`, `yazi` and `lf` worse numbers for 100,000 files than they have, and called SFTP in `yazi` a plugin: both are corrected.

### Reproducible Benchmark Numbers

Measured on Linux Mint 22.3 (`Linux 7.0.0-43-generic x86_64`, Intel Core 5 120U, 31 GiB RAM). Reproduce locally with [`scripts/bench.sh`](scripts/bench.sh) and [`scripts/bench_compare.py`](scripts/bench_compare.py) (cold start: `v3.0.0`, on a machine under load; [`scripts/bench_ab.py`](scripts/bench_ab.py) compares two versions):

```bash
./scripts/bench.sh ./duop
```

| Benchmark | Result (`x86_64`) | Notes |
| --- | ---: | --- |
| Stripped static ELF size | **660,512 B (645 KiB)** | `aarch64`: **787,520 B (769 KiB)** |
| Cold process spawn (`hyperfine -N './duop --version'`) | **0.5 ms** | Baseline `/bin/true`: `0.7 ms`; Peak RSS: `264 KiB` |
| 100,000-file directory first frame (PTY) | **30 ms median** | [`scripts/bench_compare.py`](scripts/bench_compare.py) |
| 4,798,976-file directory first frame (PTY) | **30 ms median** | RSS at the first frame `3.2 MiB`, before the whole list is read; the earlier report (15.4 MiB was the measuring script, not Duop): ([`docs/BENCHMARK_20M_2026-11-17.md`](docs/BENCHMARK_20M_2026-11-17.md)) |
| Idle CPU wake-ups | **0 / sec** | Infinite `ppoll` timeout + `inotify` kernel events |

---

## Keybindings

| Key | Action | Key | Action |
| --- | --- | --- | --- |
| `Tab` / `Ctrl+U` | Switch active pane / swap the panes | `Space` | Mark / unmark entry |
| `F1`–`F10` | Help, Rename, View, Edit, Copy, Move, Mkdir, Delete for good (asks), Preview, Quit | `Alt+F` / `Alt+P` | Quick search: jump to a name by its beginning / Recursive Fuzzy Finder |
| `Ctrl+K` | Command Palette | `Ctrl+F` | Recursive Search / Grep |
| `Delete` | Move to the trash (`Ctrl+Z` brings it back) | `Ctrl+S` / `Alt+R` | Sort by the next column / reverse the order |
| `Ctrl+T` / `Ctrl+W` | New / Close Tab (`Ctrl+PgUp` / `Ctrl+PgDn` switch, `Alt+1`…`Alt+9` go to that tab) | `Ctrl+D` / `z` | Bookmarks / Frecency |
| `Alt+D` | Disk Usage mode (progress window + `Esc` cancel on long scans) | `Alt+B` | Bulk Rename |
| `Alt+=` / `Alt+Y` | Dir Diff (mark differing/missing) / synchronise both folders; two files side by side: `Ctrl+K` → Compare; `Alt+O`: which programs hold the file | ``Ctrl+` `` | Toggle Embedded PTY Terminal |
| `Alt+K` / `Alt+U` | Package Manager / User Menu | `Ctrl+P` | Toggle Live Preview (`F9`) |
| `Alt+T` / `Alt+L` | Cycle Theme / Next interface language | `Ctrl+Z` | Undo a move, copy, rename, trash… / Hex byte |
| `Alt+X` / `Alt+Z` | Drop Stack: add or remove files of any folder / show it (`F5` `F6` `F8` act on all of them) | `Alt+Shift+X` | Empty the Drop Stack |
| `Alt+F5` / `Alt+F9` | Pack marked files / Unpack an archive | `Alt+Shift+F9` | Test an archive (`F5` inside one unpacks) |

**Your own keys**: `keymap = mc` or `keymap = vim` and `bind <key> <command>` in `~/.config/duop/duoprc` reach every command ([names](docs/HOTKEYS.md)); `duop --check-config` says what is wrong there. Theme, colours, sorting, what opens a file and your own menu are set in the same file: [all settings](docs/MANUAL.en.md#12-settings-duoprc).

Full manual: [`docs/MANUAL.en.md`](docs/MANUAL.en.md) ([PDF](docs/duop-manual-en.pdf)). In Ukrainian: [`docs/USER_GUIDE.md`](docs/USER_GUIDE.md) ([PDF](docs/duop-manual-uk.pdf)) and [`docs/HOTKEYS.md`](docs/HOTKEYS.md).

### Interface Languages (`*.lang`)

English is built in; every other interface language is a `*.lang` pack loaded at startup, so a new language is a new file — no rebuild. Ukrainian ships as [`lang/uk.lang`](lang/uk.lang); copy it as a template:

```text
# ~/.config/duop/lang/de.lang
code = DE
name = Deutsch
hdr_btn_help = " Hilfe "
f_labels.1   = Hilfe
cli_usage    = Aufruf: duop [--lang ID] [LINKS [RECHTS]]\n
```

Keys are the `LangStrings` fields ([`include/types.inc`](include/types.inc)); a missing key falls back to English. `"..."` keeps outer spaces, `\n` `\t` `\"` `\\` are escapes and `{version}` expands to the Duop version. The language is chosen by `--lang <id|code>`, `lang = <id>` in `duoprc`, or `LC_ALL` / `LC_MESSAGES` / `LANG` (`de_DE.UTF-8` → `de`); `Alt+L` cycles all installed languages.

### Keyboard Layouts (`*.layout`)

Hotkeys follow the physical key, so `Alt+T`, `Alt+L`, `j`/`k` or dialog letters work without switching away from a non-Latin layout. The mapping is plain data in `*.layout` files loaded at startup (Ukrainian ships as [`layouts/uk.layout`](layouts/uk.layout)):

```text
# ~/.config/duop/layouts/el.layout
name  = Ελληνικά
keys  = qwertyuiopasdfghjklzxcvbnm
chars = ;ςερτυθιοπασδφγηξκλζχψωβνμ
```

---

## Known Limitations & Roadmap

- **Linux-only for now** (`x86_64` and `aarch64` directly invoke Linux kernel syscalls via the PAL; a FreeBSD PAL backend is an idea for later).
- **Archives**: browse, view, **unpack** (`F5` in the archive pane, `Alt+F9`), **test** (`Alt+Shift+F9`) and **create** (`Alt+F5`) archives. Reading: `.tar`, `.zip` / ZIP64 (also zip-based files), `.ar` / `.a` / `.deb`, `.cpio` (also compressed) / `.rpm`, `.iso` (Rock Ridge / Joliet), `.7z` (LZMA / LZMA2 / Deflate / BZip2 + BCJ / Delta), `.gz`, `.xz`, `.bz2`, `.zst` and the `.tar.*` forms, by contents rather than by name, of any size (streamed, checksum-verified, symlink-proof, crash-safe). Writing: `.tar.zst` (the default; our own Zstandard compressor), `.tar`, `.tar.gz`, `.zip` (atomic, never overwrites), with a compression level, `tar --exclude`-style patterns to leave out and hard links kept in a tar. The same from a shell or a `FROM scratch` image, without the UI: `duop l|t|x|a ARCHIVE ...` (list, test, unpack - never replacing a file - and pack; Ctrl+C leaves nothing half-done; exit status 0 / 1 / 2 / 64 / 130), also in the `make headless` build. An archive inside an archive (a `.tar.gz` in a `.zip`, `data.tar.xz` of a `.deb`) opens the same way, two levels deep. Changing an archive in place: `F8` deletes, `F6` renames, `F5` from a real folder adds (.tar / .tar.gz / .tar.zst / .zip, rewritten and swapped in atomically). Not yet: `.rar`, zip append in place, writing encrypted archives (encrypted zip and 7z are read, encrypted names too); see [docs/ARCHIVE_ROADMAP_2026-11-24.md](docs/ARCHIVE_ROADMAP_2026-11-24.md).
- **Servers**: `sftp://` is built in, reads and writes, and needs only the `ssh` program, which asks for a password or a host key itself. A server has no trash: `Delete` asks and removes for good. A copy goes on where the connection ended. `Alt+Y` makes the folders of both panes alike, here or on a server: first a list of what would be done, with a direction for each row. `docker://`, `rclone://` (S3, WebDAV, SMB, FTP and the clouds, through [rclone](https://rclone.org)) and `search://` come from packages (`duop-vfs-*.tar.gz` of a release, `duop pkg install FILE`); files are copied out of all of them; `rclone://` also writes, and `docker://` does in a running container that has a shell.

See [`CHANGELOG.md`](CHANGELOG.md), [`ROADMAP.md`](ROADMAP.md), [`docs/PRODUCT_STRATEGY_2026-11-20.md`](docs/PRODUCT_STRATEGY_2026-11-20.md), and [`docs/DEVELOPMENT_PLAN_2026-11-17.md`](docs/DEVELOPMENT_PLAN_2026-11-17.md). Contributions are welcome — read [`CONTRIBUTING.md`](CONTRIBUTING.md).

## Developers & License

- **Author**: Kostiantyn Nedbailo (Недбайло Костянтин Геннадійович) — `<ChessPlayerSedoy@gmail.com>`
- **Developer**: [zaza42](https://github.com/zaza42) — testing and debugging
- **License**: [MIT License](LICENSE)
