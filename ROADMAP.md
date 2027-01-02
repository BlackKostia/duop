# План розвитку Duop (`ROADMAP`)

Цей документ описує покрокову архітектурну дорожню карту розвитку **Duop (`duop`)** — двопанельного TUI-менеджера на гібридній архітектурі без `libc`: **асемблерний PAL + SIMD** (`src/os/`, Linux `x86_64` і `aarch64`) під **100 % портативним freestanding C23** (`src/core|tui|fs|ui|app/*.c`, прямі системні виклики Linux, нуль `libc`).

**Головна стратегічна перевага проєкту**, яку необхідно зберігати й підсилювати на кожному етапі: **миттєвий старт (~1 мс), мізерне споживання RAM, один переносимий статичний ELF без жодних залежностей** (працює будь-де: rescue-диски, мінімальні контейнери, embedded, SSH-сервери без встановлених пакетів).

---

## Поточна база (`v1.0` — `v3.12.0` — реалізовано; зміни за версіями: [CHANGELOG.md](CHANGELOG.md))

- **Кодова база**: `v1.0` починалася з `13 356` рядків і ~50 КБ (`text=45445, data=0, bss=680`); актуальний `v3.12.0` (344 C23-модулі + 32 асемблерні PAL-модулі, **0 не-PAL `.s` файлів**) із декодерами зображень (JPEG/PNG/GIF/BMP/PNM/TGA/QOI), Kitty/Sixel, Package Manager, `io_uring` повним архівним шаром (перегляд, розпакування, перевірка, створення, зміна на місці), текстовим редактором, `sftp://`, `duop ssh`, синхронізацією тек і скасуванням дій — stripped static PIE **631 840 Б (617 КіБ) на `x86_64`** та **721 976 Б (705 КіБ) на `aarch64`** (повний static ELF64 без `libc`).
- **ООП-рантайм** ([duop_oop.h](include/duop_oop.h), [duop_ui.h](include/duop_ui.h), [oop_rt.c](src/core/oop_rt.c), [classes.inc](include/classes.inc)): `Object`, `ScreenBuffer`, `DirModel`, `App`, `Widget` → `HeaderBar`, `FunctionBar`, `StatusBar`, `FilePane`, `PreviewPane`, `Dialog` → `ConfirmDialog`, `InputDialog`, `ViewerDialog`, `HelpDialog`, `ProgressDialog`, `ConflictDialog`, `ChmodDialog`, `InfoDialog`, `ViewAsDialog`, `BookmarkDialog`, `SearchDialog`, `FuzzyDialog`, `UserMenuDialog`, `BulkRenameDialog`, `PkgDialog`.
- **Графіка та ввід**: 24-біт TrueColor diff-рендер ([screen.c](src/tui/screen.c)), 3 теми ([theme.c](src/tui/theme.c)), повний декодер клавіатури (включно з `Alt + UTF-8`) і миші `SGR 1006` ([input.c](src/tui/input.c)).
- **Двомовність (UA / EN)** ([i18n_en.lang](src/tui/i18n_en.lang)): `--lang ua|en`, автовизначення `LC_ALL`/`LC_MESSAGES`/`LANG`, миттєве перемикання `Alt+L` (`Alt+д`) або кнопкою у шапці, динамічні UTF-8 хіт-зони (`utf8_display_width`).
- **Файлова підсистема** ([dir_model.c](src/fs/dir_model.c), [file_ops.c](src/fs/file_ops.c)): `getdents64`, `newfstatat`, Introsort + LSD Radix Sort, живий фільтр, рекурсивні `copy`/`move`/`delete`, Text/Hex viewer і live preview.
- **Захист від чужих файлів** (`v3.11.0`–`v3.11.2`; [isolate.c](src/fs/isolate.c), [arc_box.c](src/fs/arc_box.c), [git_trust.c](src/fs/git_trust.c)): декодери працюють в окремому процесі під seccomp і Landlock, бінарник — static PIE з RELRO і захистом стека, чужий Git-репозиторій не запускає програм.
- **Автотести** ([test_pty.py](tests/test_pty.py), [test_aarch64_full.py](tests/test_aarch64_full.py)): 318 тестових сюїт у `tests/` (PTY, диференційні тести C vs frozen asm + мутації, повний AArch64 під `qemu-aarch64`, ФС-надійність, `io_uring`, продуктивність, fault-injection, PAL).

---

## Рівень 1 (`v1.1`) — Закрити базові прогалини (щоденний інструмент замість `mc` / `ranger` / `lf`)

### 1.0 `cd-on-exit` (`--choosedir=FILE`)
- **Статус**: ✅ реалізовано (`--choosedir=FILE` / `--choosedir FILE`, [main.c](src/app/main.c), [app.c](src/app/app.c), [scripts/duop-cd.sh](scripts/duop-cd.sh), [test_choosedir.py](tests/test_choosedir.py)).
- **Файли**: [main.c](src/app/main.c), [app.c](src/app/app.c), shell-обгортка у `README.md` / `scripts/`.
- **Реалізація**: при виході з прапорцем `--choosedir=FILE` записувати шлях активної панелі у `FILE`, щоб shell (`bash`/`zsh`/`fish`) після закриття `duop` переходив у вибраний каталог.

### 1.1 Конфігурація `~/.config/duop/duoprc` та User Menu
- **Статус**: ✅ реалізовано ([config.c](src/core/config.c), [user_menu_dlg.c](src/ui/user_menu_dlg.c), [theme.c](src/tui/theme.c), [app.c](src/app/app.c), [test_config_usermenu.py](tests/test_config_usermenu.py)).
- **Новий файл**: `src/core/config.s`; інтеграція в [app.c](src/app/app.c) і [theme.c](src/tui/theme.c).
- **Можливості**:
  - перевизначення гарячих клавіш (`bind`);
  - власні RGB-теми (TrueColor);
  - правила відкриття файлів за розширенням (`*.png`, `*.pdf`, `*.mp4` → `$EDITOR` / `xdg-open` / довільна команда);
  - **User Menu / плагіни без інтерпретатора**: кастомні команди в конфігу з плейсхолдерами `%f` (поточний файл), `%F` (усі позначені), `%d`/`%D` (каталог активної/пасивної панелі), `%s` (виділення) — із виводом результату в діалог або панель.
- **Принцип**: зашиті в `.rodata` дефолти гарантують 100% працездатність і без файлу `duoprc`.

