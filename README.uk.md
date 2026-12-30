# Duop (`duop`)

[![CI](https://github.com/BlackKostia/duop/actions/workflows/ci.yml/badge.svg)](https://github.com/BlackKostia/duop/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/BlackKostia/duop?label=release)](https://github.com/BlackKostia/duop/releases/latest)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![Static ELF](https://img.shields.io/badge/static_ELF-518_KiB_(x86__64)_%7C_592_KiB_(aarch64)-success)](#порівняння-та-бенчмарки)

[English](README.md) | **Українська**

**Ультрашвидкий двопанельний файловий менеджер для термінала Linux (`x86_64` та `aarch64`) розміром ~520 КіБ без `libc`.**
Єдиний статичний ELF-бінарник — без `libc`, без `ncurses`, без жодних зовнішніх залежностей. Відкриває каталог на 4,8 мільйона файлів за **30 мс** (3,2 МіБ пам'яті на першому кадрі) і містить нечіткий пошук, піксельне прев'ю зображень, git-статуси, hex-редактор, інспектор ELF64, текстовий редактор, архівну VFS (розпакування й пакування), панелі `sftp://` із синхронізацією тек та вбудований PTY-термінал прямо з коробки.

![Duop за пів хвилини: прев'ю, переглядач, архів як тека, палітра команд, теми, мови](docs/media/demo.svg)

![Duop — український інтерфейс (тема Tokyo Night)](docs/media/ukrainian.svg)

<details>
<summary><strong>Більше скриншотів: Live Preview, Палітра команд, Тема Catppuccin, Англійський інтерфейс</strong></summary>

#### Живий перегляд коду з підсвіткою синтаксису (`F9`)
![Duop live preview](docs/media/preview.svg)

#### Палітра команд (`Ctrl+K`)
![Duop command palette](docs/media/palette.svg)

#### Тема Catppuccin (`Alt+T`) та Англійський інтерфейс (`Alt+L`)
| Тема Catppuccin | English UI (`--lang en`) |
| --- | --- |
| ![Catppuccin](docs/media/theme.svg) | ![English UI](docs/media/main.svg) |

*(Усі скриншоти генеруються детерміновано з реальної PTY-сесії скриптом [`tools/screenshot_svg.py`](tools/screenshot_svg.py).)*
</details>

---

## Встановлення

### Встановлення однією командою (готовий статичний бінарник + перевірка SHA-256, або збірка з коду)

```bash
curl -fsSL https://raw.githubusercontent.com/BlackKostia/duop/main/scripts/install.sh | bash
```

### Готові статичні бінарники (`x86_64` та `aarch64`)

Завантажте `duop-linux-x86_64.tar.gz` або `duop-linux-aarch64.tar.gz` (разом із `SHA256SUMS`) зі сторінки [**GitHub Releases**](https://github.com/BlackKostia/duop/releases/latest).

### Пакетні менеджери

| Платформа | Команда / Рецепт |
| --- | --- |
| **Arch Linux (AUR)** | `makepkg -si` у каталозі [`packaging/aur/`](packaging/aur/PKGBUILD) |
| **Debian / Ubuntu (`.deb`)** | `./packaging/deb/build-deb.sh && sudo dpkg -i build/deb/duop_*.deb` |
| **Nix (Flakes)** | `nix run github:BlackKostia/duop` або `nix profile install github:BlackKostia/duop` |
| **Homebrew (Linux)** | `brew tap blackkostia/duop https://github.com/BlackKostia/duop`, потім `brew install blackkostia/duop/duop` |
| **Образ Docker / Podman** (`FROM scratch`) | `docker build -f packaging/oci/Dockerfile -t duop . && docker run --rm -it -v "$PWD:/work" duop /work` |

### Збірка з вихідного коду та тестування

Потрібні `binutils`, `make`, `python3` та `gcc >= 13` (на `x86_64`) або `clang` (на `aarch64`):

```bash
make                        # Зібрати ./duop для Linux x86-64 (з DWARF debug-інформацією)
make release                # Зібрати оптимізований stripped-бінарник x86-64 (518 КіБ)
make ARCH=aarch64 release   # Крос-компіляція статичного бінарника Linux AArch64 (592 КіБ)
make test                   # Запустити всі 285 тестових сюїт (PTY, диференційні, AArch64, ФС)
make verify                 # Повна перевірка (модульність + release + debug + аудит ELF + PTY)
make hooks                  # Активувати Git-хуки з .githooks/
```

---

## Порівняння та бенчмарки

| Характеристика / Метрика | **Duop** | `mc` 4.8.30 | `yazi` 26.9.1 | `lf` 31 | `nnn` 4.9 | `far2l` 2.9 |
| --- | --- | --- | --- | --- | --- | --- |
| **Бінарник (`x86_64`)** | **518 КіБ**, статичний | 1,1 МіБ + бібліотеки | 23 МіБ, статичний | 3,5 МіБ | 126 КіБ + бібліотеки | не міряли |
| **Залежності** | **немає** | `glib2`, `slang` / `ncurses` | немає; програми для прев'ю та архівів за бажанням | `libc` | `libc`, `ncurses`, `readline` | кілька, для GUI більше |
| **Компонування** | Дві панелі, вкладки, прев'ю | Дві панелі | Колонки Міллера, вкладки | Колонки Міллера | Одна панель | Дві панелі |
| **4 798 976 файлів, перший кадр** | **30 мс** | > 60 с | > 60 с | > 60 с | > 60 с | не міряли |
| **100 000 файлів, перший кадр** | **30 мс** | 302 мс | 39 мс | 44 мс | 356 мс | не міряли |
| **10 файлів, перший кадр** | **3 мс** | 15 мс | 44 мс | 49 мс | 5 мс | не міряли |
| **Пам'ять на першому кадрі, 100 000 файлів** | **3,2 МіБ** | 49 МіБ | 111 МіБ | 11 МіБ | 12 МіБ | не міряли |
| **Зображення без інших програм** | Kitty, Sixel, блоки Unicode | ні | Kitty, iTerm2, Sixel | ні | ні | у GUI, плагіном |
| **Hex-редактор, інспектор ELF** | обидва, зі скасуванням | hex-редактор | ні | ні | ні | hex-редактор |
| **Власний текстовий редактор** | **так**, або `$EDITOR` | **так** | ні (`$EDITOR`) | ні (`$EDITOR`) | ні (`$EDITOR`) | **так** |
| **Архіви** | перегляд, розпакування, перевірка, створення, зміна на місці; без інших програм | перегляд і зміна через інші програми | через `7z` | скриптами | через інші програми | так |
| **Перевірка копії за SHA-256** | **так**, за бажанням | ні | ні | ні | ні | не перевіряли |
| **Файли на сервері (SFTP)** | **читання й запис** | **читання й запис** | **читання й запис** | монтувати самому | `sshfs` | **читання й запис**, також FTP, SMB, NFS, WebDAV, S3 |
| **Запуск на сервері, де його не встановлено** | **одна команда**: `duop ssh host` | встановити там | встановити там | встановити там | встановити там | встановити там |
| **Плагіни** | програми будь-якою мовою, меню користувача | меню користувача, скрипти | **Lua, великий каталог** | команди shell | скрипти shell | бінарні плагіни |
| **Системи** | Linux | **Linux, macOS, BSD** | **Linux, macOS, Windows, BSD** | **Linux, macOS, BSD, Windows** | **Linux, macOS, BSD** | **Linux, macOS, BSD** |

Час і пам'ять виміряно 2026-12-24 скриптом [`scripts/bench_compare.py`](scripts/bench_compare.py): медіана п'яти запусків у терміналі 120x40 до першого імені файлу на екрані (для інших на 4,8 млн файлів — одна спроба на 60 с, каталог у кеші). Пам'ять — це пік програми, яку закрили одразу після першого кадру, однаково для всіх; далі Duop дочитує список у фоні й тримає близько 50 байтів на файл (v3.10.8, одна панель: 6,6 МіБ, коли завантажено 100 000 файлів, і 25 МіБ для 500 000). `mc`, `lf` і `nnn` — пакети Linux Mint 22.3, `yazi` — офіційна збірка. До v3.0.0 включно ця таблиця давала `mc`, `yazi` і `lf` гірші числа на 100 000 файлів, ніж насправді; виправлено. Попередній звіт: [`docs/BENCHMARK_20M_2026-11-17.md`](docs/BENCHMARK_20M_2026-11-17.md). Локальний прогін: `./scripts/bench.sh ./duop`, порівняння двох версій: `scripts/bench_ab.py СТАРА НОВА`. Що змінилося між версіями: [`CHANGELOG.md`](CHANGELOG.md).

---

## Чому гібрид (Asm PAL + Freestanding C23)

> **Архітектура та статус платформ:** Поетапну міграцію з чистого x86-64 GNU Assembler на гібрид **Asm PAL + freestanding `no-libc` C23** ([HYBRID_PORTABILITY_PLAN.md](docs/HYBRID_PORTABILITY_PLAN.md)) **завершено** (`v2.6.90+`, поза `src/os/` не лишилося жодного `.s`-файлу). І **Linux x86-64**, і **Linux AArch64** збирають повний статичний ELF64-бінарник `duop` (NX-safe), перевірений **285 тестовими сюїтами** включно з реальними PTY-сесіями на x86-64 та під `qemu-aarch64`.

- **Мінімальний статичний ELF64 без `libc`**: у C23 використовується режим `-ffreestanding -nostdlib` (лише компіляторні заголовки `stdint.h`/`stddef.h` та `include/duop_abi.h`), без динамічних чи сторонніх бібліотек.
- **Низькорівнева швидкість там, де вона критична**: прямі системні виклики, `io_uring`, обробники сигналів (`SIGBUS`), PTY та SSE2/NEON SIMD залишаються на чистому асемблері у `src/os/<os>/<arch>/` (`30` файлів `.s` під `329` файлами `.c`).

### Ієрархія класів (vtable-ООП)

```text
Object
 ├── ScreenBuffer    (подвійний буфер термінала, TrueColor RGB diff-рендер)
 ├── DirModel        (компактні 32Б записи + name_pool, лінивий/io_uring stat, потокове читання, Introsort + LSD Radix Sort, ls -f режим)
 ├── App             (головний цикл подій, диспетчеризація клавіатури/миші, файлові команди)
 └── Widget
       ├── HeaderBar     (верхня панель, індикатори режиму, клікабельні кнопки Theme/Preview/Dot/Help/Quit)
       ├── FunctionBar   (нижня панель кнопок 1..0 з hover-підсвічуванням і кліком)
       ├── StatusBar     (таймерні статус-сповіщення, деталі файлу, ціль symlink)
       ├── FilePane      (файлова панель, скролбар, сортування кліком по шапці, double-click)
       ├── PreviewPane   (живий попередній перегляд коду, зображень, ELF та hex-дампу)
       └── Dialog        (ConfirmDialog, InputDialog, ViewerDialog, HelpDialog, ProgressDialog, Fuzzy/Palette/Package/BulkRename...)
```

## Керування

### Клавіатура
- `↑` / `↓`, `j` / `k`, `PgUp` / `PgDn`, `Home` / `End` — навігація по списку; `Tab` — перемикання панелі; `Enter` — увійти в теку / відкрити файл; `Backspace` / `~` — на рівень вище / у `$HOME`
- `Space` / `Insert` / `*` / `Ctrl+A` — позначити файл або перемкнути виділення всіх; `/` — швидкий фільтр; `.` або `Ctrl+H` — приховані файли
- `Alt+T` — перемикання теми (`Tokyo Night`, `Catppuccin`, `Emerald`); `Alt+L` — наступна мова інтерфейсу (`*.lang` пакети без перекомпіляції; працюють у будь-якій розкладці завдяки `layouts/*.layout`)
- `F1` — довідка, `F2` — перейменування, `F3` — перегляд (`F` — стежити за файлом, що росте, `/` — фільтр рядків, `L` — лише помилки; Текст / HEX / Зображення: Kitty, Sixel, блоки 2×2 для PNG, JPEG, GIF, BMP, TGA, PNM, QOI), `F4` — редактор (власний або `$EDITOR`), `F5` — копіювання, `F6` — переміщення, `F7` — створити каталог, `F8` / `Del` — видалення (XDG Trash), `F9` / `Ctrl+P` — Live Preview, `F10` / `q` — вихід
- `Ctrl+Z` — скасувати переміщення, копіювання, перейменування, створення теки чи видалення в кошик; нічого при цьому не перезаписується.
- `Alt+J` — фонові завдання: пауза, скасування, `↑` / `↓` між кількома. Завдання на різних дисках чи серверах виконуються одночасно (типово до трьох, `parallel_jobs` у `duoprc`).
- Після «Немає прав» Duop питає й повторює саме цю операцію від root через `sudo` або `doas`.
- Drop Stack: `Alt+X` — зібрати файли з різних тек (або зняти), `Alt+Z` — показати стек у панелі (`F5` / `F6` / `F8` / `Alt+F5` діють на зібране), `Alt+Shift+X` — спорожнити.
- Архіви: `Enter` на `.tar`/`.zip`/`.gz`/`.xz`/`.bz2`/`.zst`/`.tar.*` відкриває їх як теку (вид визначається за вмістом; архів в архіві — `.tar.gz` у `.zip`, `data.tar.xz` у `.deb` — відкривається так само, до двох рівнів); `F5` в архіві або `Alt+F9` на архіві — розпакувати; `Alt+Shift+F9` — перевірити; `Alt+F5` — запакувати позначене в `.tar.zst` (типово), `.tar`/`.tar.gz`/`.zip`; без інтерфейсу — `duop l|t|x|a АРХІВ ...` (перелік, перевірка, розпакування без заміни наявного, пакування; працює і в збірці `make headless`)
- `Alt+Y` — синхронізація тек обох панелей, локальних чи на сервері: спершу список дій із напрямком для кожного рядка. Обірване копіювання на сервер чи з нього продовжується з місця обриву.
- `Ctrl+K` — палітра команд, `Alt+P` — рекурсивний Fuzzy Finder, `Ctrl+F` — рекурсивний пошук/grep у віртуальну панель, `Ctrl+T` / `Ctrl+W` — вкладки, `Ctrl+D` / `z` — закладки та frecency, `Ctrl+\`` — вбудований PTY-термінал, `Alt+D` — аналіз диска, `Alt+B` — масове перейменування, `Alt+=` — порівняння панелей, `Ctrl+K` → «Порівняти» — два файли у дві колонки, `Alt+O` — які програми тримають файл, `Alt+K` / `Alt+U` — менеджер пакетів та меню користувача (повний перелік у [`docs/HOTKEYS.md`](docs/HOTKEYS.md))

### Сервери
- `duop ssh user@host /var/log` — запустити Duop на сервері, де його не встановлено: бінарник копіюється в `~/.cache/duop/`, перевіряється за SHA-256 і стартує через ваш `ssh`; `--clean` прибирає його після роботи.
- `Ctrl+G`, `sftp://user@host/шлях` — сервер у панелі: копіювання в обидва боки, переміщення, видалення, права, редагування (`F4`). Потрібна лише програма `ssh`, вона ж питає пароль. Кошика на сервері немає: `Delete` питає й видаляє назавжди.
- Пакети `duop-vfs-*.tar.gz` з випуску (`duop pkg install ФАЙЛ`) додають `docker://`, `search://` і `rclone://` (S3, WebDAV, SMB, FTP, хмари).

### Миша (SGR 1006)
- Лівий клік / подвійний клік / перетягування (drag-and-drop між панелями), правий клік (контекстне меню або позначення), колесо прокрутки, сортування кліком по заголовках колонок (`Name`, `Size`, `Modified`), перетягування скролбару.

## Документація та участь у розробці

- Посібник користувача та гарячі клавіші: [`docs/USER_GUIDE.md`](docs/USER_GUIDE.md), [`docs/HOTKEYS.md`](docs/HOTKEYS.md), [`docs/EXTENSIONS_GUIDE.md`](docs/EXTENSIONS_GUIDE.md)
- Дорожня карта та продуктова стратегія: [`ROADMAP.md`](ROADMAP.md), [`docs/PRODUCT_STRATEGY_2026-11-20.md`](docs/PRODUCT_STRATEGY_2026-11-20.md), [`docs/DEVELOPMENT_PLAN_2026-11-17.md`](docs/DEVELOPMENT_PLAN_2026-11-17.md)
- Як долучитися (переклади `*.lang`, теми, пакети, C23-модулі): [`CONTRIBUTING.md`](CONTRIBUTING.md)

## Розробник та ліцензія

- **Автор**: Недбайло Костянтин Геннадійович (`Kostiantyn Nedbailo`) — [ChessPlayerSedoy@gmail.com](mailto:ChessPlayerSedoy@gmail.com)
- **Ліцензія**: [**MIT License**](LICENSE)
