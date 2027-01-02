# Duop — User Manual

**Duop** is a fast dual-pane terminal file manager (TUI) written in freestanding C23 over a
compile-time assembly PAL layer (Linux `x86_64` and `aarch64`), with **no `libc` and no
third-party libraries**. It ships as a single static ELF binary (≈617 KiB on `x86_64`,
≈705 KiB on `aarch64`) with zero runtime dependencies.

The full key reference is in [HOTKEYS.md](HOTKEYS.md) or inside the program via
**`F1` → `Instruction`**. Everything in Duop is reachable from the keyboard; the mouse is optional.

---

## 1. Launch and command-line options

```bash
duop [--lang ID] [--choosedir=FILE] [-V|--version] [-L|--license] [-h|--help] [LEFT_DIR [RIGHT_DIR]]
```

- **`LEFT_DIR` / `RIGHT_DIR`** — the initial directories of the left and right panes.
- **`--lang ID`** — force the interface language (e.g. `en`, `ua`, or a custom `<id>` pack from `lang/<id>.lang`).
- **`--choosedir=FILE`** — write the last active directory to `FILE` before exit (handy for a shell
  wrapper that `cd`s the terminal to where you left Duop).
- **`-V` / `--version`** — show version and build information.
- **`-L` / `--license`** — show the MIT license text.
- **`-h` / `--help`** — short CLI help.
- **`duop ssh [USER@]SERVER [PATH]`** — run Duop on a server where it is not installed (see below).

If startup fails (out of memory, or the terminal rejects the required mode), Duop prints the reason
to stderr and exits with status 1. If the initial directory cannot be read, the reason appears in
the status bar.

### Headless archive commands

```bash
duop l ARCHIVE                                   # list entries
duop t ARCHIVE...                                # test: decode and verify every entry, writing nothing
duop x ARCHIVE [DIR [ENTRY...]]                  # extract (into the current directory by default)
duop x ARCHIVE --password-fd 3 3< password-file  # l, x, t: password of an encrypted zip/7z from a file descriptor
duop a ARCHIVE [-C DIR] [-0..-9] [--exclude PATTERN]... NAME...   # pack
```

A first word of `x`, `t`, `l`, or `a` together with at least one more argument is an archive
command: the TUI does not start (open a directory of that name with `./x`). The same engines and
safety rules as `F5`/`Alt+F9`/`Alt+F5` apply: every read format, extraction never creates anything
outside the destination and **never overwrites** existing files (they are left and counted as
"left"), `..`/devices are skipped, and the same decompression-bomb limits apply. `duop a` picks the
format from the name's extension (`.tar.zst`, `.tar.gz`, `.tar`, `.zip`), `-0`…`-9` is the level
(default 6), `--exclude` takes `tar --exclude`-style patterns, `-C DIR` is the base directory for the
given names (which must be relative and free of `..`); an existing archive is not overwritten.
`x`, `t`, and `a` run in a child process as a background task: `Ctrl+C` asks it to cancel and the
engines clean up their temporary files. Exit status: 0 done; 1 done but some entries were skipped,
left, or the archive is damaged; 2 error; 64 bad invocation; 130 interrupted. The same commands are
available in the `make headless` build (a static UI-less binary for `FROM scratch` images), on both
`x86_64` and `aarch64`.

### Duop on a server: `duop ssh`

```bash
duop ssh user@server /var/log       # copy Duop over if it is not there yet, and open /var/log
duop ssh -p 2222 -J bastion server  # ssh options: -p -i -J -F -o -l VALUE, -4 -6 -A -C -v
duop ssh --clean server             # remove the copied files at the end
duop ssh --dir /opt/tmp server      # a different directory on the server
```

Nothing has to be installed on the server. Duop copies its own static binary, the language pack and
the keyboard layouts into `~/.cache/duop/<version>/`, the server checks their SHA-256, and only then
is the file given its name and run. A truncated or corrupt copy never runs. Next time only the sums
are checked and nothing is copied.

- **Login** is done by the ordinary `ssh` program with your keys, agent, and `~/.ssh/config`; no
  password passes through Duop. All steps use one connection, so a password is asked once.
- **Needed on the server**: Linux on `x86_64` or `aarch64`, a shell, and one of `sha256sum`,
  `shasum`, `openssl`. Otherwise Duop explains what is missing; such a server's files can still be
  browsed over `sftp://`.
- **A different CPU**: Duop offers to download the right binary from the GitHub release (`--yes`
  skips the question) and verifies it against `SHA256SUMS`. Offline: `--binary FILE`.
- **`duoprc` is not copied** (it may contain commands): Duop on the server reads that server's own
  `~/.config/duop/duoprc`.
- **Exit status**: the one Duop on the server returned; 255 no connection, 2 could not start there,
  64 bad options, 130 interrupted.

### Container image

The image holds only the static `/duop`, `lang/`, `layouts/`, `LICENSE`, and an empty `/tmp`: no
shell, no `libc`. Build it yourself (`amd64` or `arm64`):