### 1.2 Єдиний цикл подій (`poll`/`ppoll`) та автооновлення через `inotify`
- **Статус (`v1.5.0`)**: ✅ один `ppoll` по `stdin` + каналу фонової задачі + `inotify` + каналу прев'ю ([input.c](src/tui/input.c), [app_events.c](src/app/app_events.c)); нескінченний таймаут у простої, точні дедлайни для тостів і дебаунсів; автооновлення обох панелей ([dir_watch.c](src/fs/dir_watch.c)) зі збереженням позначок.
- **Файли**: [app.c](src/app/app.c), [input.c](src/tui/input.c), [pal.inc](include/pal.inc), [pal_target.inc](include/os/linux/x86_64/pal_target.inc).
- **Архітектурна зміна**: винести мультиплексування `SYS_poll`/`SYS_ppoll` із `wait_and_read` ([input.c](src/tui/input.c)) у головний цикл `App_run`, щоб водночас слухати `STDIN_FD`, `inotify_fd` (`SYS_inotify_init1`, `SYS_inotify_add_watch` для лівої й правої панелей), канали фонових задач (`pipe2`) і вбудований PTY без затримок у 200 мс.

### 1.3 Історія навігації, закладки, `frecency` та вкладки панелей
- **Статус**: ✅ реалізовано ([nav_state.c](src/fs/nav_state.c), [bookmark_dlg.c](src/ui/bookmark_dlg.c), [file_pane.c](src/ui/file_pane.c), [app.c](src/app/app.c), [test_nav_tabs.py](tests/test_nav_tabs.py)).
- **Файли**: [classes.inc](include/classes.inc), [file_pane.c](src/ui/file_pane.c), [app.c](src/app/app.c).
- **Функціонал**:
  - історія переходів **Назад / Вперед** (`Alt+←` / `Alt+→`);
  - **Hotlist закладок** (`Ctrl+D`) з діалогом швидкого переходу;
  - вбудований **`frecency`-стрибок** (аналог `zoxide`, команда `z <підрядок>`) із персистентним журналом;
  - **вкладки у кожній панелі** (`Ctrl+T` — нова, `Ctrl+W` — закрити, клік мишею по смужці вкладок, середній клік для закриття).

### 1.4 Асинхронні файлові операції, `copy_file_range` і діалоги прогресу/конфліктів
- **Статус (`v1.2.0`–`v1.6.0`)**: ✅ фоновий `fork`-воркер ([task.c](src/fs/task.c)) зі спільною `MAP_SHARED`-сторінкою прогресу (seqlock для імені файлу) та `pipe2(O_CLOEXEC)`-пробудженням циклу подій через `ppoll` ([input.c](src/tui/input.c)); ✅ `FICLONE` + `copy_file_range` + 256 КіБ буфер у [file_ops.c](src/fs/file_ops.c); ✅ `ProgressDialog` ([progress_dialog.c](src/ui/progress_dialog.c)); ✅ інтерактивний діалог конфліктів `ConflictDialog` ([conflict_dialog.c](src/ui/conflict_dialog.c): `Перезаписати`/`Пропустити`/`Перейменувати`/`Для всіх`).
- **Файли**: [file_ops.c](src/fs/file_ops.c), [dialog.c](src/ui/dialog.c), [classes.inc](include/classes.inc) (`TaskQueue`), [pal.inc](include/pal.inc), [pal_target.inc](include/os/linux/x86_64/pal_target.inc).
- **Архітектура**:
  - фонова черга задач у окремому процесі (`fork`/`clone(SIGCHLD)` + двосторонні `pipe2`) замість спільного `CLONE_VM`, що гарантує відсутність data race у алокаторі [memory.c](src/core/memory.c) та глобальних буферах;
  - zero-copy копіювання через `SYS_copy_file_range` (миттєвий reflink на `btrfs`/`xfs`, без копіювання байтів через user-space) з fallback на `read`/`write`;
  - `ProgressDialog`: прогрес-бар, поточний файл, швидкість (`МБ/с`), ETA, пауза/відновлення (`SIGSTOP`/`SIGCONT`) і скасування (`SIGTERM`);
  - інтерактивний діалог конфліктів **`[ Перезаписати ]` / `[ Пропустити ]` / `[ Перейменувати ]` / `[ Для всіх ]`**.

### 1.5 Рекурсивний пошук у віртуальну панель
- **Статус (`v1.6.0`)**: ✅ реалізовано (`Ctrl+F` -> `SearchDialog` ([search_dialog.c](src/ui/search_dialog.c)) з полями маски імені та вмісту `grep`; рекурсивний пошук у [dir_search.c](src/fs/dir_search.c) / [dir_search_match.c](src/fs/dir_search_match.c) у віртуальну панель `DirModel.virtual_mode = 1` із бейджем `[Search]`/`[Пошук]` та переходом `Enter` до оригіналу).
- **Файли**: [dir_model.c](src/fs/dir_model.c), [dialog.c](src/ui/dialog.c).
- **Можливості**: пошук за маскою імені та за вмістом файлу (`grep`), завантаження результатів безпосередньо у **віртуальну панель** (`DirModel` у режимі `VIRTUAL_SEARCH`) із переходом до оригіналу по `Enter`.

### 1.6 Кошик (`freedesktop Trash`), `Undo` (`Ctrl+Z`) та розширені атрибути
- **Статус (`v1.6.0`)**: ✅ реалізовано: `Del` -> `$XDG_DATA_HOME/Trash` (`files/` + `info/*.trashinfo`) + 16-рівневий стек `Undo` (`Ctrl+Z`: скасування перейменування та видалення в кошик) у [trash_undo.c](src/fs/trash_undo.c); `ChmodDialog`/`chown` (`Alt+A`, клікабельні біти `rwx` + `uid:gid`) у [attr_dialogs.c](src/ui/attr_dialogs.c); `symlink` (`Alt+S`) / `hardlink` (`Alt+H`); панель детальної інформації (`Alt+I` — `inode`, `nlink`, `uid:gid`, `CRC32`, `SHA-256`) у [info_dialog.c](src/ui/info_dialog.c) та [hash.c](src/core/hash.c).
- **Файли**: [file_ops.c](src/fs/file_ops.c), [dialog.c](src/ui/dialog.c), [app.c](src/app/app.c).
- **Кошик + Undo**: переміщення видалених файлів у `$XDG_DATA_HOME/Trash` (`files/` + `info/*.trashinfo`) із можливістю відкату останньої операції (`Ctrl+Z`: перейменування, переміщення, видалення в кошик).
- **Атрибути та посилання**:
  - `ChmodDialog` / `chown` (клікабельні біти `rwx`, вісімкове представлення);
  - створення `symlink` та `hardlink`;
  - панель детальної інформації (`inode`, hardlink count, права, час, `CRC32`/`SHA-256` checksum).

---

## Рівень 2 (`v1.2` – `v2.0`) — «Вау»-можливості, що перевершують `mc` / `ranger` / `lf` / `yazi`

