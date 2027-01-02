# Готові тексти анонсів для релізу Duop `v3.15.0`

Публікувати після виходу `v3.15.0` на GitHub і запуску `scripts/release_checksums.sh`: він вписує версію та суму в `packaging/aur/` і `Formula/`, а до того вони ставлять старішу. Решта робиться з ваших акаунтів.

---

## Порядок публікації

1. **Образ контейнера**: [Actions → «Publish the container image»](https://github.com/BlackKostia/duop/actions/workflows/oci-publish.yml) → Run workflow → версія `3.15.0`, позначити `latest`. Після першого запуску зробити пакунок публічним: Packages → duop → Package settings → Change visibility.
2. **AUR** (потрібні акаунт і SSH-ключ на [aur.archlinux.org](https://aur.archlinux.org); імені `duop` там ще немає). З кореня репозиторію:
   ```bash
   git clone ssh://aur@aur.archlinux.org/duop.git /tmp/aur-duop
   ```
   ```bash
   cp packaging/aur/PKGBUILD packaging/aur/.SRCINFO /tmp/aur-duop/
   ```
   ```bash
   git -C /tmp/aur-duop add PKGBUILD .SRCINFO && git -C /tmp/aur-duop commit -m "duop 3.15.0"
   ```
   ```bash
   git -C /tmp/aur-duop push origin HEAD:master
   ```
3. **Homebrew**: робити нічого не треба, окремий tap не потрібен, цей репозиторій сам працює як tap (перевірено з Homebrew 7.0).
4. **Show HN** (розділ 1), після нього Reddit (розділ 2) і українські спільноти (розділ 3). Краще в різні дні й тоді, коли є кілька годин на відповіді.

Для наступних випусків: оновити `VERSION` і нотатки, `git push origin main`, `git push origin vX.Y.Z` (не `--tags`: локально є десятки проміжних тегів, кожен запустив би випуск), далі `scripts/release_checksums.sh` і крок 2.

---

## 1. Hacker News (`Show HN`)

**Title:**
`Show HN: Duop – A 637 KiB zero-libc file manager that runs on any server via ssh`

**URL:**
`https://github.com/BlackKostia/duop`

**First Comment (авторський коментар відразу після публікації):**
> Hi HN! I built **Duop** (`duop`), a dual-pane terminal file manager for Linux (`x86_64` and `aarch64`) that ships as a single ~637 KiB static ELF binary with zero external dependencies — no `libc`, no `ncurses`, no dynamic linker.
>
> **Why build another TUI file manager?**
> Two reasons:
> 1. **Production servers, minimal containers, and rescue environments**: I wanted a single tiny binary I could `scp` or `docker cp` onto any Linux box (x86_64 or ARM64) without worrying about glibc/musl mismatches, terminfo databases, or external helper tools for image/hex/archive inspection. `duop ssh user@host` does the copying for you: the binary goes to `~/.cache/duop/` of the server through your own `ssh`, is checked by SHA-256 and starts there; `--clean` removes it afterwards.
> 2. **Extreme directory sizes**: on a test directory with 4.8 million files (`4,798,976` entries), `mc`, `yazi`, `lf`, `nnn` and `vifm` did not show a file within 60 seconds (at 100,000 files `yazi` and `lf` are close to Duop: 39 and 44 ms against 30). Duop renders its first interactive frame in **30 ms** using **3.2 MiB of memory at that moment** by streaming `getdents64` into a compact 32-byte `FileEntry` + contiguous `name_pool` arena, lazy `d_type` rendering, and rolling `io_uring` (`IORING_OP_STATX`) batch statting.
>
> **How it's built:**
> - **Architecture**: Duop started in pure x86-64 GNU Assembler and was migrated module-by-module (using differential tests against frozen assembly oracles) to **100% portable freestanding C23** (`-ffreestanding -nostdlib`, 350 `.c` files) over a thin compile-time **assembly PAL + SIMD layer** (32 `.s` files across `linux/x86_64` and `linux/aarch64`).
> - **Event loop**: single `ppoll` loop with an infinite idle timeout (0 CPU wake-ups when idle) + `inotify` live directory refresh + `DEC 2026` synchronized terminal output.
> - **Built-in tooling (no external binaries required)**: TrueColor themes, Command Palette (`Ctrl+K`), recursive fuzzy finder (`Alt+P`) and grep virtual panel (`Ctrl+F`), pixel-exact image preview (Kitty graphics `f=32`, Sixel, or Unicode quadrant blocks for PNG/JPEG/GIF/BMP/TGA/PNM/QOI decoders written from scratch), in-place Hex editor with Undo, ELF64 inspector, archive VFS that reads, unpacks, creates and edits (`.tar.*`, `.zip`; reads `.7z`, `.iso`, `.rpm`, `.deb`, encrypted zip and 7z), background `fork` copy/move with `FICLONE`/`copy_file_range`, and an embedded PTY terminal (``Ctrl+` ``).
> - **Servers**: `sftp://` panes are built in: the protocol is written from scratch, the connection is the system's `ssh` with your keys and config, and passwords never pass through Duop. Copying both ways, editing, folder sync with a list of steps shown first (`Alt+Y`), and broken transfers that go on where they ended. S3, WebDAV, SMB, FTP and clouds go through `rclone` in a separate package.
> - **Daily work**: a text editor (`F4`), a log viewer that filters lines by an expression and reads packed logs, undo for moves, copies and renames, jobs on different disks or servers at the same time, and a single operation repeated through `sudo` after "Permission denied".
> - **Keys**: every command can be bound, with built-in `mc` and `vim` profiles.
> - **Files from elsewhere**: pictures, archives and packed text are decoded in a process that can only read that one file (seccomp + Landlock); the binary is a static PIE with RELRO and stack guards.
> - **Testing**: 324 automated test suites (real PTY sessions, fault-injection campaigns on syscalls/allocations, SEU bit-flip tests, and `qemu-aarch64` CI).
>
> **Current limitations:**
> - Linux-only (`x86_64` & `aarch64`; a FreeBSD PAL is an idea for later).
> - `.rar` and writing encrypted archives are not supported; the `docker://` and `rclone://` panes are separate packages that need `python3`.
> - SFTP was tested against a real OpenSSH server on the same machine; SMB, FTP and cloud storages only against stand-ins. On loopback, where only the CPU is the limit, a download is about 10–15 % slower than with `sftp`.
>
> Happy to answer any questions about zero-`libc` C23, `io_uring`, terminal graphics, or the assembly-to-C23 differential migration!

---

## 2. Reddit (`r/linux`, `r/commandline`)

**Title:**
`Duop v3.15.0 – A 637 KiB zero-libc dual-pane TUI file manager for Linux (x86_64 & aarch64): SFTP panes, one-command start on a server, image preview, and 30 ms open time on 4.8M files`

**Body:**
> **Repository & Screenshots:** https://github.com/BlackKostia/duop
>
> **Duop** (`duop`) is an MIT-licensed dual-pane terminal file manager for Linux built with **zero external runtime dependencies** (no `libc`, no `ncurses` — a single static ELF64 binary of **637 KiB** on `x86_64` and **769 KiB** on `aarch64`).
>
> ### Highlights
> - **Drop-in static binary**: works anywhere on Linux (`scp` / `docker cp` into scratch/alpine/distroless containers or embedded ARM64 boards).
> - **On a server without installing it**: `duop ssh user@host` copies the binary there through your `ssh`, checks it by SHA-256 and starts it; `--clean` removes it afterwards.
> - **Servers in a pane**: built-in `sftp://` over the system's `ssh`: copy both ways, edit, sync folders (`Alt+Y`, every step shown first), continue broken transfers. S3, WebDAV, SMB, FTP and clouds through `rclone` (a separate package).
> - **Fast on huge directories**: opens a 100,000-file directory in **30 ms** and renders the first frame on a **4,798,976-file directory in 30 ms** (3.2 MiB of memory at that moment) via streaming `getdents64`, 32-byte `FileEntry` arenas, and rolling `io_uring` `STATX`.
> - **0 wake-ups when idle**: `ppoll` event loop + `inotify` automatic directory refresh.
> - **Batteries included (no external CLI dependencies needed)**:
>   - Built-in decoders for **PNG, JPEG, GIF, BMP, TGA, PNM, QOI** rendered via **Kitty graphics (`f=32`)**, **Sixel**, or 2×2 Unicode blocks.
>   - **Command Palette** (`Ctrl+K`), **Recursive Fuzzy Finder** (`Alt+P`), **Recursive Grep Virtual Panel** (`Ctrl+F`), Tabs (`Ctrl+T`), Bookmarks (`Ctrl+D`), Frecency (`z`).
>   - **In-place Hex Editor** (with Undo), **ELF64 Inspector**, syntax highlighting, **Archive VFS** (`.tar.*`, `.zip`, `.7z`, `.iso`, `.rpm`, `.deb`), **Disk Usage analyzer** (`Alt+D`), **Bulk Rename** (`Alt+B`), **Dir Diff** (`Alt+=`), a **text editor** (`F4`), a **log viewer** with filters and line wrapping, XDG Trash, `Ctrl+Z` for moves, copies and renames, several jobs at once, and an **Embedded PTY Terminal** (``Ctrl+` ``).
>   - **Your own keys**: every command can be bound; `mc` and `vim` profiles are built in (`keymap = vim`).
>   - **Data-driven i18n & keyboard layouts**: add a new interface language by dropping a `*.lang` file (English and Ukrainian included) or a non-Latin physical hotkey map via `*.layout` without recompiling.
>
> ### Try it
> ```bash
> curl -fsSL https://raw.githubusercontent.com/BlackKostia/duop/main/scripts/install.sh | bash
> ```
> Or build from source (`make release`); there are also a `PKGBUILD`, a `.deb` script, a Nix flake and a Homebrew tap (`brew tap blackkostia/duop https://github.com/BlackKostia/duop`).
>
> **Limits:** Linux only, `.rar` is not supported; SMB, FTP and cloud storages were tested only against stand-ins.
>
> Feedback, benchmarks on your hardware, and language pack PRs (`lang/*.lang`) are very welcome!

---

## 3. Українська спільнота (DOU / Telegram / Habr)

**Заголовок:**
`Duop v3.15.0 — двопанельний файловий менеджер для термінала Linux розміром 637 КіБ без libc (x86_64 та ARM64)`

**Текст:**
> Вітаю спільноту! Хочу поділитися власним open-source проєктом **Duop** (`duop`) — ультрашвидким двопанельним файловим менеджером для термінала Linux (`x86_64` та `aarch64`), який постачається як єдиний статичний ELF64-бінарник розміром **637 КіБ** без жодних зовнішніх залежностей (без `libc`, без `ncurses`, лише прямі системні виклики ядра).
>
> 🔗 **GitHub (MIT License, українська локалізація з коробки):** https://github.com/BlackKostia/duop
>
> ### Чим Duop відрізняється від `mc`, `yazi` та `lf`?
> 1. **Один статичний файл (`637 КіБ` на x86_64 / `769 КіБ` на ARM64)**: можна закинути через `scp` або `docker cp` на будь-який сервер, у мінімальний контейнер чи на одноплатник — нічого встановлювати не потрібно. `duop ssh user@host` зробить це сам: скопіює бінарник через ваш `ssh`, звірить SHA-256 і запустить; `--clean` прибере його після роботи.
> 2. **Швидкість на мільйонах файлів**: на тестовому каталозі з **4 798 976 файлів** перший інтерактивний кадр з'являється за **30 мс** при споживанні **3,2 МіБ ОЗП** на цей момент (у цьому ж тесті `mc`, `yazi`, `lf`, `nnn` та `vifm` не вкладаються у 60-секундний таймаут).
> 3. **Все всередині без сторонніх утиліт**:
>    - власні декодери зображень (**PNG, JPEG, GIF, BMP, TGA, PNM, QOI**) з виводом піксель-у-піксель через **Kitty graphics**, **Sixel** або Unicode-блоки;
>    - **Command Palette** (`Ctrl+K`), рекурсивний **Fuzzy Finder** (`Alt+P`), рекурсивний **Grep** у віртуальну панель (`Ctrl+F`), вкладки, закладки, frecency;
>    - вбудований **Hex-редактор** із Undo, інспектор **ELF64**, підсвітка синтаксису, архіви (`.tar.*`, `.zip`, `.7z`, `.iso`, `.rpm`, `.deb`), аналізатор диска (`Alt+D`), масове перейменування (`Alt+B`), порівняння тек (`Alt+=`), кошик XDG та вбудований **PTY-термінал** (``Ctrl+` ``);
>    - повна **українська та англійська локалізація** (`Alt+L`), а гарячі клавіші працюють навіть при увімкненій українській розкладці завдяки файлам `layouts/*.layout`.
> 4. **Сервери в панелі**: `sftp://` вбудовано й працює через системний `ssh` з вашими ключами: копіювання в обидва боки, редагування, синхронізація тек (`Alt+Y`, спершу список дій), продовження обірваних передач. S3, WebDAV, SMB, FTP і хмари — через `rclone` окремим пакетом.
> 5. **Щоденна робота**: текстовий редактор (`F4`), перегляд журналів із фільтром, скасування переміщень, копіювань і перейменувань (`Ctrl+Z`), кілька завдань одночасно на різних дисках чи серверах, повтор однієї операції через `sudo` після «Немає прав».
> 6. **Свої клавіші**: призначити можна кожну команду, профілі `mc` і `vim` вбудовано (`keymap = mc`).
> 7. **Архітектура та надійність**: 350 модулі на freestanding C23 поверх асемблерного PAL/SIMD шару (`x86_64` + `aarch64`), 324 автоматизованих тестових наборів (реальні PTY-сесії, fault-injection системних викликів, SEU bit-flip тести).
>
> **Чого ще немає:** лише Linux, `.rar` не підтримується; SMB, FTP і хмари перевірено лише на імітаціях.
>
> Буду радий фідбеку, зірочкам на GitHub та ідеям для наступних релізів!