```bash
docker build -f packaging/oci/Dockerfile -t duop .
docker run --rm -it -u "$(id -u):$(id -g)" -v "$PWD:/work" duop --lang en /work
```

There is no shell in the image, so the embedded terminal and extension packages do not work in it.
Compressed archives need a writable `/tmp`: add `--tmpfs /tmp` to `docker run --read-only`.

---

## 2. Interface and mouse

The Duop screen has five zones:

1. **Header bar (`HeaderBar`)** — the `Duop` name, the pane-mode toggle (`Dual` / `Preview`), the
   hidden-files button, the current theme (`Alt+T`), language (`Alt+L`), `Help` (`F1`) and `Quit` (`F10`).
2. **File panes (left and right)** — tabs, the current path, the Git branch and statuses
   (`M`, `A`, `?`), the columns (`Name`, `Size`, `Modified`, `Permissions`), a scrollbar, and a
   marked/total summary.
3. **Live preview pane (`Preview`, `F9` / `Ctrl+P`)** — replaces the inactive pane and instantly
   shows the content of the file under the cursor (text, ELF64 info, HEX, or an image); scroll it
   with the wheel or with **`Alt+↑` / `Alt+↓`**.
4. **Status bar (`StatusBar`)** — the path, a symlink target, hints, or temporary operation messages.
5. **Function bar (`FunctionBar`)** — the `F1`–`F10` buttons, clickable with the mouse.

### Mouse support (SGR 1006)

- **Left click** — select a row, switch the active pane, sort by clicking a column header, drag the
  scrollbar thumb, press buttons in the `HeaderBar` / `FunctionBar` / dialogs.
- **Double click** — enter a directory/archive or open a file in the `F3` viewer.
- **Drag & drop** — drag a file from the left pane to the right (and back) to copy/move.
- **Right click** — select and open a context menu (View, Copy, Move, Copy path to clipboard via
  OSC 52, Delete).
- **Wheel** — scroll lists, dialogs, and text; zoom/pan images.

Everything above is also available from the keyboard — see §3, §4 and [HOTKEYS.md](HOTKEYS.md).
In particular, **`Ctrl+S`** cycles the sort column, **`Alt+R`** reverses the order, and **`Ctrl+Y`**
copies the current entry's full path to the clipboard.

---

## 3. Navigation, tabs, and search

- **Basic navigation**: arrows / `j`/`k`, `PgUp`/`PgDn`, `Home`/`End` (`g`/`G`), `Enter` (open a
  directory or archive), `Backspace` (`..`), `~` (`$HOME`), `Tab` (switch pane).
- **Tabs**: `Ctrl+T` opens a new tab in the active pane, `Ctrl+W` closes the current one, and
  `Ctrl+PgDn` / `Ctrl+PgUp` switch to the next / previous tab, wrapping around (each tab keeps its
  own path, cursor, sort order, and filter).
- **Sorting**: click a column header, or from the keyboard `Ctrl+S` cycles the sort column
  (`Name` → `Size` → `Modified` → extension; a click on `Permissions` sorts by extension too) and
  `Alt+R` reverses the order. The cursor stays on its entry.
- **History and jumps**:
  - `Alt+←` / `Alt+→` — back / forward through the active pane's directory history.
  - `Ctrl+G` — type a path (`Go to path`).
  - `Ctrl+D` — directory bookmarks.
  - `z` — frecency jump (by how often and how recently a directory was visited).