### 2.1 Вбудований Fuzzy Finder + Command Palette (`Ctrl+K`) ✅
- **Файли**: [fuzzy_dialog.c](src/ui/fuzzy_dialog.c), [dir_fuzzy.c](src/fs/dir_fuzzy.c), [app_ext.c](src/app/app_ext.c), [dialogs_ext.inc](include/dialogs_ext.inc) (`FuzzyDialog`).
- **Можливості**:
  - **Command Palette (`Ctrl+K`)**: миттєвий пошук будь-якої дії та комбінації клавіш;
  - **Fuzzy Finder (`Ctrl+P`)** (`fzf`-стиль) по всьому дереву каталогів із підсвічуванням збігів символів і сортуванням за релевантністю.

### 2.2 Перегляд зображень у терміналі ✅
- **Файли**: [img_preview.c](src/ui/img_preview.c), [inflate.c](src/fs/inflate.c), [preview_pane.c](src/ui/preview_pane.c), [app.c](src/app/app.c).
- **Підхід**:
  - **Kitty Graphics Protocol (`f=100`)** передає PNG-файли «як є» без написання PNG-декодера;
  - облік графічного прямокутника, щоб при перекритті діалогами чи зміні файлу коректно надсилати команду очищення (`\x1b_Ga=d...\x1b\\`) і уникати артефактів поверх тексту;
  - fallback на TrueColor half-blocks (`▀`) для SSH/rescue-консолей без Kitty.
- **Формати й режими** ✅: декодери в [src/fs/img_*.c](src/fs/img_core.c) — PNG (усі типи кольору, 1–16 біт, палітра/tRNS, Adam7, файли будь-якого розміру), baseline JPEG (4:2:0/4:2:2/4:4:4, сірий, рестарт-маркери), GIF (LZW, прозорість, interlace), BMP (1/4/8/16/24/32), TGA (+RLE), PNM (P5/P6), QOI; декодування у фоновому помічнику прев'ю ([preview_helper.c](src/fs/preview_helper.c)) з RGBA-мініатюрою; `Alt+V` перемикає прев'ю Зображення / HEX / Текст ([preview_mode.c](src/ui/preview_mode.c)); `F3` на зображенні питає «Відкрити як» ([view_as_dialog.c](src/ui/view_as_dialog.c)), переглядач має режим зображення ([viewer_image.c](src/ui/viewer_image.c)). Тести: [test_image_formats.py](tests/test_image_formats.py). **Якість виводу** ✅: Kitty f=32 (чанки ≤ 4096) і Sixel (адаптивна палітра до 255 кольорів, RLE) з автовизначенням через DA1 та розміром клітинки з TIOCGWINSZ / CSI 16 t ([term_caps.c](src/tui/term_caps.c), [img_sixel.c](src/fs/img_sixel.c), [img_kitty.c](src/fs/img_kitty.c), [img_overlay.c](src/ui/img_overlay.c)); інакше квадрантні блоки 2×2 ([img_quad.c](src/ui/img_quad.c)); кодування — у фоновому помічнику, результат у спільній пам'яті. Тести: [test_image_quality.py](tests/test_image_quality.py). Progressive JPEG і WebP розпізнаються, але показуються як HEX/Текст.