- **Filtering and hidden files**:
  - `/` — live filename filter (`Esc` clears it or aborts a large directory's streaming load).
  - `.` or `Ctrl+H` — show/hide dotfiles.
- **Search and commands**:
  - `Ctrl+F` — recursive search by name mask and/or content (`grep`): whole files are read, upper and lower case are
    the same (Cyrillic too), `Esc` stops it, and the status line says how many were found and whether all are
    shown (up to 50,000 hits, 256 levels of folders). It works in the folders of this computer. The results stay after
    deleting, renaming and `Ctrl+R`; `Backspace` or `..` leaves them.
  - `Alt+P` — fuzzy finder: up to 131,072 entries, near folders first.
  - `Ctrl+K` — command palette (run an action by name).
- **Clipboard**: `Ctrl+Y` copies the current entry's full path to the system clipboard (OSC 52).

---

## 4. File operations, background tasks, and the trash

- **Basic actions**:
  - `Space` / `Insert` — mark/unmark a file; `*` / `Ctrl+A` — all files.
  - `F2` — rename; `Ctrl+N` — create an empty file; `F7` — make a directory. Both take a name,
    `/a/whole/path` or `~/path`.
  - `F5` — copy; `F6` — move (including recursively and across filesystems, `-EXDEV`).
  - `Delete` — move what is marked, or the entry under the cursor, to the trash; it does not ask,
    because `Ctrl+Z` brings it back.
  - `F8` — delete the same **for good**, after a confirmation; `Ctrl+Z` does not bring it back.
  - `F4` — edit a file in the built-in editor or in `$EDITOR` if set.
- **Editor (`F4`)**: search and replace, unlimited undo, highlighting, keyboard and mouse selection;
  keys are listed in [HOTKEYS.md](HOTKEYS.md) and at the bottom of the window. `editor = internal`
  in `duoprc` always picks it, `editor = external` picks `$EDITOR` (or `vi`).
  - The file is saved whole or not at all: a new version is written beside it and takes the old
    one's place with its permissions, owner, and attributes. Symbolic and hard links stay links.
    If another program changed the file meanwhile, Duop asks whether to replace it. Unsaved work
    after a signal or lost terminal stays in `<name>.save`.
  - `CR LF`, a missing final newline, and non-UTF-8 bytes are kept as they were. Binary files and
    files larger than 256 MiB do not open. Saving as root is not available.
- **Attributes and links**:
  - `Alt+A` — change permissions (`chmod`).
  - `Alt+S` / `Alt+H` — create a symbolic / hard link.
  - `Alt+I` — detailed info about a file/directory (size, inode, permissions, times, checksums).
- **Background tasks (`Alt+J`)**: large `F5`/`F6`/`F8` operations run in the background with a
  progress dialog (pause, background, or cancel). On a name clash a dialog offers Overwrite / Skip /
  Rename, optionally for all. **Several at once**: tasks that need different disks or servers run in
  parallel — three by default, or `parallel_jobs = 1..4` in `duoprc`. **Queue**: a task for the same
  disk or server, or one that would read or change what another is changing, waits (up to 64) and
  starts itself as soon as it can; the longest waiter goes first.
- **Trash (`Delete`, `Ctrl+Z`)**: files go to `~/.local/share/Trash` per the freedesktop.org
  Trash 1.0 spec (`files/` + `info/*.trashinfo`), so the trash is compatible with other file
  managers. `Ctrl+Z` restores what was deleted last (all marked entries at once); if a file of that name already exists at the
  old place, nothing is overwritten and the status bar says so. If the trash is on another
  filesystem, a background process does the copy and the delete.
- **Undo (`Ctrl+Z`)**: undoes the last action, again the one before, up to 16 per session: move,
  copy, rename (including bulk), a new directory or file, trash. Permanent deletion (`F8`), permission
  changes, links, archives, server actions, and root actions are not undoable. The undo list is
  cleared on exit.
- **Safe overwrite**: "Overwrite" first writes the new version to a temporary file in the
  destination and swaps it in with `rename` only after a complete copy — a cancel, crash, or
  `SIGKILL` leaves the old version untouched. A new file written across filesystems is also written
  to a hidden temporary `.duop-ovw.*` and only given its real name after a complete copy and `fsync`.
- **Retry as root**: when copy, move, delete (`F8`), a new directory or file, rename, chmod, or a
  link fails with permission denied, Duop offers to run exactly that operation as root. The password
  is asked by `sudo` (or `doas`) in the terminal; Duop never sees it and never becomes root itself.
  The trash, archives, and `F4` do not work as root, and `Ctrl+Z` does not undo what root did.
- **What a copy preserves**: cross-filesystem copy and move preserve permissions (including
  setuid/setgid/sticky), modification times, `user.*` attributes, ACLs, sparse holes, and hard links
  between files of one operation. Owner is preserved by move, by the trash, and by any copy done as
  root. Access times and SELinux labels are not carried over.
- **Special files**: pipes (FIFO), sockets, and devices are not copied or moved; a FIFO is read only
  in a background task.
- **Drop Stack (`Alt+X`, `Alt+Z`, `Alt+Shift+X`)**: a list of files and directories gathered from
  different folders for one shared action. `Alt+X` adds the marked items (or the one under the
  cursor) to the stack; a second `Alt+X` removes them. While the stack is not empty the status bar
  shows `[Stack: N]` (up to 1024 items). `Alt+Z` shows the stack in the active pane and back;
  `Enter` jumps to a file in its own folder. `F5` / `F6` / `F8` in the stack pane create one
  background task per source folder. `Alt+Shift+X` empties the stack.
- **Bulk rename (`Alt+B`)**: rename the marked files by a pattern (e.g. `{n}.{ext}`) or by
  search/replace, with a live preview before writing to disk.

---

## 5. Viewer (`F3`), Preview (`F9`), and Hex editor

- **Text viewer**:
  - Large files are shown through a read-only `mmap` without loading the whole file into RAM
    (instant open and `Home`/`End`/`PgDn` jumps). `←`/`→` show the rest of long lines.
  - **Wrap lines (`W`)**: long lines go on in the next row, broken between words; only the beginning of
    a line has a number. The choice lasts until you leave Duop; `wrap_lines = on` in `duoprc` starts with it.
  - **Follow (`F`)**, like `tail -F`: jump to the end, show a `[FOLLOW]` marker, and show appended
    text as it arrives (at most 10 times a second; no wake-ups while idle). Scrolling up pauses
    (`[PAUSED]`), `End` resumes. After a rotation the viewer moves to the new file.
  - **Line filter (`/` or `&`)**: keep only the lines that match a regular expression, with their
    own line numbers; the match updates as you type. The expression supports `.` `[a-z]` `[^…]`
    `\d` `\w` `\s` `\b` `^` `$` `|` `( )` `*` `+` `?` `{2,5}`. A leading `!` shows the lines that do
    **not** match. `Enter` keeps the filter, `Esc` removes it and shows the full text around the top
    line.
  - **Levels (`L`)**: warnings and errors only → errors only → everything. The level is recognised
    in syslog, journald, nginx, Apache, PostgreSQL, MySQL, JSON, logfmt, glog, logcat, and Python/Java
    tracebacks.
  - **Compressed files** (`.gz`, `.zst`, `.xz`, `.bz2`, `.lzma`, detected by content) are shown
    decompressed with a `[DECOMPRESSED]` marker; a separate process decompresses them into a nameless
    temporary file. `Z` shows the raw bytes and back.
  - Syntax highlighting (`C`, `asm`, `Python`, `JSON`, `Markdown`, and more). For executables/object
    files the Preview runs a built-in **ELF64 inspector**.
- **Hex mode and the built-in hex editor**:
  - Press `H` in the viewer (or `Alt+V` in the Preview) to toggle `Text ↔ HEX`.
  - In the `F3` viewer press **`E`** to edit bytes: type `0-9`, `a-f` (`E` is a digit then; `H` leaves the hex mode), undo with `Ctrl+Z`, save with
    `Ctrl+S`. The arrows, `PgUp`/`PgDn` and `Home`/`End` move the cursor. A file from an archive or a server is
    only a copy in the viewer and is not edited there.
- **Image viewing**:
  - Formats (own C23 decoders, no external libraries): **PNG**, **JPEG**, **GIF**, **BMP**,
    **PPM/PNM**, **TGA**, **QOI**.
  - The terminal graphics protocol is chosen automatically: **Kitty Graphics** (`kitty`, `WezTerm`,
    `Ghostty`), **Sixel** (`Foot`, `Konsole`, `XTerm`, `mlterm`), **2×2 quadrant blocks** everywhere
    else, or **Braille (`B`)**.
  - Controls in `F3`: `+`/`=` and `-`/`_` (25%–800%), `1` (100%), `0`/`f` (fit), arrows/`PgUp`/`PgDn`
    (pan), `O` (open externally). Force a protocol with `DUOP_IMG_MODE` (`kitty`, `sixel`,
    `halfblock`, `blocks`/`quad`).
- **Scrolling the Preview pane**: the wheel, or **`Alt+↑` / `Alt+↓`** from the keyboard.

---

## 6. Archives, disk usage, and comparison

- **Archive VFS**: press `Enter` on `.tar`, `.tar.gz`/`.tgz`, `.tar.zst`/`.tzst`, `.tar.xz`/`.txz`,
  `.tar.bz2`/`.tbz2`, `.tar.lzma`/`.tlz`, `.zip`/ZIP64, `.cpio` (and `.cpio.*`), `.rpm`, `.ar`/`.a`/
  `.deb`, `.7z` (read-only), or `.iso` (ISO 9660 with Rock Ridge / Joliet) to browse the archive as
  an ordinary folder and open files with `F3` (streamed, CRC-32-verified). The archive size, entry
  count, and entry size are unlimited (the archive is memory-mapped; a compressed `.tar.*` is
  decompressed once into a nameless temporary file in a background process). Long names (ustar/GNU/
  PAX), UTF-8 and CP437 zip names, and symlinks/special files (shown but not created) are supported.
  The type is decided by **content**, not by extension. Zip-based files (`.docx`, `.xlsx`, `.odt`,
  `.epub`, `.jar`, `.apk`, `.whl`, …) open the same way. **An archive inside an archive** (a
  `.tar.gz` in a `.zip`, `data.tar.xz` in a `.deb`) opens on `Enter` too, up to two levels deep.
  Single `.gz`, `.lzma`, `.bz2`, `.xz`, and `.zst` files open as a one-entry archive.
- **Servers, containers, in-pane search**: press `Ctrl+G` and type `sftp://host/path` (needs only
  the system `ssh`; if the server asks for a password or host-key confirmation, Duop offers a login
  and hands the terminal to `ssh`). With the `duop-vfs-docker`, `duop-vfs-rclone`, and
  `duop-vfs-search` packages you can also type `docker://`, `rclone://` (S3, WebDAV, SMB, FTP,
  clouds) or `search://text` (see [EXTENSIONS_GUIDE.md](EXTENSIONS_GUIDE.md)). While a server
  answers, Duop keeps working; `Esc` cancels, `Ctrl+R` re-requests the directory.
- **Changes on a server**: in an `sftp://` pane `F5`, `F6`, `F7`, `F8`, `Ctrl+N`, `F2`, and `Alt+A`
  work. Copy to a server, from it, and between two servers, with progress, pause, queue, and conflict
  questions. A file is written under a temporary name and gets its real name only when complete.
  There is no trash on a server: `Delete` asks and removes for good. `F4` downloads a file, opens it
  in the editor, and saves it back after changes.
- **Changes in a container**: in a `docker://` pane `F4`–`F8`, `Ctrl+N`, and `F2` work if the
  container is running and has `sh`. `rclone://` stores use the same keys.
- **Extracting**: `F5` in an archive pane (on `..` the whole folder), `Alt+F9` on an archive file
  (the whole archive; a multi-root archive gets a `<name>/` subfolder so a "tarbomb" does not litter
  the folder). Runs in a background process with a progress dialog (`Esc`/`b` background, `c` cancel);
  name clashes get the Overwrite / Skip / Rename dialog. Safety: paths with `..`, devices/FIFOs,
  symlinks that point outside, and hard links to foreign files are not created; each file is written
  to a temporary `.duop-part-…`, verified by CRC-32/size, and only then given its name; setuid/setgid
  are stripped, `umask` is applied, modification times are restored.
- **Archive preview (`F9`)**: the preview pane on an archive file shows its contents without opening
  it: an info line (`ZIP · files: 1234 · dirs: 56 · 12.3 M → 56.0 M (4.5×)`), a facts line, a zip
  comment, and the entries by name with sizes.
- **Archive properties (`Alt+I`)**: the "File Info" dialog on an archive file adds a "Format" line
  (the same info line as the `F9` preview) and a facts line.
- **Encrypted zip**: both ciphers are read — the traditional one (ZipCrypto) and WinZip AES-128/192/
  256. Viewing, comparing, entering a nested archive, extracting, and testing ask for the password
  when needed; nothing is written until the password is correct. Duop cannot create or change
  encrypted archives.
- **Encrypted 7z (AES-256)**: an archive with readable names opens without a password; the password
  is needed only for content. If the names are encrypted too (`-mhe=on`), the password is asked on
  entry.
- **Creating archives**: `Alt+F5` packs the marked files and directories (or the item under the
  cursor) into `.tar.zst`/`.tzst`, `.tar`, `.tar.gz`/`.tgz`, or `.zip` (the extension in the dialog
  chooses the format). The dialog also has a **compression level** row (none / fast / normal / best)
  and a **"Do not pack"** row (space-, comma-, or semicolon-separated patterns, as in
  `tar --exclude`). The write is safe: the archive is written to `.<name>.duop-part-N` beside it,
  `fsync`ed, and only then `rename`d without replacing — an existing archive is never overwritten.
- **Changing an archive**: in an archive pane `F8` deletes the marked entries (after confirmation),
  `F6` renames the entry under the cursor, and `F5` from a real folder towards the archive pane adds
  the marked files and directories into the open archive folder. `.tar`, `.tar.gz`, `.tar.zst`, and
  `.zip` can be changed: the archive is rewritten in the background into a temporary neighbour and
  swapped in atomically only when the old file is still the same.
- **Testing an archive (`Alt+Shift+F9`)**: full decode of every entry with checksum verification,
  writing nothing to disk.
- **Disk usage (`Alt+D`)**: recursively counts the space each subdirectory really occupies on disk
  (like `du`), sorts descending, and draws fill bars. Pseudo-filesystems, FUSE, `squashfs`,
  `overlay`, and network filesystems are not descended into; `tmpfs` is counted. A scan longer than
  0.3 s (`DUOP_DU_PROGRESS_MS`) shows a progress window; `Esc` cancels. `Ctrl+R` measures again.
- **Folder sync (`Alt+Y`)**: compares the two panes' folders (local or on a server) and shows a list
  of actions first; nothing changes until you press `Enter`. `←`/`→` set a row's direction, `Space`
  skips, `Del` deletes, `M` changes the direction of all rows, `C` compares by content.
- **Directory diff (`Alt+=`)**: highlights files that differ or are missing between the two panes.
- **Compare two files (`Ctrl+K` → "Compare: files under the pane cursors")**: shows the left pane's
  file on the left and the right pane's on the right with line numbers; `~` a changed line, `-` only
  on the left, `+` only on the right; `N` / `P` jump between differences.
- **Who holds a file (`Alt+O`, also in the `Ctrl+K` palette)**: shows the PID, program name, and
  access (reads, writes, locks, maps, executes, has the cwd here). `T` sends `SIGTERM` to the chosen
  program after `Enter` (through `pidfd`, so it cannot hit a reused PID; needs kernel 5.3+).

---

## 7. Terminal, user menu, and Git

- **Embedded terminal (``Ctrl+` ``)**: an interactive PTY pane inside Duop, synced to the active pane's
  working directory: the `cd` is sent only when the shell waits with an empty line. While a program runs or a
  command is half typed, the terminal stays in its folder. After `exit`, `Enter` or opening the panel again starts
  a new shell.
- **External shell (`Ctrl+O`)**: hands the terminal to `$SHELL` (returns to Duop after `exit`).
- **Package manager (`Alt+K`)**: install, verify (SHA-256), update, and run external extensions
  (`tool`), language packs (`lang`), and layouts (`layout`) — see
  [EXTENSIONS_GUIDE.md](EXTENSIONS_GUIDE.md).
- **User menu (`Alt+U`)**: quick launch of user-defined commands and installed extensions.
- **Macros in commands** (user menu, open rules): `%f` the current file's name, `%p` its full path,
  `%d` / `%D` the active / opposite pane's folder, `%F` (or `%s`) all marked files (or the current
  one), `%%` a literal `%`. Values are quoted so a filename with spaces, quotes, `$(…)`, or `;`
  cannot change the command.
- **Git integration**: the pane header shows the current branch and the files show statuses
  (`M`, `A`, `?`). `git status` is run in isolation (`core.fsmonitor` off, stdin `/dev/null`, 2.5 s
  limit; a slower repository is left alone until the restart, the others are not affected), fetches
  nothing, and runs only for trusted repositories: `.git` has to be a real, complete directory, and
  `config` and `config.worktree` must name no `[filter]`, `[include]` or partial clone, which can
  start programs. A repository with a shared or incomplete `.git` (a `git worktree`, a submodule)
  therefore shows no branch and no marks, and a folder from elsewhere is safe to open.

---

## 8. Languages, themes, and keyboard layouts

- **Themes (`Alt+T`)**: `Tokyo Night`, `Catppuccin`, `Emerald` (24-bit TrueColor).
- **Languages (`Alt+L`)**: English is built in; other languages load from `lang/*.lang` (Ukrainian
  ships as `lang/uk.lang`). Extra packs go in `~/.config/duop/lang/<id>.lang` or a path in
  `DUOP_LANGS`.
- **Keyboard layouts**: `layouts/uk.layout` maps `ЙЦУКЕН` to the Latin keys for all hotkeys (text
  typed into input fields is not changed). Custom layouts go in `~/.config/duop/layouts/<name>.layout`
  or `DUOP_LAYOUTS`, with no rebuild.
- **Verify-copy (`verify_copy = on` in `duoprc`, off by default)**: every copied file (copy and
  cross-filesystem move) is read back and its SHA-256 compared to the source before it gets its name.
  A copy that differs is not kept.
- **Operation log**: every item a background process copied, moved, or deleted, and every archive
  unpacked, tested, or created, is appended to `$XDG_STATE_HOME/duop/ops.log` (or
  `~/.local/state/duop/ops.log`). View it with `F3`.
- **Your own keys**: `bind <key> <command>` and `keymap = mc | vim | <own file>` in `duoprc`; the
  command names are in [HOTKEYS.md](HOTKEYS.md) §7. `duop --check-config` reports what is wrong.
- **Archive limits in `duoprc`**: `arc_open_max_mb = 1024` — how many MiB a compressed archive may
  unpack to for browsing (a larger one is unpacked with `Alt+F9`); `arc_mem_limit_mb = 0` — the
  largest `xz` dictionary and `zstd` window in MiB (0: 256 for xz, 128 for zstd);
  `arc_bomb_ratio = 1000` — how many times larger than the archive its contents may be (above 1 GiB)
  before unpacking is refused.
- **Configuration**: every setting of `~/.config/duop/duoprc` is in §9.

---

## 9. Settings (`duoprc`)

Duop reads `~/.config/duop/duoprc` when it starts (to be exact, the first of `DUOP_CONFIG`,
`$XDG_CONFIG_HOME/duop/duoprc`, `~/.config/duop/duoprc`). The file is optional. One line is one
setting; lines that start with `#` or `;` are comments.

```text
# Looks
theme = catppuccin
color accent #ffb454
sort = mtime
show_hidden = off

# Work
editor = internal
verify_copy = on
parallel_jobs = 2
wrap_lines = on

# What Enter opens files with
open pdf xdg-open %p
open .mp4 mpv %p

# Your own menu, Alt+U
menu "Space taken" du -sh %F | less

# Keys
keymap = mc
bind Alt+N parent
```

| Setting | Values | Default |
| :-- | :-- | :-- |
| `theme` | `tokyo`, `catppuccin`, `emerald` (or `0`, `1`, `2`) | `tokyo` |
| `color <field> #RRGGBB` | your colour instead of the theme's | — |
| `lang` | interface language: `en`, `uk`, or the `<id>` of your own pack | from `LC_ALL` / `LC_MESSAGES` / `LANG` |
| `sort` | `name`, `size`, `mtime`, `ext` | `name` |
| `show_hidden` | `on` / `off` — dotfiles | `on` |
| `editor` | `internal` — the built-in editor, `external` — `$EDITOR` or `vi` | `$EDITOR` if it is set, else the built-in one |
| `wrap_lines` | `on` / `off` — the `F3` viewer starts with long lines wrapped | `off` |
| `verify_copy` | `on` / `off` — compare every copy by SHA-256 | `off` |
| `parallel_jobs` | `1`…`4` — how many jobs run at the same time | `3` |
| `arc_open_max_mb`, `arc_mem_limit_mb`, `arc_bomb_ratio` | archive limits, §8 | `1024`, `0`, `1000` |
| `open <extension> <command>` | what `Enter` opens files of this extension with; up to 32 rules | the `F3` viewer |
| `menu "<label>" <command>` | an entry of the user menu (`Alt+U`); up to 24 | — |
| `keymap` | `default`, `mc`, `vim`, or the name of your own profile | `default` |
| `bind <key> <command>` | your own key, see Appendix A | — |

- The macros `%f`, `%p`, `%d`, `%D`, `%F`, `%%` (§7) work in `open` and `menu` commands. The command
  runs in the folder of the active pane. Put a label with spaces in quotes.
- **Fields of `color`**: `bg` `surface` `surface_alt` `header_bg` `header_fg` `accent` `accent_fg`
  `border_active` `border_inactive` `text` `muted` `dir_fg` `exec_fg` `link_fg` `hidden_fg`
  `selected_fg` `selected_bg` `cursor_active_bg` `cursor_inactive_bg` `badge_bg` `badge_hover_bg`
  `badge_fg` `dialog_bg` `dialog_border` `ok_fg` `warn_fg` `err_fg` `scroll_track` `scroll_thumb`.
  Your colours apply in every theme.
- **Check**: `duop --check-config` names the line and the reason of every mistake (exit status 1 if
  there are any). A wrong line is skipped, the rest applies.
- The file is applied in full up to 1 MiB; a larger one is cut at the last complete line, and the
  status bar says so.

### Environment variables

| Variable | What it sets |
| :-- | :-- |
| `DUOP_CONFIG` | another settings file |
| `DUOP_LANGS`, `DUOP_LAYOUTS`, `DUOP_KEYMAPS` | folders with languages, layouts and key profiles (separated by `:`), instead of the usual ones |
| `DUOP_IMG_MODE` | how images are shown: `kitty`, `sixel`, `halfblock`, `blocks` |
| `DUOP_DU_PROGRESS_MS` | after how many milliseconds `Alt+D` shows its progress window (300 by default) |
| `DUOP_PKG_DIR`, `DUOP_PKG_REGISTRY`, `DUOP_PKG_REGISTRY_KEY` | the package folder, the registry and its key ([EXTENSIONS_GUIDE.md](EXTENSIONS_GUIDE.md)) |
| `EDITOR`, `SHELL` | the external editor (`F4`) and the shell (`Ctrl+O`, the embedded terminal) |
| `TMPDIR` | where compressed archives are unpacked for browsing |

---

## 10. Files from elsewhere

- **Decoding without rights**: pictures, compressed text and archives (listing, viewing, unpacking,
  testing, changing, `duop x|t|l`, packages) are taken apart by a separate process. It can read that
  one file and answer; it cannot open another one, change anything on the disk, start a program or
  reach the network (seccomp, and Landlock from Linux 5.13). On a kernel without them it is just a
  separate process. If a decoder crashes on one member of an archive, the rest is unpacked.
- **Names**: control characters of a name never reach the terminal, and signs that turn the direction
  of the text or take no room are not drawn (`duop l` and `duop x` print `?` for them), so
  `photo_<sign>gpj.exe` cannot pass for a picture.
- **Links from an archive** cannot lead out of the folder you unpack into, not even through one another.
- **Git repositories** from elsewhere start no programs when you open their folders (§7).
- **Not covered**: preview programs that you install as a package or name in `open` run with your rights.

---

## Appendix A — Keyboard reference

### Function keys (`F1`–`F10`)

| Key | Action |
| :-- | :-- |
| `F1` | Help / instruction and program info |
| `F2` | Rename the file or directory under the cursor |
| `F3` | View a file (text / hex / image) |
| `F4` | Edit a file (built-in editor or `$EDITOR`) |
| `F5` | Copy; in an archive pane — unpack; from a real folder towards an archive pane — add to the archive |
| `F6` | Move; in an archive pane — rename the entry |
| `F7` | Make a directory |
| `F8` | Delete for good, after a confirmation; in an archive pane — delete from the archive |
| `Delete` | Move to the trash (`Ctrl+Z` restores); on a server it asks and deletes for good |
| `F9` | Toggle the live Preview pane |
| `F10` | Quit |

### Navigation and panes

| Key | Action |
| :-- | :-- |
| `↑`/`k`, `↓`/`j` | Move the cursor |
| `PgUp` / `PgDn` | Scroll one page |
| `Home`/`g`, `End`/`G` | First / last entry |
| `Enter` | Open a directory or archive |
| `Backspace` | Parent directory (`..`) |
| `~` | Home directory (`$HOME`) |
| `Tab` / `Shift+Tab` | Switch the active pane |
| `Ctrl+T` / `Ctrl+W` | New / close tab |
| `Ctrl+PgDn` / `Ctrl+PgUp` | Next / previous tab (wraps) |
| `Ctrl+S` | Cycle the sort column (Name → Size → Modified → extension) |
| `Alt+R` | Reverse the sort order |
| `Ctrl+Y` | Copy the current entry's full path (OSC 52) |
| `Alt+↑` / `Alt+↓` | Scroll the Preview pane |
| `Alt+←` / `Alt+→` | Directory history: back / forward |
| `Esc` | Cancel a load / provider request, or clear the filter |

### Selection and search

| Key | Action |
| :-- | :-- |
| `Space` / `Insert` | Mark / unmark the file under the cursor |
| `*` / `Ctrl+A` | Mark / unmark all files |
| `/` | Live filename filter |
| `.` / `Ctrl+H` | Show / hide dotfiles |
| `z` | Frecency jump |
| `Ctrl+F` | Recursive search / grep |
| `Ctrl+K` | Command palette |
| `Alt+P` | Fuzzy finder |

### Tabs, UI, and tools

| Key | Action |
| :-- | :-- |
| `Ctrl+G` / `Ctrl+D` | Go to path / Bookmarks |
| `Ctrl+N` / `Ctrl+R` / `Ctrl+Z` | New file / Refresh / Undo |
| `Ctrl+O` / ``Ctrl+` `` / `Ctrl+P` | External `$SHELL` / Embedded terminal / Preview |
| `Ctrl+Q` / `Ctrl+C` / `q` | Quit |
| `Alt+T` / `Alt+L` / `Alt+V` | Cycle Theme / Language / Preview mode |
| `Alt+D` / `Alt+=` / `Alt+Y` | Disk Usage / Dir Diff / Sync |
| `Alt+B` / `Alt+O` | Bulk Rename / Who holds the file |
| `Alt+U` / `Alt+J` / `Alt+K` | User Menu / Tasks / Package Manager |
| `Alt+A` / `Alt+I` | chmod / File Info |
| `Alt+S` / `Alt+H` | Create symlink / hardlink |
| `Alt+X` / `Alt+Z` / `Alt+Shift+X` | Drop Stack: add/remove / show / empty |
| `Alt+F5` / `Alt+F9` / `Alt+Shift+F9` | Pack / Unpack / Test an archive |

### Viewer (`F3`)

| Key | Action |
| :-- | :-- |
| `↑`/`k`, `↓`/`j` | Scroll one line |
| `PgUp`, `PgDn` / `Space` | Scroll one page |
| `Home` / `End` | Start / end of the file |
| `←` / `→` | Long lines: half a window to the left / right |
| `W` | Wrap long lines on / off (`wrap_lines = on` in `duoprc`: on from the start) |
| `H` | Toggle `Text ↔ Hex` |
| `/` / `&` | Filter lines by a regular expression (`!` inverts) |
| `L` | Warnings and errors → errors only → everything |
| `Z` | Compressed file: decompressed text ↔ raw bytes |
| `F` | Follow a growing file (text mode) |
| `E` | Start byte editing (hex; then `E` is a digit) — `0-9`/`a-f`, arrows and pages move, `Ctrl+Z` undo, `Ctrl+S` save |
| `Esc` / `q` / `F3` / `F10` | Close the viewer |
| Image: `+`/`-`, `1`, `0`/`f`, arrows, `B`, `O` | Zoom, 100%, fit, pan, Braille, open externally |

### Editor (`F4`)

| Key | Action |
| :-- | :-- |
| `Ctrl+S` / `F2` | Save |
| `Esc` / `F10` / `Ctrl+Q` | Close (asks if there are unsaved changes) |
| `Ctrl+Z` / `Ctrl+Y` | Undo / redo |
| `Ctrl+F` / `F7`, then `F3` / `Shift+F3` | Find, next / previous |
| `Ctrl+R` / `F4` | Replace (`Enter` yes, `N` next, `A` all, `Esc` stop) |
| `Ctrl+G` | Go to line |
| `Shift`+arrows, mouse | Select; `Ctrl+A` all |
| `Ctrl+C` / `Ctrl+X` / `Ctrl+V` | Copy / cut / paste (whole line without a selection) |
| `Ctrl+K` | Delete the line |
| `Ctrl+←`/`Ctrl+→`, `Ctrl+Home`/`Ctrl+End` | By word, to start / end of file |

### Custom keys (`bind`) and profiles (`keymap`)

In `~/.config/duop/duoprc`:

```text
keymap = vim              # or mc, default, or the name of your own file
bind Ctrl+Y   copy
bind Shift+F6 rename
bind Alt+N    parent
bind Q        none        # turn a key off
```

`bind` gives a key a command; its usual key keeps working until you give it something else or `none`.
The command names are listed in [HOTKEYS.md](HOTKEYS.md) §7 (including `sort`, `sort_rev`,
`copy_path`, `tab_next`, `tab_prev`, `preview_up`, `preview_down`). `mc` and `vim` profiles are built
in. `duop --check-config` reports the line and reason of any mistake.

---

**Author**: Kostiantyn Nedbailo · **License**: MIT.
Full key reference: [HOTKEYS.md](HOTKEYS.md). Extensions: [EXTENSIONS_GUIDE.md](EXTENSIONS_GUIDE.md).