### 2.3 Режим аналізу диска (`Alt+D`, `ncdu`-режим) ✅
- **Файли**: [disk_usage.c](src/fs/disk_usage.c), [du_render.c](src/ui/du_render.c), [file_pane.c](src/ui/file_pane.c).
- **Реалізація**: рекурсивний обхід каталогів на `getdents64`, візуальні TrueColor-бари частки розміру в таблиці, сортування за розміром та навігація всередину каталогів у режимі аналізу.
- **Точність як у `du`** ([pal_du.s](src/os/linux/x86_64/pal_du.s), [du_links.c](src/fs/du_links.c)): зайняті блоки (`st_blocks`) замість видимого розміру, блоки тек, жорсткі посилання один раз; точки монтування псевдо-ФС, FUSE, `squashfs`, `overlay` і мережевих ФС (`fstatfs`) пропускаються. Тести: [test_du_sizes.py](tests/test_du_sizes.py) (DS1–DS2). ✅
- **Прогрес довгого підрахунку** ([du_parallel.c](src/fs/du_parallel.c), [app_du.c](src/app/app_du.c), [du_progress_dlg.c](src/ui/du_progress_dlg.c)): теки рахують робочі потоки, головний потік кожні ~100 мс оновлює вікно «Аналіз розміру тек» (з'являється після `DUOP_DU_PROGRESS_MS`, типово 300 мс): готові теки / усього, смуга, переглянуті теки · файли · байти; `Esc` скасовує обхід без запису часткових розмірів у кеш. Тести: [test_du_progress.py](tests/test_du_progress.py) (DP1–DP3). ✅

### 2.4 Віртуальна файлова система архівів (VFS) ✅
- **Файли**: [dir_model.c](src/fs/dir_model.c) + модуль розпакування (`src/fs/inflate.c`, `src/fs/arc_detect.c`, `src/fs/archive_vfs.c`).
- **Поетапно**:
  1. підтримка `.tar` (просте читання 512-байтних заголовків POSIX/ustar); ✅
  2. компактний `inflate`-модуль (~420 рядків) для прозорої навігації по `.tar.gz` та `.zip` як по звичайних директоріях. ✅

### 2.5 Git-інтеграція в панелях та шапці ✅
- **Файли**: [git_status.c](src/fs/git_status.c), [git_render.c](src/ui/git_render.c), [file_pane.c](src/ui/file_pane.c), [header_bar.c](src/ui/header_bar.c).
- **Реалізація**: виклик `git status --porcelain=v1 -z -b` через `fork/execve` + `pipe`; індикатор гілки в [HeaderBar](src/ui/header_bar.c) та колонка статусів (`M` / `A` / `?` / `D`) у `FilePane`. ✅

### 2.6 Масове перейменування ✅
- **Файли**: [bulk_rename.c](src/ui/bulk_rename.c), [app_ext.c](src/app/app_ext.c).
- **Два режими**:
  - вбудований діалог (`Alt+B`) із живим прев'ю **`Було → Стане`**, заміною підрядків і шаблонами `{n}`, `{name}`, `{ext}`. ✅

### 2.7 Підсвітка синтаксису, ELF64-інспектор та In-place Hex-редактор ✅
- **Файли**: [syntax.c](src/ui/syntax.c), [elf_inspect.c](src/ui/elf_inspect.c), [hex_edit.c](src/ui/hex_edit.c), [preview_pane.c](src/ui/preview_pane.c), [viewer_dialog.c](src/ui/viewer_dialog.c).
- **Підсвітка синтаксису**: таблиці для 22 мов і форматів (C, C++, Rust, Go, Python, JS/TS, Java, Lua, SQL, shell, asm, JSON, YAML, TOML, INI, HTML, CSS, Dockerfile, Makefile, Markdown, diff, log). ✅
- **ELF64-інспектор**: показ заголовків, секцій і точки входу для виконуваних файлів та `.o`-модулів. ✅
- **Hex-редактор**: редагування байтів прямо в Hex-режимі `ViewerDialog` (`e` для редагування hex-пар, запис у файл `Ctrl+S`, `Ctrl+Z` відкат у межах буфера). ✅

### 2.8 Порівняння/синхронізація панелей, Mouse Drag-and-Drop і контекстне меню ✅
- **Файли**: [dir_diff.c](src/fs/dir_diff.c), [popup_menu.c](src/ui/popup_menu.c), [app_ext.c](src/app/app_ext.c), [app.c](src/app/app.c).
- **Функції**: підсвітка/виділення відмінностей лівої та правої панелей (`Alt+=`) для sync; Mouse Drag-and-Drop (`MACT_DRAG`) між панелями; плаваюче контекстне меню правої кнопки + копіювання шляхів через `OSC 52`. ✅

### 2.9 Вбудований термінал знизу (``Ctrl+` ``) ✅
- **Файли**: [pal_pty.s](src/os/linux/x86_64/pal_pty.s), [term_pane.c](src/ui/term_pane.c), [app.c](src/app/app.c), [app_events.c](src/app/app_events.c).
- **Реалізація**: дочірня PTY-сесія (`/dev/ptmx`) із компактним VT-парсером прямо під панелями файлів як неруйнівна альтернатива повному виходу у shell на `Ctrl+O`. ✅
- **Введення** ([term_keys.c](src/ui/term_keys.c)): UTF-8 (кирилиця), `Tab`, `Esc`, стрілки, `Home`/`End`/`PgUp`/`PgDn`/`Del`, `Ctrl+літера`, `Alt+клавіша` передаються у shell; видимий курсор у панелі; F-клавіші лишаються за файловим менеджером. ✅

### 2.10 Розкладки клавіатури як дані (`*.layout`) ✅
- **Файли**: [kbd_layout.c](src/tui/kbd_layout.c) (шлях пошуку: `$DUOP_LAYOUTS`, `~/.config/duop/layouts`, поруч із бінарником через `AT_EXECFN`, `share/duop/layouts`), [kbd_map.c](src/tui/kbd_map.c) (парсер `keys`/`chars`, таблиця `кодова точка → латинська клавіша`), [input.c](src/tui/input.c) (`input_next_event` заповнює `Event.lat`), [layouts/uk.layout](layouts/uk.layout).
- **Реалізація**: жодної вшитої кирилиці в коді — гарячі клавіші порівнюються з `Event.lat`, поля введення отримують `Event.key` без змін; нова розкладка додається файлом без перекомпіляції. Тести: [test_kbd_layout.py](tests/test_kbd_layout.py) (KL1–KL6). ✅

### 2.11 Мовні пакети інтерфейсу (`*.lang`) ✅
- **Файли**: [i18n_en.lang](src/tui/i18n_en.lang) (вбудована англійська — основа і запасний варіант; `tools/gen_i18n.py` компілює її в `build/i18n_en.c`), [i18n_keys.c](src/tui/i18n_keys.c) (ключ ↔ слот `LangStrings`), [i18n_pack.c](src/tui/i18n_pack.c) (парсер `ключ = значення`, `"..."`, `\n`, `{version}`, статична арена без heap), [i18n_env.c](src/tui/i18n_env.c) (реєстр мов, пошук за id / code / локаллю), [data_dirs.c](src/tui/data_dirs.c) (спільний шлях пошуку з розкладками), [lang/uk.lang](lang/uk.lang).
- **Реалізація**: українські рядки, палітра команд і `--help`/`--version` винесені з коду у пакет; нова мова — файл без перекомпіляції; `Alt+L` перебирає всі мови; `--lang`, `duoprc lang =`, `LANG`. Тести: [test_lang_packs.py](tests/test_lang_packs.py) (LP1–LP7). ✅

---

## Рівень 3 — Популяризація, дистрибуція та переносимість

1. **Англомовний `README.md` + переклад та візуальні матеріали ✅**: головний [README.md](README.md) англійською мовою, окремий [README.uk.md](README.uk.md), детермінований генератор SVG-скриншотів [tools/screenshot_svg.py](tools/screenshot_svg.py) (`docs/media/*.svg`) та порівняльна таблиця з конкурентами. ✅
2. **Публічні бенчмарки у `README` ✅**:
   - (виміряно на `v2.7.0`; актуальні числа — у [README.md](README.md)) розмір stripped ELF-бінарника (`191 528 Б` / `187 КіБ` на `x86_64`, `214 128 Б` / `209 КіБ` на `aarch64`, `.data=0`), час холодного старту (`2.6 ms` через `hyperfine -N`), швидкість відкриття `100 000` файлів (`112.7 ms`, [scripts/bench.sh](scripts/bench.sh)) та `4 798 976` файлів (`26.4 ms`, `15.4 MiB RSS`, [docs/BENCHMARK_20M_2026-11-17.md](docs/BENCHMARK_20M_2026-11-17.md)). ✅
3. **CI та дистрибуція ✅**:
   - GitHub Actions CI ([.github/workflows/ci.yml](.github/workflows/ci.yml)) із автоматичним `release`-job та генератором релізних артефактів [scripts/make_dist.sh](scripts/make_dist.sh) (`x86_64` + `aarch64` + `SHA256SUMS`); ✅
   - пакети для `AUR` ([packaging/aur/PKGBUILD](packaging/aur/PKGBUILD)), `.deb` ([packaging/deb/](packaging/deb/build-deb.sh)), `Nix` ([flake.nix](flake.nix)), `Homebrew` ([Formula/duop.rb](Formula/duop.rb)) та однорядковий [scripts/install.sh](scripts/install.sh) із перевіркою `SHA256SUMS`. ✅
4. **Порт на AArch64 (compile-time PAL ✅, повний runtime-бінарник ✅)**:
   - повний compile-time PAL-бекенд у [include/os/linux/aarch64/pal_target.inc](include/os/linux/aarch64/pal_target.inc) та [src/os/linux/aarch64/](src/os/linux/aarch64/pal_os.s) разом зі 100% портативними C23-шарами (`v2.6.90+`) збирають повний статичний ELF64-бінарник `duop` для `linux/aarch64`, верифікований під `qemu-aarch64` та на нативному ARM64 runner у CI. ✅
5. **Підготовка релізу `v2.7.0` та Go-to-Market матеріали ✅ (тег `v2.7.0` опубліковано; анонси ⏳)**:
   - продуктова стратегія та SWOT-аналіз у [docs/PRODUCT_STRATEGY_2026-11-20.md](docs/PRODUCT_STRATEGY_2026-11-20.md), інструкція для контриб'юторів [CONTRIBUTING.md](CONTRIBUTING.md), шаблони Issues/PR у `.github/` та готові тексти анонсів (Hacker News, Reddit, Lobsters, DOU) у `docs/launch/`.

---

## Рівень 4 (`v2.7+`) — Невиконані завдання та ідеї розвитку (Product Roadmap)

### 4.1 Повноцінна підтримка архівів (`v2.7.1` → `v2.15.x`, плани: [ARCHIVE_TOOLS_PLAN.md](docs/ARCHIVE_TOOLS_PLAN.md) — фази 0–2, [ARCHIVE_ROADMAP_2026-11-24.md](docs/ARCHIVE_ROADMAP_2026-11-24.md) — далі)
- [x] **Фаза 0 (`v2.7.1`)**: `F5`/`F6`/`F8` в архіві показують «Archive is read-only» замість зламаного діалогу; регресійний тест `tests/test_arc_readonly.py`.
- [x] **Фаза 1 (`v2.8.0`) — масштаб і потоковість**: `mmap`-вхід (`arc_source.c`), динамічний відсортований індекс (`arc_index.c`), потоковий `DEFLATE`/Deflate64 (`inflate_stream.c`) і gzip з CRC (`gzip_dec.c`), повний `tar` (ustar prefix, GNU `L/K`, PAX, base-256, `arc_tar.c`) і `zip` (UTF-8/CP437, ZIP64, префікс SFX, перекриття, `arc_zip.c`), потокове розпакування з перевіркою CRC (`arc_extract.c`); ліміти 4 МіБ / 1024 / 8 МіБ / 64 МіБ зняті.
- [x] **Фаза 2 (`v2.9.0`) — розпакування і тест**: `F5` в архіві, `Alt+F9` (розпакувати) і `Alt+Shift+F9` (перевірити) на `arc_unpack*.c`/`arc_path.c`/`arc_task.c` (`TASK_OP_UNPACK`/`TASK_OP_ARCTEST` у `TaskWorker`): `openat(O_NOFOLLOW)`-обхід, Zip-Slip/symlink/hardlink-захист, `.duop-part` + CRC + `rename`, конфлікти, `smart unpack`, ліміт місця і захист від бомби, прогрес і скасування.
- [x] **Фаза 3 (`v2.12.0`) — фундамент**: визначення формату за магією (`arc_detect.c`) і одиночний `.gz` (`v2.9.3`); асинхронне відкриття стиснутого tar у `TaskWorker` (`TASK_OP_ARCOPEN`: `arc_open_bg.c` + `arc_open_task.c`, безіменний temp-файл успадковується воркером, прогрес, `Cancel`, `-ENOSPC`/`-EFBIG` як зрозумілі помилки), прев'ю й інфо-рядок архіву в `F9` (`arc_preview.c` у допоміжному процесі перегляду), ключі `arc_open_max_mb` / `arc_mem_limit_mb` / `arc_bomb_ratio` у `duoprc` (`arc_limits.c`); `v2.12.0`; вибір теки для temp-файлу (`arc_temp.c`: `$TMPDIR` → тека архіву → `/tmp/duop-…`, `O_TMPFILE`, pre-flight `fstatfs`) і рядок архіву в `Alt+I` — `v2.12.1`.
- [x] **Фаза 4 (`v2.10.x` – `v2.13.0`) — декодери**: [x] `zstd` (`zstd_dec/fse/huf/seq.c`, XXH64; `.zst`, `.tar.zst`, zip-метод 93; диференційно проти `zstd`, `v2.10.0`); [x] `xz`/LZMA2 (`lzma_dec/lzma2_dec/xz_dec.c`, CRC-64; `.xz`, `.tar.xz`, zip-метод 95; диференційно проти liblzma, `v2.10.1`); [x] `bzip2` (`bzip2_dec.c`; `.tar.bz2`, `.bz2`, zip-метод 12; диференційно проти libbz2, `v2.10.2`); [x] LZMA1 (`lzma_alone.c`: `.lzma`, `.tar.lzma`/`.tlz`, zip-метод 14; відомий і невідомий розмір, з маркером кінця й без; диференційно проти liblzma і 7-Zip) і фільтри xz (`xz_filter.c`: Delta, BCJ x86 / PowerPC / IA-64 / ARM / ARM-Thumb / SPARC / ARM64, ланцюги до трьох фільтрів; диференційно проти liblzma і `xz --arm64`; RISC-V — `-EOPNOTSUPP`, бо еталона немає), `v2.13.0`.
- [x] **Фаза 5 (`v2.14.x`+) — контейнери**: [x] `.deb`/`.ar`/`.a` (`arc_ar.c`: GNU і BSD довгі імена, символьні таблиці пропускаються, елементи на місці; диференційно проти GNU `ar` і `dpkg-deb`, `v2.14.0`); [x] `.cpio` (`arc_cpio.c`, `arc_cpio_hdr.c`: newc / crc / odc / старий двійковий, з'єднані архіви, групи жорстких посилань; диференційно проти GNU `cpio`) і `.rpm` (`arc_rpm.c`, `arc_unwrap.c`: lead + два заголовки + payload gzip / bzip2 / xz / lzma / zstd / без стиснення), `.cpio.gz|xz|zst|bz2|lzma`, `v2.15.0`; [x] OCI-шари (`arc_oci.c`: `.wh.<ім'я>` → «видалено в шарі», `.wh..wh..opq`; працює для будь-якого tar, `v2.16.0`); [x] `.iso` (`arc_iso.c`, `arc_iso_rr.c`, `arc_iso_name.c`: ISO 9660 з Rock Ridge — імена, права, символьні посилання, час, переміщені теки, області продовження — або Joliet, або звичайні імена; файли з кількох суміжних екстентів; елементи на місці; диференційно проти `genisoimage`/`xorriso`/`isoinfo`, `v2.17.0`), [x] `.7z` для читання (`arc_7z.c`, `arc_7z_hdr.c`, `arc_7z_dec.c`: LZMA / LZMA2 / Copy / Deflate / Deflate64 / BZip2 за фільтрами BCJ / Delta / ARM64 / SPARC, закодований заголовок, solid-блоки, CRC кожного файла; PPMd / BCJ2 — «не підтримується», AES — «зашифровано»; диференційно проти 7-Zip 23, `v2.23.0`), [x] вкладені архіви (`archive_vfs.c`: елемент, чиє ім'я каже «архів», розпаковується в окрему приватну теку тимчасових файлів під своїм іменем і відкривається поверх зовнішнього архіву; до 2 рівнів, елемент до 512 МіБ; `..` на корені повертає в зовнішній архів, `F5`/`Alt+F9` працюють; файли зникають разом з контекстом панелі та при виході, `v2.24.0`).
- [x] **Фаза 6 (`v2.11.0`) — пакування** (DEFLATE-компресор `v2.10.4`; писачі `tar_write.c`/`zip_write.c`/`arc_pack*.c` `v2.10.5`; `Alt+F5` `v2.11.0`; запис `zstd` `v2.25.0`; виключення за шаблонами, жорсткі посилання в tar і діалог з рівнем стиснення `v2.26.0`): `Alt+F5` → `.tar.zst` (типово з `v2.25.0`), `.tar`, `.tar.gz`, `.zip`/ZIP64 (`deflate.c`, `zstd_enc*.c`, `tar_write.c`, `zip_write.c`, `arc_pack*.c`), детермінований вивід, перевірка після пакування. Компресор Zstandard (`zstd_enc.c`, `zstd_enc_match.c`, `zstd_enc_fse.c`, `zstd_enc_lit.c`, `zstd_enc_seq.c`, спільні довжини Хаффмана `huff_len.c`): вікно 1 МіБ, блоки по 128 КіБ на фіксованих зсувах, raw / RLE / стиснений (літерали Хаффмана з вагами як є або FSE, послідовності з таблицями predefined / RLE / власними, повторні зсуви), XXH64; рівні 1–3 (хеш-ланцюжки 2 / 6 / 24, лінивий пошук на 3); результат у межах 25 % від `zstd` на тому самому рівні, кадри приймають `zstd -d` і наш строгий декодер. Діалог `Alt+F5` (`pack_dialog.c`): ім'я архіву, рівень (без стиснення / швидко / звичайно / найкраще) і шаблони виключення в дусі `tar --exclude` (`arc_pack_sel.c`: ім'я на будь-якій глибині, шлях від межі частини, `/` спереду — від кореня, `/` в кінці — лише теки); у tar друге й наступні імена файлу з жорсткими посиланнями — записи-посилання на перше (`'1'`), zip зберігає дані знову.
- [x] **Фаза 7 (`v2.28.0`)**: додавання / видалення / перейменування записів в архіві (`arc_edit.c`, `app_arc_edit.c`): `F8` у панелі-архіві видаляє, `F6` перейменовує або переносить, `F5` зі звичайної теки в бік панелі-архіву додає; `.tar`, `.tar.gz`, `.tar.zst`, `.zip` переписуються в тимчасовий сусідній файл тими ж писачами, що й `Alt+F5`, і стають на місце оригіналу атомарним `rename` лише коли оригінал досі той самий файл (`dev/ino/size/mtime`, інакше відмова) — SIGKILL у будь-який момент лишає старий або повний новий архів; порядок, імена, режими, час і цілі посилань зберігаються, елементи zip копіюються без перестиснення; пошкоджені архіви, пристрої, зашифровані й невідомі методи, вкладені архіви та формати без запису (7z, iso, deb, …) — відмова з причиною. Коментар zip зберігається й видно в `Alt+I` (`v2.34.0`).
- [ ] **Фаза 8**: шифрування. [x] Читання ZipCrypto і WinZip AES (`v2.40.0`) та 7z AES-256 (`v2.41.0`); [ ] створення зашифрованих архівів.
- [ ] **Фаза 9 (`v2.15.x`)**: [x] кеш індексу (`arc_cache.c`, `v2.30.0`: повторне відкриття стисненого архіву миттєве, «ледаче» читання елементів у межах бюджету, далі фонове розпакування), [x] довільний доступ до `.tar.gz` (точки доступу в кеші, `v2.31.0`), `.tar.xz` і `.tar.bz2` (`v2.32.0`), [x] потокове відкриття без тимчасового файла й без межі розміру (`v2.33.0`), [x] SIMD CRC-32 (`pal_crc.s`, `v2.29.0`: PCLMULQDQ на `x86_64`, інструкції CRC32 на `aarch64`, ~70× швидше за таблицю), паралелізм, [x] headless CLI `duop x|a|t|l` (`cli_arc.c`, `v2.27.0`: ті самі рушії й правила безпеки, дочірній процес зі скасуванням `Ctrl+C` без залишків, коди виходу 0/1/2/64/130; працює і в збірці `make headless`), міграція `pkg_archive.c`, бенчмарк. Повний план — [ARCHIVE_ROADMAP_2026-11-24.md](docs/ARCHIVE_ROADMAP_2026-11-24.md).

### 4.2 Щоденні DevOps / SRE / Dev сценарії (ідеї розвитку)
- [x] **Віддалена панель `sftp://`** ([sftp_client.c](src/fs/sftp_client.c), `virtual_mode = 3`): вбудований протокол поверх системного `ssh`, читання й запис, продовження обірваних копій; `Alt+Y` синхронізує теки, `duop ssh` запускає Duop на сервері.
- [x] **Drop Stack (`v2.35.0`)**: файли з різних тек в одному списку (`Alt+X`, `Alt+Z`, `Alt+Shift+X`; `virtual_mode = 4`; `drop_stack.c`, `drop_stack_pane.c`, `app_stack.c`, `app_stack_task.c`): `F5`/`F6`/`F8` — по одній задачі черги на теку-джерело, `Alt+F5` — архів від спільної теки.
- [x] **Live Log-Tailing у `ViewerDialog` (`v2.36.0`)**: `F` стежить за файлом через окремий `inotify` у спільному `ppoll` (`viewer_follow.c`): дозапис, урізання, ротація, пауза прокруткою.
- [x] **Side-by-side Text Diff (`v2.37.0`)**: файли під курсорами двох панелей у дві колонки з палітри `Ctrl+K` (`text_diff.c` — Myers із лінійною пам'яттю, `text_diff_file.c`, `diff_dialog.c`, `app_diff.c`); доповнення до `Alt+=` для директорій.
- [x] **Хто тримає файл (`v2.38.0`)**: `Alt+O` — процеси, що тримають файл чи теку (`/proc/*/fd`, `cwd`, `root`, `exe`, `maps`; збіг за `dev`/`ino`), `SIGTERM` через `pidfd` після підтвердження (`proc_locks.c`, `proc_locks_job.c`, `locks_dialog.c`, `app_locks.c`); підказка після `EBUSY`/`ETXTBSY`.
- [x] **Криптографічна основа (`v2.39.0`)**: SHA-1, HMAC-SHA1, PBKDF2 (`crypto_sha1.c`) та AES-128/192/256 — CBC-розшифрування й лічильниковий режим WinZip (`aes.c`), без таблиць і гілок, залежних від секрету; вектори NIST / RFC. Основа для читання зашифрованих zip і 7z.
- [x] **Читання зашифрованих zip (`v2.40.0`)**: ZipCrypto і WinZip AES (AE-1/AE-2) — `arc_crypt.c`; HMAC перевіряється до розпакування; діалог пароля (`password_dialog.c`, `app_secret.c`), `duop x|t --password-fd N` і запит у терміналі (`cli_password.c`), сторінка пароля з `mlock` / `MADV_DONTDUMP` / `PR_SET_DUMPABLE=0` (`secret.c`).
- [x] **Читання зашифрованих 7z (`v2.41.0`)**: AES-256 (`arc_7z_key.c`), також зашифровані імена; ключ виводиться у воркері зі скасуванням, обсяг роботи обмежено; зашифровані теки лежать після решти, тож без пароля архів відкривається як раніше; `duop l` приймає пароль; індекс із таємними іменами не кешується.
- [x] **Швидкий `inflate` (`v2.42.0`)**: `.gz`, `.tar.gz` і `.zip` декодуються щонайменше вдвічі швидше (більші таблиці, копіювання словами), перевірки пошкоджених даних ті самі.
- [x] **Довільний доступ до багатокадрових zstd (`v2.43.0`)**: елемент `.tar.zst` від `pzstd` чи з кількох кадрів читається від найближчого кадру, а не від початку; файли з одного кадру — як раніше.
- [x] **Підписаний реєстр пакетів (`v2.44.0`)**: `duop pkg update` перевіряє Ed25519-підпис `registry.tsv.sig` (`ed25519.c`, `hash_sha512.c`, `pkg_regsync.c`) до запису реєстру й не бере реєстр із меншим `# serial: N`; без підпису — лише з `--allow-unsigned-registry`. Вбудованого ключа проєкту ще немає: його створює власник реєстру.
- [x] **VFS-пакети (`v2.45.0`)**: `sftp://`, `docker://` і `search://` у панелі (`packages/duop-vfs-*`, збірка `scripts/build_vfs_pkgs.py`), лише читання. У ядрі: `F3` у VFS-панелі передає провайдеру правильну адресу, загальний дедлайн 30 с, stderr провайдера не потрапляє на екран, про відмову сказано в рядку стану.
- [x] **Метадані копії (`v2.41.1`)**: `F5` і `F6` між файловими системами зберігають права, `mtime`, `user.*`, ACL, жорсткі посилання та діри sparse-файлів (`copy_meta.c`, `copy_links.c`, `copy_data`); втрачені атрибути — `errno` у рядку `OK` журналу.
- [x] **Мікро-образ для debug-контейнерів (`v2.46.0`)**: `packaging/oci/Dockerfile` — `FROM scratch` з `/duop`, `lang/`, `layouts/` для `amd64` і `arm64`; CI збирає й запускає його, сценарії `kubectl debug` і `docker cp` — у `docs/USER_GUIDE.md`. Публікація — лише вручну (`.github/workflows/oci-publish.yml`), образ ще не опубліковано.
- [x] **Збої під час старту (`v2.47.0`)**: брак пам'яті або термінал, що не приймає налаштувань, — повідомлення в stderr, код 1 і відновлений термінал (`app_start.c`); теку, яку не вдалося прочитати, пробуємо ще раз, а потім помилка в рядку стану; `EIO` термінала повторюється до трьох разів. Перевірка: `campaign.py sweep start`, `tests/test_start_faults.py`.

### 4.3 Безпека екосистеми, кросплатформність і техборг (не реалізовано)
- [ ] **Більше VFS-пакетів** (`systemd://`). Копіювання `F5` з панелей пакетів і запис у них уже працюють; S3, WebDAV, SMB, FTP і хмари відкриває `rclone://`.
- [ ] **Порт під Windows (`duop.exe` через MSYS2 / Cygwin POSIX PAL) та FreeBSD**: окремий ізольований compile-time PAL у `src/os/windows/x86_64/` (~520 рядків C, 0 змін у 171 прикладному модулі, детальний план у [WINDOWS_PORT_PLAN.md](docs/WINDOWS_PORT_PLAN.md)) та `src/os/freebsd/` (після підтвердження попиту від спільноти).
- [ ] **Закриття техборгу в [`lean_baseline.json`](.agents/skills/duop-lean-modules/scripts/lean_baseline.json)**: модулі понад 500 рядків і довгі тести розбито (`v2.17.1`: `pal_uring.s` — кроки `os_uring_init__*` / `os_batch_stat__*`, `test_pty.py`, `test_fs_reliability.py` + `fs_reliability_support.py`); лишилися SIMD-цикл `os_str_contains_ci_fast` (92 рядки) і 17 експортів `pal_os.s` на обох архітектурах.

---

## Аудит продуктивності (`v1.3.0` – `v1.5.0`) — виконано

- **`v1.3.0`**: slab-алокатор ([memory.c](src/core/memory.c)), SSE2-примітиви в PAL ([pal_simd.s](src/os/linux/x86_64/pal_simd.s)), FD-відносні copy/delete з `FICLONE` → `copy_file_range` → спільний буфер 256 КіБ, видалення за `d_type` без `stat`, prefix-key radix для `SORT_NAME`/`SORT_EXT`, звуження фільтра без пересортування.
- **`v1.4.0`**: LRU-кеш тек ([dir_cache.c](src/fs/dir_cache.c)) і лексичний `chdir` без `chdir`/`getcwd`, `mmap`-переглядач будь-якого розміру із захистом від `SIGBUS` ([viewer_dialog.c](src/ui/viewer_dialog.c)), ковзне вікно `io_uring` на 256 запитів і пакетний `statx` для цілей симлінків, почергове завантаження обох панелей.
- **`v1.5.0`**: мультиплексований цикл подій без холостих пробуджень, `inotify`-автооновлення, дебаунс прев'ю й асинхронне читання в окремому процесі ([preview_io.c](src/fs/preview_io.c)), DEC 2026 synchronized output, SIMD-пропуск незмінених рядків у `ScreenBuffer_flush`, табличні RGB-послідовності, кеш `format_datetime`.

## Аудит відмовостійкості (`v2.6.x`, 2026-11-16) — виконано

Критичний аудит «космічного» рівня надійності: усі знайдені дефекти закрито з регресійними тестами (TDD, спершу RED).

- **Падіння та пошкодження пам'яті**: прапор `IORING_SETUP_CLOEXEC` збігався з `NO_SQARRAY` (`io_uring` не стартував) → прибрано, додано перевірку масиву SQ і меж CQ ([pal_uring.s](src/os/linux/x86_64/pal_uring.s)); переповнення купи в ZIP-розпаковці та живі caller-saved регістри через `call` (`ds_append_entry`, `arc_extract_entry`, `FilePane_render__build`, курсор пошуку, смуга прокрутки, `handle_mouse__part2`); `DirModel_sort` на 1 елементі; крихітні розміри терміналу (`term_pane`); вихід палітри BMP за межі файлу.
- **Нові аудити-гейти**: [audit_live_regs.py](.agents/skills/duop-reliability-audit/scripts/audit_live_regs.py) (бінарний аналіз «caller-saved регістр живий через `call`», baseline із поясненнями, у `verify_build.sh`), вимога `PT_GNU_STACK` без виконуваного стека, fuzz-харнес зі сторожовими сторінками для декодерів зображень.
- **Безпека виконання команд**: макроси `%f %p %d %D %F %s` екрануються за контекстом лапок і ніколи не виконуються усіченими ([config_expand.c](src/core/config_expand.c), [app_cmdline.c](src/app/app_cmdline.c)); `git status` лише для довірених репозиторіїв (без `[filter]`/`[include]`), `core.fsmonitor=false`, таймаут 2,5 с ([git_trust.c](src/fs/git_trust.c)).
- **Цілісність даних**: перезапис через тимчасовий файл і `rename` ([file_ops_overwrite.c](src/fs/file_ops_overwrite.c)), `RENAME_NOREPLACE` для відновлення з кошика, кошик за freedesktop Trash 1.0 ([trash_info.c](src/fs/trash_info.c)), неблокуюче відкриття (FIFO у UI-потоці більше не вішає програму), `duoprc` до 1 МіБ із попередженням замість мовчазного ігнорування.
- **Залишкові обмеження**: усі закрито — з `v2.18.0` атомарні й нові файли, з `v2.22.0` перенесення в кошик між файловими системами виконує фоновий процес, з `v2.22.1` `DeletionDate` пишеться за місцевим часом (`src/core/tz_local.c`: `TZ`, `/etc/localtime`, TZif і правила POSIX). (З `v2.18.0` атомарні й нові файли: прихований тимчасовий файл + `RENAME_NOREPLACE`.)

## Рекомендований порядок реалізації

1. **`--choosedir=FILE` (`cd-on-exit`)** + shell-обгортка → миттєва щоденна придатність.
2. ✅ **Уніфікований `poll`/`ppoll`-цикл + `inotify`** (`v1.5.0`).
3. **Конфіг `duoprc`** (`src/core/config.s` + User Menu `%f %F %d %D %s` + розширення відкриття).
4. **Історія (`Alt+←/→`), закладки (`Ctrl+D`), `frecency` (`z`), вкладки (`Ctrl+T`/`Ctrl+W`)**.
5. ✅ **Асинхронні операції (`fork`+`pipe2`+`copy_file_range`+`ProgressDialog` ✅ `v1.2.0`–`v1.6.0`) + діалог конфліктів + Trash/Undo**.
6. **Fuzzy finder + Command Palette (`Ctrl+K`) + рекурсивний пошук у віртуальну панель**.
7. **`ncdu`-режим (паралельний `getdents64`)** + бенчмарки на 100k файлів.
8. **Kitty-прев'ю зображень (`f=100`) + Git-колонка + `tar`/`zip` VFS**.
9. **Підсвітка синтаксису + Hex-редактор + масове перейменування (`vidir`/шаблони) + порівняння панелей + вбудований PTY-термінал**.
10. *Паралельно*: англійський `README`, GIF-демо, GitHub Actions CI, GitHub Releases/пакети та порт на AArch64.

---

## Матриця ключових файлів

| Файл | Основне призначення у плані розвитку |
|---|---|
| [src/app/main.c](src/app/main.c) | Обробка `--choosedir=FILE`, старт конфігу та CLI-прапорців |
| `src/core/config.s` *(новий)* | Парсер `~/.config/duop/duoprc`, біндинги клавіш, кастомні теми, асоціації та User Menu |
| [src/app/app.c](src/app/app.c) | Єдиний цикл `poll`/`ppoll` (`STDIN_FD`, `inotify`, фонові воркери, `git`), `CommandPalette`, `Undo` |
| [src/fs/file_ops.c](src/fs/file_ops.c) | `copy_file_range`, асинхронна черга задач `TaskQueue`, `XDG Trash`, `Undo`-журнал, `chmod`/`chown`/`link` |
| [src/fs/dir_model.c](src/fs/dir_model.c) | Віртуальні панелі (пошук, `.tar`/`.zip` VFS, `ncdu`-дерево), кешування Git-статусу |
| [src/ui/dialog.c](src/ui/dialog.c) | `ProgressDialog`, діалоги конфліктів, `ChmodDialog`, `CommandPalette`, `FuzzyDialog`, Hex-edit, `BulkRename` |
| [src/ui/file_pane.c](src/ui/file_pane.c) | Смужка вкладок (`Tabs`), колонка Git-статусів, смужки розміру `ncdu`, підсвітка `DirDiff` |
| [src/ui/preview_pane.c](src/ui/preview_pane.c) | `Kitty f=100` / `Sixel` / half-block прев'ю, таблична підсвітка синтаксису, `ELF64`-інспектор |
| [include/classes.inc](include/classes.inc), [include/types.inc](include/types.inc), [include/config.inc](include/config.inc), [include/pal.inc](include/pal.inc) | Структури `TaskQueue`, `Config`, `History`, `FuzzyDialog`, константи нових клавіш і системних викликів (`inotify`, `copy_file_range`, `fchmodat`, `ppoll`, `pipe2`) |

---

## Критерії готовності та перевірки (Definition of Done)

1. **Чистий static ELF без `libc`**: збірка `make release` і контроль розміру секцій (`size duop`).
2. **ООП та двомовність**: кожен новий віджет/діалог наслідує `Widget`/`Dialog`, усі тексти додаються в `src/tui/i18n_en.lang` та `lang/uk.lang`, хіт-зони миші розраховуються через `utf8_display_width`.
3. **PTY-тести**: кожна нова фіча покривається автоматичним сценарієм у [test_pty.py](tests/test_pty.py) (`make clean && make && make test`).
4. **Бенчмарки**: автоматизований замір часу старту (`hyperfine`), пам'яті (`/usr/bin/time -v`) і пропускної здатності каталогу на `100k` файлів.
