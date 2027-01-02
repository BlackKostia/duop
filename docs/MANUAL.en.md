# Duop — User Manual

**Duop** is a dual-pane file manager for the Linux terminal (`x86_64` and `aarch64`). It is a single static file (645 KiB on `x86_64`, 769 KiB on `aarch64`) that needs neither `libc` nor any other library. It copies and moves files, shows and edits them, opens archives as folders, works with servers over `ssh`, and synchronises folders.

**How to read this manual**

- Opening Duop for the first time: start with [1. The first five minutes](#1-the-first-five-minutes).
- You have a particular task: find its example in [2. Step-by-step examples](#2-step-by-step-examples).
- You need the details: sections 3–14 describe every feature in full.
- Something went wrong: see [15. Troubleshooting](#15-troubleshooting).

**Conventions.** `F5` is a key. `Alt+B` means: press `B` while holding `Alt`. `Ctrl+K` → "Compare" means: press the keys, then pick the entry. Capital letters in key names do not mean `Shift`: `Alt+B` is pressed without it. Replace the WORDS IN CAPITALS in commands with your own.

## Contents

| Start and examples | Reference | Help |
| :-- | :-- | :-- |
| [1. The first five minutes](#1-the-first-five-minutes) | [3. Screen and mouse](#3-screen-and-mouse) | [15. Troubleshooting](#15-troubleshooting) |
| [2. Step-by-step examples](#2-step-by-step-examples) | [4. Navigation, tabs, and search](#4-navigation-tabs-and-search) | [16. Frequently asked questions](#16-frequently-asked-questions) |
| | [5. File operations](#5-file-operations) | [Appendix A. Keyboard reference](#appendix-a-keyboard-reference) |
| | [6. Viewer and editor](#6-viewer-and-editor) | |
| | [7. Archives](#7-archives) | |
| | [8. Servers and containers](#8-servers-and-containers) | |
| | [9. Synchronising, comparing, disk usage](#9-synchronising-comparing-disk-usage) | |
| | [10. Terminal, your own menu, and Git](#10-terminal-your-own-menu-and-git) | |
| | [11. Languages, themes, and layouts](#11-languages-themes-and-layouts) | |
| | [12. Settings (`duoprc`)](#12-settings-duoprc) | |
| | [13. Command line](#13-command-line) | |
| | [14. Files from elsewhere](#14-files-from-elsewhere) | |

---

## 1. The first five minutes

### Install and start

```bash
curl -fsSL https://raw.githubusercontent.com/BlackKostia/duop/main/scripts/install.sh | bash
duop ~/Documents /media/stick
```

The first command downloads the ready program and verifies its checksum. Other ways (packages, building from source) are in the [README](../README.md#installation). The second command opens two folders side by side. Without arguments, `duop` opens the current folder.

### What is on the screen

![The main window: two panes, the status line, and the keys F1–F10](media/manual/en-main.svg)

There are two panes, left and right, each with its own folder. The pane with the bright border is **active**: the cursor moves in it, and files are taken from it. The other pane is the **destination** for copying and moving. The bottom line names the keys `F1`–`F10`; you can also click them.

### Ten keys that are enough to begin with

| Key | What it does |
| :-- | :-- |
| `↑` `↓` | move the cursor |
| `Enter` | enter a folder or an archive, open a file |
| `Backspace` | go up one level |
| `Tab` | go to the other pane |
| `Space` | mark a file; the next action then applies to all marked files |
| `F3` / `F4` | view / edit |
| `F5` / `F6` | copy / move to the other pane |
| `Delete` | move to the trash |
| `Ctrl+Z` | undo the last action |
| `F1` / `F10` | help / quit |

### Try it

1. Start `duop` and go to any folder: `↓`, `Enter`. `Backspace` takes you back.
2. Press `Tab` and, in the other pane, open the folder you want to copy to.
3. Go back (`Tab`), put the cursor on a file, press `F5`, then `Enter`. The file is copied.
4. Press `Ctrl+Z`. The copy is gone (it is in the trash), the original is where it was.

> **Forgot a key?** Press `Ctrl+K` and start typing the name of the action, for example "copy". The command palette finds it and runs it.

---

## 2. Step-by-step examples

Each example stands on its own. There are always two folders: "Documents" on the left and "Stick" on the right.

### 2.1. Copy a few files to a USB stick

1. Open "Documents" on the left and "Stick" on the right. The left pane has to be active (`Tab`).
2. Mark the files you need with `Space`. A marked file gets a `✓`, and the bottom of the pane shows how many are marked and their size.
3. Press `F5`. The path of the other pane is already filled in.

   ![The copy window: two files are marked, the destination is filled in](media/manual/en-copy.svg)

4. `Enter` starts it.

Large copies show a progress window. `Esc` hides it and the copy goes on in the background while you work; `Space` pauses, `c` cancels. `Alt+J` brings the window back.

**If such a file is already there**, Duop asks:

![The "File Conflict" window: overwrite, skip, or rename](media/manual/en-conflict.svg)

| Key | What happens |
| :-- | :-- |
| `o` | **Overwrite**: the new file takes the old one's place once it is copied completely |
| `s` | **Skip**: the old file stays |
| `r` | **Rename**: the new copy gets a number, for example `report_1.txt` |
| `a` | first tick "For all", so that the answer applies to the remaining files |
| `Esc` | stop copying |

> `Ctrl+Z` does not bring an overwritten file back. When in doubt, choose Rename.

### 2.2. Move files, then change your mind

1. Mark the files and press `F6`, then `Enter`.
2. Changed your mind? Press `Ctrl+Z`. The files return to their old place, even if you have edited them since.
3. Another `Ctrl+Z` undoes the action before. Duop remembers the last 16 actions until you quit.

### 2.3. Delete: to the trash or for good

| | `Delete` | `F8` |
| :-- | :-- | :-- |
| Where to | the trash | gone for good |
| Asks | no | yes |
| `Ctrl+Z` restores | yes, everything marked at once | no |
| On a server, in a container, and in an archive | there is no trash: asks, then deletes for good | asks, then deletes for good |

The trash is shared with other programs: what you delete in Duop appears in your desktop's trash.

### 2.4. Find a file when you remember only a word in it

**Task:** find the text files that mention "budget".

1. Open the folder to start from and press `Ctrl+F`.
2. Type `*.txt` as the name mask, press `Tab`, and type `budget` as the content.

   ![The search window with the mask *.txt and the word "budget"](media/manual/en-search.svg)

3. `Enter`. The pane shows what was found, subfolders included.

   ![The result: three files found](media/manual/en-found.svg)

4. `F3` shows a file, `Enter` goes to it in its own folder, and `F5`, `F6`, and `Delete` work right in the list. `Backspace` leaves it.

| You are looking for | Name mask | Content |
| :-- | :-- | :-- |
| all JPEG photos | `*.jpg` | empty |
| files with "contract" in the name | `contract` | empty |
| Python files with `import requests` | `*.py` | `import requests` |
| `report1.txt`, `report2.txt`, but not `report10.txt` | `report?.txt` | empty |

`*` stands for any characters, `?` for one character. Upper and lower case are the same.

**You remember only a piece of the name?** `Alt+P` searches loosely: `rpdec` finds `report-december.txt`. **The file is in this very folder?** Press `/` and type a part of its name: only such files stay in the list. **You know how the name begins?** `Alt+F` and the first letters: the cursor goes to that file, and the list stays as it is.

### 2.5. Rename a hundred photos

**Task:** turn `IMG_4101.jpg`, `IMG_4102.jpg`… into `Carpathians-1.jpg`, `Carpathians-2.jpg`…

1. Open the folder with the photos and press `*` to mark everything.
2. Press `Alt+B` and type `Carpathians-{n}.{ext}` as the template.

   ![Bulk rename: the old and new names are listed under the fields](media/manual/en-rename.svg)

3. Check the list: you see the new names before anything changes. `Enter` renames.
4. Not what you wanted? `Ctrl+Z` brings all the old names back.

| Task | Template | Find | Replace | Before → after |
| :-- | :-- | :-- | :-- | :-- |
| number them | `Carpathians-{n}.{ext}` | | | `IMG_4101.jpg` → `Carpathians-1.jpg` |
| put a date in front | `2026-08-{name}.{ext}` | | | `plan.md` → `2026-08-plan.md` |
| replace spaces | | a space | `_` | `my report.txt` → `my_report.txt` |
| remove a word | | `-copy` | | `plan-copy.md` → `plan.md` |

`{n}` is a number from 1, `{name}` the name without its extension, `{ext}` the extension. If a new name is already taken, the file keeps its old one and Duop says how many there are.

### 2.6. Find an error in a log

1. Put the cursor on a log, for example `server.log`, and press `F3`. A compressed `server.log.2.gz` opens the same way.
2. Press `/` and type `error|failed`. The sign `|` means "or".

   ![The viewer: two lines with errors are left, with their own line numbers](media/manual/en-log.svg)

3. Press `Enter` to keep the filter and scroll until the line you need is at the top.
4. `Esc` removes the filter and the text stays at the same place. Now you see what happened before the error and after it.

| Key | What for |
| :-- | :-- |
| `L` | only warnings and errors, again: only errors, again: everything |
| `F` | follow: new lines appear by themselves, as in `tail -F` |
| `W` | wrap long lines |

| Expression | What stays |
| :-- | :-- |
| `timeout` | lines with the word timeout, in any case |
| `!debug` | all lines **except** those with debug |
| `^2026-12-24 1[0-2]:` | records of 24 December from 10:00 to 12:59 |
| `\b50\d\b` | answers of a web server with the codes 500–509 |

### 2.7. Look into an archive, take a file out, pack a folder

- **Look inside:** put the cursor on the archive and press `Enter`. It opens as a folder; `F3` shows its files.
- **Take one file out:** put the cursor on it in the archive and press `F5`. It appears in the other pane.
- **Unpack everything:** put the cursor on the archive in an ordinary folder and press `Alt+F9`. If it holds many files without a common folder, Duop makes one for them.
- **Pack:** mark the files and press `Alt+F5`.

  ![The pack window: the archive's name, compression, what to leave out](media/manual/en-pack.svg)

The extension of the name chooses the format. Write `.zip` if the archive will be opened on Windows, or leave `.tar.zst`: it is fast and compresses well. In "Leave out", list what is not needed, for example `*.o .git node_modules`.

### 2.8. A backup on a USB stick: synchronising

1. Open your working folder on the left and the folder on the stick on the right. Press `Alt+Y`.
2. Duop compares them and shows what it is going to do. **Nothing has changed yet.**

   ![The list of actions: what is copied, from where, and where to](media/manual/en-sync.svg)

3. Check the direction. For a backup, press `M` until the top says "To the right". The direction "To the right, and delete there what is not on the left" makes an exact copy, but removes from the stick whatever you do not have.
4. A single row can be changed: `←` `→` set the direction, `Space` skips, `Del` deletes.
5. `Enter` runs it. If something will be replaced or deleted, Duop asks for another `Enter`.

Next time only what has changed is copied. A folder on your computer and one on a server are synchronised the same way.

### 2.9. Work with a server

There are two ways. Both use your own `ssh` program, its keys, and `~/.ssh/config`.

**The server's files in a Duop pane.** Good for exchanging files.

1. Press `Ctrl+G` and type `sftp://user@server/var/www`.
2. If the server wants a password, agree to log in: `ssh` itself asks for it in the terminal.
3. Copy with `F5`, edit with `F4`: after saving, the file goes back to the server.

**Duop on the server itself.** Good for big logs and folders: nothing but the screen goes over the network.

```bash
duop ssh user@server /var/log
```

Nothing has to be installed on the server. Details are in section [8](#8-servers-and-containers).

### 2.10. See what fills the disk

1. Open a folder, for example your home (`~`), and press `Alt+D`.

   ![Disk usage: folders by size, with bars](media/manual/en-disk.svg)

2. The largest is at the top. `Enter` goes into a folder, `Delete` moves what you do not need to the trash. The trash takes room too: it is freed once you empty it.
3. `Alt+D` again brings the ordinary list back.

### 2.11. Compare two versions of a file

1. Put the cursor on the old version on the left and on the new one on the right.
2. Press `Ctrl+K`, type "compare", and pick "Compare: Files under Both Cursors".
3. `N` and `P` go to the next and the previous difference. `~` is a changed line, `-` is only on the left, `+` only on the right.

To see how two **folders** differ, press `Alt+=`.

### 2.12. Fix a text file

![The built-in editor; its keys are named at the bottom](media/manual/en-editor.svg)

1. `F4` on a file opens the editor. `Ctrl+N` creates a new file.
2. `Ctrl+F` finds, `F3` finds the next one. `Ctrl+R` replaces: type what and with what, then answer each place with `Enter` (yes), `N` (next), or `A` (all to the end).
3. `Ctrl+S` saves, `Esc` closes.

If another program opens, the variable `EDITOR` is set. To always use the built-in editor, add the line `editor = internal` to `duoprc`.

### 2.13. Gather files from different folders

**Task:** copy a few files from each of three folders to the stick.

1. In each folder, mark what you need and press `Alt+X`. The status line shows `[Stack: N]`.
2. Press `Alt+Z`: the pane shows everything you gathered.
3. Mark everything (`*`) and press `F5`. `F6`, `F8`, and `Alt+F5` work the same way.
4. `Alt+Shift+X` empties the stack. The files themselves are not touched.

### 2.14. Your own programs, menu, and keys

Create the file `~/.config/duop/duoprc`:

```text
# Enter on a PDF opens the document viewer
open pdf xdg-open %p

# Alt+U, the entry "Permissions 644 for the marked"
menu "Permissions 644 for the marked" chmod 644 %F

# Ctrl+E edits a file
bind Ctrl+E edit
```

Check it with `duop --check-config`: it names the line and the reason of every mistake. The settings apply from the next start. The full list is in section [12](#12-settings-duoprc).

---

## 3. Screen and mouse

| Part of the screen | What it shows |
| :-- | :-- |
| **Top line** | buttons: the mode "Dual" / "Preview", theme (`Alt+T`), hidden files ("Dot:ON / OFF", `.`), language (`Alt+L`), help (`F1`), quit (`F10`) |
| **Panes** | tabs, the path, the Git branch, the columns Name, Size, Modified, and Permissions (a narrow window does not show them all), a scroll bar, totals of marked and of all files |
| **Preview** (`F9` or `Ctrl+P`) | in place of the inactive pane, the contents of the file under the cursor: text, a picture, the list of an archive, facts about an ELF64 program, or bytes |
| **Status line** | size, permissions, and time of the file, the target of a link, messages about what was done and errors |
| **Bottom line** | `F1`–`F10`; you can click them |

**Mouse.** Everything is available from the keyboard too, but with the mouse you can:

| Action | Result |
| :-- | :-- |
| click | pick a file, make the pane active, press a button |
| click a column header | sort by it; Permissions sorts by extension |
| double click | enter a folder or an archive, open a file |
| drag a file to the other pane | open the copy window |
| right click (or `Alt+M`) | a menu: view, copy, move, copy the path, delete for good (after a confirmation) |
| turn the wheel | scroll a list, a text, a picture |

To select text on the screen with the terminal itself, hold `Shift` in most terminals.

**To turn the mouse off,** add the line `mouse = off` to `duoprc` and start Duop again. Duop then ignores clicks and movements, and you select text with the terminal without `Shift`. Some terminals turn the wheel into `↑` `↓` themselves, so it still moves the cursor there; that is switched off in the settings of the terminal.

---

## 4. Navigation, tabs, and search

### Moving around

| Key | Action |
| :-- | :-- |
| `↑` `↓` or `k` `j`, `PgUp` `PgDn`, `Home` `End` or `g` `G` | move the cursor |
| `Enter` / `Backspace` | enter / go up one level |
| `~` | the home folder |
| `Tab` | the other pane |
| `Ctrl+U` | the panes change places, each with its tabs, marks, and filter; the active one stays active |
| `Alt+←` / `Alt+→` | back / forward through the folders you visited, as in a browser |
| `Ctrl+G` | type a path: `/etc`, `~/Photos`, or `sftp://server/` |
| `Ctrl+D` | bookmarks: `Enter` goes there, `a` adds the current folder, `d` removes one |
| `z` | folders you visit often and lately |
| `Ctrl+Y` | copy the full path of the file to the clipboard (the terminal has to support OSC 52) |

### Tabs

`Ctrl+T` opens a tab in the active pane, `Ctrl+W` closes it. `Ctrl+PgDn` and `Ctrl+PgUp` go to the next and the previous one, wrapping around, and `Alt+1`…`Alt+9` straight to the tab with that number. Each tab remembers its folder, cursor, order, and filter.

### Order and hidden files

- `Ctrl+S` goes through the orders: name, size, modification time, extension. `Alt+R` reverses. The cursor stays on its file.
- `.` shows or hides the files whose names begin with a dot: in folders, on servers, and in archives. To hide them from the start, add the line `show_hidden = off` to `duoprc`.

### How to find a file

| Way | Key | Where it looks | When it is handy |
| :-- | :-- | :-- | :-- |
| Quick search | `Alt+F` | in this folder, the beginning of the name | you know the first letters of the name |
| Filter | `/` | in this folder | the file is here somewhere, there is too much to see |
| Fuzzy finder | `Alt+P` | the folder and its subfolders, up to 131,072 entries, near ones first | you remember a few letters of the name |
| Full search | `Ctrl+F` | the folder and its subfolders, names and contents | you need every match, or a word inside |

- The **quick search** shows what you type at the bottom of the pane and moves the cursor to the first name that begins with it. `Alt+F` or `↓` goes to the next such name, `↑` to the one before. A letter that no name goes on with is not taken, and the line turns red. Upper and lower case are the same, in Cyrillic too; `*` stands for any characters and `?` for one, so `*.pdf` leads to the first PDF. `Enter` opens what was found, `Esc` closes the search and leaves the cursor there. Any other key closes the search and does its own work: `F5` copies what was found at once.
- Some terminals open their own File menu on `Alt+F`. Switch that off in the settings of the terminal, or give the search another key in `duoprc`, for example `bind Ctrl+X quick_search`. It is in the palette (`Ctrl+K`) too.
- `Esc` removes the **filter**. While a big folder is still being read, `Esc` stops the reading.
- The **fuzzy finder** opens at once and reads the subfolders while you type: the names come in by themselves, the best one first, and the bottom line counts them. If you have moved to a name with the arrows, the cursor stays on it. `Enter` does not have to wait for the end, and `Esc` closes the window at any moment.
- The **full search** reads files completely and ignores case, in Cyrillic too. `Esc` stops it. The status line says how many were found and whether all are shown: up to 50,000 matches, up to 256 levels of folders. It works only in the folders of this computer. The list stays after deleting, renaming, and `Ctrl+R`; `Backspace` or `..` leaves it.

### Command palette

`Ctrl+K` opens the list of what Duop can do. Start typing a name, pick with the arrows, and press `Enter`. Each action has its key written beside it.

---

## 5. File operations

### Basic actions

| Key | Action |
| :-- | :-- |
| `Space` or `Insert` | mark or unmark a file |
| `*` or `Ctrl+A` | mark or unmark all |
| `F2` | rename |
| `F5` / `F6` | copy / move, folders with everything in them |
| `F7` / `Ctrl+N` | new folder / new empty file; a name, `/a/whole/path`, or `~/path` |
| `Delete` / `F8` | to the trash / for good |
| `Alt+A` | permissions: the digits `1`–`9` or `Space` switch the `rwx` bits, `u`, `g` and `t` setuid, setgid and sticky, `o` goes to the numbers of the owner and the group (`uid:gid`) |
| `Alt+S` / `Alt+H` | symbolic / hard link |
| `Alt+I` | details: size, inode, permissions, times, checksums |
| `Alt+O` | which program holds the file |

An action applies to the marked files, and if nothing is marked, to the file under the cursor. In `F5`, `F6`, and for links, a name without `/` means a file in the current folder of the pane.

### Background jobs

- A separate process copies, moves, and deletes, so the program does not freeze. `Alt+J` shows its window; `↑` `↓` go between jobs, and pause and cancel apply to the one shown.
- **Several jobs at once.** If they need different disks or servers, they run side by side: up to three by default, `parallel_jobs = 1..4` in `duoprc` changes that. The partitions of one disk count as one disk.
- **Queue.** A job for the same disk, or one that touches the same files, waits and starts by itself (up to 64 may wait). The status line shows how many run and how many wait.
- These always run alone: moving to a trash on another disk, changing an archive, synchronising, saving to a server, undo (`Ctrl+Z`), and root actions. Archive jobs run one at a time.

**Jobs do not stop together with Duop.** You can close Duop and the copy goes on. The next Duop finds it by itself.

| What happened | What becomes of the jobs |
| :-- | :-- |
| `F10` while something is being copied | a window with three choices, see below |
| the terminal window was closed, or `ssh` broke off | the jobs and the queue go on in the background |
| `keep_jobs = off` in `duoprc`, and the terminal was closed | the job stops and the queue is gone |
| the computer was switched off or restarted, or Duop was ended with `kill` | the job stops and the queue is gone: it is not saved to the disk |

**The `F10` window:**

![The window "Background Operation" with three choices; "Stay in Duop" is picked](media/manual/en-quit.svg)

| Choice | What happens |
| :-- | :-- |
| "Stay in Duop" | nothing; this one is already picked, so an accidental `Enter` stops nothing |
| "Quit, the jobs go on in the background" | Duop closes; the running jobs and the queue are finished without it |
| "Cancel the jobs and quit" | everything stops, a half-written file is removed |

Choose with `↑` `↓` and `Enter`, or with the mouse; `Esc` closes the window.

**Coming back to the jobs.** Start Duop again. The status line says "Background jobs from before (Alt+J): 2", and `Alt+J` shows the progress; pause and cancel work as before. If everything has ended already, Duop says once how many jobs are finished, how many failed, and why. The details are in the journal `~/.local/state/duop/ops.log`.

Example: you copy 200 GB on a server over `ssh`.

1. `F5`, `Enter`, then `Esc`: the window is hidden, the copy goes on.
2. `F10`, `↓`, `Enter`: Duop is closed, you can disconnect from the server.
3. In the evening connect again, start `duop`, and press `Alt+J`.

**What waits for you.** Without an open Duop nobody can answer a question, so the job stops at it and waits, and the next Duop asks at once:

- **a file with that name exists** — nothing is overwritten until you choose;
- **an `sftp://` server wants a password**, also after the connection broke;
- **root rights or the password of an archive are needed.**

Jobs on other disks go on meanwhile.

> **Warning: some servers stop everything when you log out.** If `systemd` is set to `KillUserProcesses=yes`, the system ends every program of your session at logout: the background jobs of Duop, and `tmux` and `screen` too. The `F10` window warns you when Duop sees this setting. The sign: you connect again, the jobs are gone, and not all files were copied. Then start Duop outside the login session:
>
> ```bash
> loginctl enable-linger                   # once: let your programs run after you log out
> systemd-run --scope --user duop          # each time, instead of duop
> ```
>
> You need both commands. If the server refuses the first one, ask its administrator. Whether the setting is on is written in the file `/etc/systemd/logind.conf`.

> **Warning: `sftp://` with a password.** If the connection breaks while Duop is closed, the job waits until you start Duop again and type the password; the interrupted file goes on from there. It cannot type the password itself, because Duop neither sees nor stores it. So for a long copy it is better to set up a key, and to check now and then that it is still running. While Duop is open, the job stops with the message "The connection ended, what has arrived is kept": repeat the same copy and it goes on.

> **To let the jobs stop together with the terminal,** as in versions before 3.14.0, add the line `keep_jobs = off` to `duoprc`. It does not change the `F10` window: there the choice is yours.

**Good to know:**

- `Ctrl+Z` undoes a job that ended after Duop was open again. What ended without it cannot be undone with `Ctrl+Z`.
- One Duop shows the jobs: if several are open, the one that found them first. `F10` in it offers the three choices again.
- A Duop started by another user, or with another state folder (`XDG_STATE_HOME`), does not see these jobs. If you update Duop in the middle of a copy, the jobs are finished too, but the new version does not show them.
- In `tmux` everything works as before: there Duop is not closed at all.

**If a copy was cut off,** the files already copied are whole. Press `F5` again and, when asked about a conflict, press `a` ("For all") and `s` (Skip): only what is missing is copied. Skip does not compare contents, so files changed since then are better updated by synchronising (`Alt+Y`).

### What happens to an existing file

- Overwrite writes the new version beside the old one and puts it in its place only after a complete copy. If the copy is interrupted, the old version is whole. The exception: when the folder is not writable but the file is, the file is overwritten in place.
- After a replacement the file has a new inode, so its other hard links keep the old version.
- A new file, too, gets its name only when it is complete. After a crash a hidden `.duop-ovw.*` may be left; you can delete it.

### Undo: `Ctrl+Z`

Each press undoes one more action, up to 16 per session. The list is gone when you quit Duop.

| Action | What `Ctrl+Z` does |
| :-- | :-- |
| Trash | brings back everything deleted with one press |
| Move | brings it back to the old place with later edits, from another disk too |
| Copy | moves the copy to the trash if it has not changed since |
| Rename | brings the old name back, after `Alt+B` too |
| New folder or file | removes it if it is empty |
| `F8`, permissions, links, archives, server, root | **cannot be undone** |

- If the old place is taken, nothing is overwritten: the file stays where it is, and `Ctrl+Z` can be repeated when the place is free.
- If you copied into a folder that was already there, only what is new is removed. Overwritten files do not come back.
- If another program has replaced a renamed file since, the first `Ctrl+Z` only warns, the second brings the name back.
- What an interrupted job managed to do can be undone as well.
- While another job runs, a copy or a move cannot be undone: wait for it to finish.

### Trash

The files are in `~/.local/share/Trash`, following the common freedesktop.org standard, so other file managers see the trash too. If a file is on another disk, Duop copies it to the trash in the background and only then deletes the original. Pipes, sockets, and devices are not moved to the trash across disks.

### When permissions are missing

When copying, moving, `F8`, creating, renaming, changing permissions, or making a link ends with "Permission denied", Duop offers to do just that one action as root. `sudo` (or `doas`) asks for the password in the terminal; Duop does not see it.

- A batch goes on from the file where it stopped.
- A copied file belongs to root, a replaced one keeps its owner.
- The trash, archives, and `F4` do not work as root. `Ctrl+Z` does not undo such actions.

### What a copy keeps

| Kept | Not kept |
| :-- | :-- |
| permissions, including setuid, setgid, and sticky | access time |
| modification times of files, folders, and links | SELinux labels |
| `user.*` attributes and ACLs | the owner, when an ordinary user copies (`F5`) |
| holes of sparse files | |
| hard links between files of one operation | |
| the owner: when moving, in the trash, and as root, as far as the system allows | |

If the owner cannot be kept, setuid and setgid are removed. If the destination disk does not support something (FAT, for example), the data is copied all the same. A folder that a copy is merged into keeps its own permissions and time. Pipes, sockets, and devices are not copied: Duop says so.

**Verifying copies.** With `verify_copy = on`, every copy is read back and compared with the original by SHA-256 before it gets its name. A copy that differs is not kept, and the source stays. The reading goes through the kernel's cache, not from the medium itself, so it does not always reveal a faulty stick. It takes about twice as long.

### If the files change meanwhile

`F2`, `F5`, `F6`, and `F8` act on exactly the files the window asked about. If the selection has changed, Duop does nothing and says so. When `F6` moves a folder to another disk, only what was copied is deleted from the source: what was added meanwhile stays there.

### Drop Stack

`Alt+X` puts files on the stack or takes them off, `Alt+Z` shows the stack in the pane and goes back, `Alt+Shift+X` empties it. The stack holds up to 1024 items and lives until you quit.

- `Enter` in the stack goes to the file in its own folder. `F2`, `F3`, and `Alt+I` work on the real file.
- `F5`, `F6`, `F8` make one job per source folder. What was moved or deleted leaves the stack.
- A file that is gone is shown in another colour and will be skipped.
- `Alt+F5` packs what you gathered if the files share a folder (not `/`). Files from archives and servers cannot be put on the stack, and `Alt+B` does not work in it.

### Operation log

Every item copied, moved, deleted, unpacked, or packed is written to `~/.local/state/duop/ops.log` (or `$XDG_STATE_HOME/duop/ops.log`). The fields are separated by tabs: Unix time, action (`COPY`, `MOVE`, `DELETE`, `UNPACK`, `TEST`, `PACK`), result (`OK`, `ERR`, `CANCEL`), bytes, error code, source, destination or `-`. `OK` with a non-zero code means that the data was copied but some attribute was not. Above 1 MiB the log becomes `ops.log.1`.

---

## 6. Viewer and editor

### Text: `F3`

A file of any size opens at once, because it is not read into memory as a whole. Code is highlighted (C, assembly, Python, JSON, Markdown, and more), and log lines have the colour of their level.

| Key | Action |
| :-- | :-- |
| `↑` `↓`, `PgUp` `PgDn`, `Home` `End` | scroll |
| `←` `→` | the rest of long lines |
| `W` | wrap long lines between words; lasts until you quit, `wrap_lines = on` starts with it |
| `/` or `&` | filter lines |
| `L` | warnings and errors → only errors → everything |
| `F` | follow the file |
| `H` | text or bytes |
| `Z` | a compressed file: the unpacked text or the file itself |
| `Esc`, `q`, or `F3` | close |

**Line filter.** Type a word or a regular expression; matches appear as you type, with their line numbers.

- You can use `.` `[a-z]` `[^…]` `\d` `\w` `\s` `\b` `^` `$` `|` `( )` `*` `+` `?` `{2,5}`. What is not an expression (`foo(`, for example) is searched for as text.
- Without capital letters, case does not matter; with them it does. A leading `!` keeps the lines that do **not** match.
- `Enter` keeps the filter, `Ctrl+U` clears the expression, `Esc` removes the filter and shows the whole text around the line that was at the top.
- A very long line is judged by its first 64 KiB. Up to 8 million lines are shown; if there are more, the count has a `+`.

**Levels.** Duop recognises the level in records of syslog, journald, nginx, Apache, PostgreSQL, MySQL, JSON, logfmt, glog, logcat, and in Python and Java exceptions. The lines of a call stack stay with their error.

**Following.** `F` goes to the end and shows new lines (`[FOLLOW]`). Scrolling up pauses (`[PAUSED]`), `End` goes on, `F` again turns it off. After a log rotation the viewer moves to the new file; until there is one it shows `[WAITING]`. Files on network disks that another computer changes cannot be followed.

**Compressed files** (`.gz`, `.zst`, `.xz`, `.bz2`, `.lzma`) are shown unpacked and marked `[DECOMPRESSED]`. You see the beginning while the rest is still being unpacked. A damaged file is shown up to the damage. Above `arc_open_max_mb` (1024 MiB by default) only the beginning is shown.

### Preview: `F9`

Shows the file under the cursor as you go through the list. Scroll with the wheel or `Alt+↑` / `Alt+↓`. `Alt+V` changes the view: picture, bytes, text. For an archive it shows the format, the number of files, sizes, and a list; nothing is unpacked to the disk.

### Pictures

Formats: PNG, JPEG, GIF, BMP, PPM/PNM, TGA, QOI.

| Key | Action |
| :-- | :-- |
| `+` `-` | zoom, 25%–800% |
| `1` / `0` or `f` | real size / fit to the window |
| arrows, `PgUp` `PgDn` | move the picture |
| `B` | drawn with Braille dots |
| `O` | open in another program |

| Terminal | How it is shown |
| :-- | :-- |
| `kitty`, WezTerm, Ghostty | full quality (Kitty Graphics) |
| `foot`, Konsole, `xterm`, `mlterm` | full quality (Sixel) |
| others | coloured 2×2 blocks |

You can choose the way yourself: `DUOP_IMG_MODE=sixel duop` (also `kitty`, `halfblock`, `blocks`).

### Editing bytes

1. `F3` on a file, `H` for bytes, `E` to begin editing.
2. The arrows move the cursor, `0`–`9` and `a`–`f` change a byte.
3. `Ctrl+Z` undoes, `Ctrl+S` writes to the file. `H` goes back to the text.

If another program has changed the file meanwhile, Duop asks before saving. A file from an archive or a server is only a copy in the viewer, and its bytes cannot be edited.

### Editor: `F4`

| Key | Action |
| :-- | :-- |
| `Ctrl+S` or `F2` | save |
| `Esc`, `F10`, or `Ctrl+Q` | close; asks about unsaved changes |
| `Ctrl+Z` / `Ctrl+Y` | undo / redo, without a limit |
| `Ctrl+F`, then `F3` / `Shift+F3` | find, next / previous |
| `Ctrl+R` | replace: `Enter` yes, `N` next, `A` all, `Esc` stop |
| `Ctrl+G` | go to a line by number |
| `Shift` + arrows or the mouse, `Ctrl+A` | select, select all |
| `Ctrl+C` / `Ctrl+X` / `Ctrl+V` | copy / cut / paste; without a selection, the whole line |
| `Ctrl+K` | remove the line |
| `Ctrl+←` `Ctrl+→`, `Ctrl+Home` `Ctrl+End` | by word, to the start and the end of the file |

- **Which editor opens:** `$EDITOR` if it is set, otherwise the built-in one. `editor = internal` in `duoprc` always picks the built-in one, `editor = external` picks `$EDITOR` or `vi`.
- **Saving is safe:** the file is saved whole or not at all. Permissions, owner, and links stay.
- If another program has changed the file meanwhile, Duop asks whether to replace it.
- If the terminal closes, unsaved work stays in `<name>.save` beside the file or in your home folder.
- `CR LF` line ends and bytes that are not UTF-8 stay as they were.
- Binary files and files above 256 MiB do not open. Saving as root is not possible.

---

## 7. Archives

### What Duop can do

| Format | View and unpack | Create | Change |
| :-- | :---: | :---: | :---: |
| `.zip` | yes | yes | yes |
| `.tar`, `.tar.gz`, `.tar.zst` | yes | yes | yes |
| `.tar.xz`, `.tar.bz2`, `.tar.lzma` | yes | — | — |
| `.7z`, `.iso`, `.rpm`, `.deb`, `.ar`, `.a`, `.cpio` | yes | — | — |
| single `.gz`, `.xz`, `.zst`, `.bz2`, `.lzma` | yes | — | — |
| `.docx`, `.xlsx`, `.odt`, `.epub`, `.jar`, `.apk`, `.whl` (these are zip) | yes | — | yes |
| `.rar`, `.cab`, `.lz4` | — | — | — |

The kind is decided by the contents, so an archive with a wrong extension opens too.

### Viewing

- `Enter` opens an archive as a folder, `Backspace` at its top level leaves it. `F3` shows a file and verifies its checksum.
- **An archive inside an archive** opens too, up to two levels deep, each up to 512 MiB.
- A big compressed archive takes longer to open the first time; `Esc` cancels. Duop remembers its list in `~/.cache/duop/arcidx/`, and next time it opens at once. You can delete that folder whenever you like.
- A damaged archive shows what could be read. Entries with `..` in their path are not shown.
- `Alt+I` on an archive shows its format, number of files, compression, and comment. `Alt+Shift+F9` checks every file, writing nothing.

### Unpacking

`F5` in an archive takes out what is marked or the file under the cursor, and on `..` the whole open folder. `Alt+F9` on the archive file unpacks everything.

- Every file is checked by checksum and size and only then gets its name.
- Devices, files with `..` in their path, and links that lead out of the folder are not created. The status line says how many were skipped. setuid and setgid are removed.
- Duop refuses in advance if there is not enough room or the archive looks like a "bomb": more than 1 GiB and 1000 times larger than the archive.

### Passwords

Duop reads encrypted zip (ZipCrypto, AES-128/192/256) and 7z (AES-256): it asks for the password when it is needed. If the names in a 7z are encrypted too, it asks on entry. While unpacking, an empty line means "without the encrypted files". The password is not written to the disk and is forgotten as soon as the archive is closed. Duop cannot create or change an encrypted archive.

### Creating: `Alt+F5`

`Tab` or `↓` goes between the rows of the window.

- **Name.** The extension chooses the format: `.tar.zst`, `.tar.gz`, `.tar`, or `.zip`. An existing archive is not overwritten.
- **Compression** (`←` `→`): none, fast, normal, best.
- **Leave out**: patterns separated by a space, a comma, or a semicolon:

| Pattern | What stays out of the archive |
| :-- | :-- |
| `*.o` | all `.o` files, at any depth |
| `node_modules` | everything of that name |
| `cache/` | only folders named `cache` |
| `build/tmp` | `tmp` inside `build` |
| `/src/gen` | only `src/gen` from the top of the archive |

Symbolic links are kept as links. A tar keeps hard links too; in a zip every name has its own copy. Unreadable files and devices are skipped, and Duop says how many.

### Changing

In `.zip`, `.tar`, `.tar.gz`, and `.tar.zst` you can delete (`F8` or `Delete`; Duop asks), rename (`F6`; a `/` in the name moves it to another folder of the archive), and add (`F5` from an ordinary folder when the other pane shows the archive). Names already in the archive are not replaced.

The archive is rewritten beside the old one in the background and takes its place only when it is ready, so a crash does not spoil it. Damaged, encrypted, and nested archives and archives with devices are not changed: the status line says why.

### For the curious

- The size of an archive and the number of files are not limited. Zip and tar are read without unpacking.
- A compressed tar and single compressed files from 512 KiB are read as a stream, with nothing written to the disk. The rest is unpacked to a nameless temporary file in `$TMPDIR`, beside the archive, or in `/tmp`, up to `arc_open_max_mb`; it disappears even if the program is killed.
- `F3` on a file deep inside a compressed archive may first unpack the whole archive in the background. The status line then asks you to press the key again.
- The cache is used only while the archive has not changed: size, time, inode, and a checksum of the beginning and the end are compared.
- **7z:** LZMA, LZMA2, Copy, Deflate, Deflate64, BZip2 with the filters BCJ, Delta, ARM64, SPARC; not PPMd and BCJ2. **zip:** also LZMA, bzip2, zstd, xz. **xz:** the filters Delta and BCJ, except RISC-V. **zst:** no external dictionaries, a window of up to 128 MiB. **iso:** Rock Ridge, Joliet. **cpio:** newc, crc, odc, and binary; the part of an initramfs after the first archive is not shown if it is compressed. **ar:** no "thin" archives.
- **Layers of container images:** `.wh.<name>` is shown as `<name>` and means "deleted in this layer".

---

## 8. Servers and containers

### A server's files in a pane: `sftp://`

Press `Ctrl+G` and type `sftp://[user@]server[:port]/path`. Only the `ssh` program is needed. Just `sftp://` lists the servers of your `~/.ssh/config`.

```text
sftp://server/var/log
sftp://anna@192.168.1.10:2222/home/anna
```

- If the server wants a password or a key confirmed, Duop offers to log in and hands the terminal to `ssh` itself. The connection stays open for 15 idle minutes.
- `F3`–`F8`, `Ctrl+N`, `F2`, `Alt+A`, and synchronising with `Alt+Y` work. You can copy to a server, from it, and between two servers.
- `Esc` cancels a request, `Ctrl+R` reads the folder again.
- **There is no trash:** `Delete` and `F8` ask and delete for good.
- A file gets its name only when it is complete. `F6` first reads the copy back and compares it, and only then deletes the source; for `F5`, `verify_copy` turns this on.
- **The connection broke?** The job stops. Repeat the same copy, type the password if asked, and it goes on from there. If Duop was closed meanwhile, the job [waits for you](#background-jobs): the next Duop asks for the password and goes on. A cancelled one (`c`) leaves nothing.
- **Editing (`F4`):** after saving, the file goes back to the server. If it has changed there meanwhile, Duop asks. If it cannot be saved, your version stays in `/tmp/duop-…/edit_…/`, and the status line shows the path. A graphical editor has to wait until the file is closed: `EDITOR="code --wait"`.

### Duop on a server: `duop ssh`

```bash
duop ssh user@server /var/log          # open /var/log on the server
duop ssh -p 2222 -J bastion server     # ssh options: -p -i -J -F -o -l VALUE, -4 -6 -A -C -v
duop ssh --clean server                # remove the copied files after you quit
duop ssh --dir /opt/tmp server         # another folder, if programs may not run from ~/.cache
```

Duop copies its own file, the language, and the layouts to `~/.cache/duop/<version>/` on the server, the server compares the checksums, and only then does the program start. Next time nothing is copied.

| Question | Answer |
| :-- | :-- |
| Who asks for the password? | `ssh` itself, once. No password passes through Duop. |
| What does the server need? | Linux on `x86_64` or `aarch64`, a shell (`sh`, `bash`, `fish`, `csh`), and `sha256sum`, `shasum`, or `openssl`. |
| And if its processor is different? | Duop offers to download the file for it from the GitHub release (`--yes` skips the question) and verifies it. Without a network: `--binary FILE`. |
| Do my settings apply? | No. `duoprc` is not copied, because it may contain commands. The `duoprc` of that server applies. |
| How do I open a folder named `ssh`? | `duop ./ssh` |

Exit status: the one Duop on the server returned; 255 no connection, 2 could not start there, 64 wrong options, 130 interrupted.

### Containers and clouds

With the packages `duop-vfs-docker` and `duop-vfs-rclone` (`Alt+K` installs them), `Ctrl+G` also takes `docker://` and `rclone://` (S3, WebDAV, SMB, FTP, clouds). `rclone config` adds the storages for `rclone://`. The package `duop-vfs-search` adds `search://text`. Details are in [EXTENSIONS_GUIDE.md](EXTENSIONS_GUIDE.md).

- In `docker://`, `F4`–`F8`, `Ctrl+N`, and `F2` work if the container is running and has `sh`. In `rclone://` the same keys work.
- Permissions (`Alt+A`), synchronising (`Alt+Y`), and going on with a broken copy exist only for `sftp://`.
- You cannot copy directly between `sftp://` and `docker://` or `rclone://`: copy to your computer first.

### Duop in a container image

The image holds only the static `/duop`, the languages, the layouts, the license, and an empty `/tmp`. No ready image is published; you build it yourself:

```bash
docker build -f packaging/oci/Dockerfile -t duop .
# A folder of this computer; -u: new files will belong to you, not to root
docker run --rm -it -u "$(id -u):$(id -g)" -v "$PWD:/work" duop --lang en /work
# Put just the program into another container
id=$(docker create duop) && docker cp "$id:/duop" ./duop && docker rm "$id" && docker cp ./duop CONTAINER:/tmp/duop
# The files of a Kubernetes container that has no shell (the image has to be in your registry)
kubectl debug -it POD --image=YOUR-REGISTRY/duop --target=CONTAINER -- /duop /proc/1/root
```

There is no shell in the image, so the terminal and extension packages do not work in it. Compressed archives need a writable `/tmp`: add `--tmpfs /tmp` to `docker run --read-only`. To open `/proc/1/root` you need the same user as the target container's, or root with `CAP_SYS_PTRACE` (`kubectl debug --profile=sysadmin`).

---

## 9. Synchronising, comparing, disk usage

### Synchronise folders: `Alt+Y`

Compares the folders of both panes with everything in them, on your computer or on a server, and shows a list of actions. Nothing changes before `Enter`.

`M` goes through the directions:

| Direction | When you need it |
| :-- | :-- |
| Both ways, the newer one wins | two equal folders: a laptop and a desktop |
| To the right | a backup; old files stay in the copy |
| To the right, and delete there what is not on the left | an exact copy |
| To the left / To the left, and delete there what is not on the right | the same the other way round: restoring |

- Files of equal size and time count as equal. `C` compares them by content: slower, but certain. If the contents differ and the time is the same, the row waits for your choice.
- Replacing and deleting need a second `Enter`. What is deleted on this computer goes to the trash; on a server it is gone for good.
- Before each action Duop looks at both sides again. What has changed since the comparison stays as it is.

### Comparing

- **Folders (`Alt+=`):** highlights the files that differ or exist in only one pane.
- **Two files (`Ctrl+K` → "Compare"):** shows them side by side. `N` / `P` go between differences. `␍` marks a line that ends in CRLF, `␃` a missing line end at the end of the file. A file in an archive can be compared too. For binary files Duop says whether they are the same and where the first difference is. Limits: 64 MB and 1,048,576 lines per file.

### Disk usage: `Alt+D`

Counts how much room a folder really takes on the disk, as `du` does: hard links once, holes of sparse files not at all. It does not go into network disks, FUSE, `snap`, `overlay`, and pseudo-folders such as `/proc`. A long count shows its progress, `Esc` cancels, `Ctrl+R` counts again.

### Who holds a file: `Alt+O`

Shows the programs that have the file, or something in the folder, open: the process number, the name, and the access (reads, writes, locks, executes, has its current folder here). `T`, then `Enter`, asks the program to quit (`SIGTERM`, needs kernel 5.3+). `R` refreshes the list. Other users' processes are not visible without extra rights; the window says how many there are, so an empty list does not mean "nobody".

---

## 10. Terminal, your own menu, and Git

### Terminal

- **The terminal panel (``Ctrl+` ``)** opens a shell at the bottom of Duop, in the folder of the active pane. When you go to another folder, the terminal follows, unless something runs or is half typed in it. After `exit`, `Enter` starts a new shell. `Alt+W` gives the keys to the file panes and back without hiding the terminal: the bright frame shows who gets them.
- **Full screen (`Ctrl+O`)** hands the terminal to your shell for a while. `exit` returns to Duop.

### Your own menu: `Alt+U`

Entries are added with `menu` lines in `duoprc`:

```text
menu "Space taken" du -sh %F | less
menu "Shrink PNG" optipng %F
menu "Web server in this folder" python3 -m http.server 8000
```

Without your own entries the menu has three examples: the size of the folder, facts about the file, and the number of lines.

| Macro | What is put in its place |
| :-- | :-- |
| `%f` | the name of the file under the cursor |
| `%p` | its full path |
| `%F` or `%s` | all marked files, or the file under the cursor if none is marked |
| `%d` / `%D` | the folder of the active / the other pane |
| `%%` | a `%` sign |

You need no quotes: a name with spaces, quotes, or `;` does not change the command. The command runs in the folder of the active pane, and Duop is back on the screen as soon as it ends. To have time to read its output, add `| less`. If there are so many files that the command does not fit, Duop does not start it and says so.

### Extension packages: `Alt+K`

Installs, updates, and removes (`D`) extra tools, languages, and layouts, verifying their checksums. See [EXTENSIONS_GUIDE.md](EXTENSIONS_GUIDE.md).

### Git

The header of the pane shows the branch, and files show their state: `M` changed, `A` added, `?` new to Git.

Opening someone else's repository is safe: Duop runs nothing from it and downloads nothing. That is why the state is not always shown. `.git` has to be a real, complete folder, and its `config` must have no `[filter]`, `[include]`, or partial clone. A `git worktree` and submodules show no branch and no marks. A repository that does not answer within 2.5 seconds stays without marks until the next start.

---

## 11. Languages, themes, and layouts

- **Themes (`Alt+T`):** Tokyo Night, Catppuccin, Emerald. A `color` line in `duoprc` sets your own colours.
- **Languages (`Alt+L`):** English and Ukrainian. Put your own translation in `~/.config/duop/lang/<id>.lang`; [lang/uk.lang](../lang/uk.lang) is a sample.
- **Keyboard layouts:** Duop's keys work with the Ukrainian layout switched on as well: `Alt+И` is the same as `Alt+B`. Text in input fields is typed as usual. Put your own layout in `~/.config/duop/layouts/<name>.layout`; [layouts/uk.layout](../layouts/uk.layout) is a sample.

---

## 12. Settings (`duoprc`)

Duop reads `~/.config/duop/duoprc` when it starts (to be exact, the first of `DUOP_CONFIG`, `$XDG_CONFIG_HOME/duop/duoprc`, `~/.config/duop/duoprc`). The file is optional. One line is one setting; lines that start with `#` or `;` are comments.

### A ready example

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
keep_jobs = on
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

**Check:** `duop --check-config` names the line and the reason of every mistake (exit status 1 if there are any). A wrong line is skipped, the rest applies.

### All settings

| Setting | Values | Default |
| :-- | :-- | :-- |
| `theme` | `tokyo`, `catppuccin`, `emerald` (or `0`, `1`, `2`) | `tokyo` |
| `color <field> #RRGGBB` | your colour instead of the theme's | — |
| `lang` | interface language: `en`, `uk`, or the `<id>` of your own pack | from `LC_ALL` / `LC_MESSAGES` / `LANG` |
| `sort` | `name`, `size`, `mtime`, `ext` | `name` |
| `show_hidden` | `on` / `off` — files with a leading dot | `on` |
| `editor` | `internal` — the built-in editor, `external` — `$EDITOR` or `vi` | `$EDITOR` if it is set, else the built-in one |
| `wrap_lines` | `on` / `off` — the `F3` viewer starts with long lines wrapped | `off` |
| `verify_copy` | `on` / `off` — compare every copy by SHA-256 | `off` |
| `parallel_jobs` | `1`…`4` — how many jobs run at the same time | `3` |
| `mouse` | `on` / `off` — react to the mouse | `on` |
| `keep_jobs` | `on` / `off` — jobs go on when the terminal is closed or `ssh` breaks off | `on` |
| `open <extension> <command>` | what `Enter` opens files of this extension with, except archives; up to 32 rules | the `F3` viewer |
| `menu "<label>" <command>` | an entry of the user menu (`Alt+U`); up to 24 | — |
| `keymap` | `default`, `mc`, `vim`, or the name of your own profile | `default` |
| `bind <key> <command>` | your own key | — |
| `arc_open_max_mb` | how many MiB a compressed archive may unpack to for browsing, 1…1048576 | `1024` |
| `arc_mem_limit_mb` | the largest `xz` dictionary and `zstd` window, 1…2048 MiB; `0` means 256 for xz and 128 for zstd | `0` |
| `arc_bomb_ratio` | how many times larger than the archive its contents may be (above 1 GiB), 10…1000000 | `1000` |

The file applies in full up to 1 MiB; a larger one is cut at the last complete line, and the status line says so.

### Keys

`bind` gives a key a command. The usual key of that command keeps working until you give it something else or `none`.

```text
keymap = vim            # keys as in vim; there is mc too
bind Shift+F6 rename
bind Ctrl+E   tab_1     # the first tab; there are tab_1 … tab_9
bind Q        none      # turn a key off
```

The commands and what differs in the profiles `mc` and `vim` are listed in [HOTKEYS.md](HOTKEYS.md), section 7. `Ctrl+H`, `Ctrl+I`, `Ctrl+J`, and `Ctrl+M` cannot be bound: for the terminal they are `Backspace`, `Tab`, and `Enter`.

### Colours

Fields of `color`: `bg` `surface` `surface_alt` `header_bg` `header_fg` `accent` `accent_fg` `border_active` `border_inactive` `text` `muted` `dir_fg` `exec_fg` `link_fg` `hidden_fg` `selected_fg` `selected_bg` `cursor_active_bg` `cursor_inactive_bg` `badge_bg` `badge_hover_bg` `badge_fg` `dialog_bg` `dialog_border` `ok_fg` `warn_fg` `err_fg` `scroll_track` `scroll_thumb`. Your colours apply in every theme.

### Environment variables

| Variable | What it sets |
| :-- | :-- |
| `DUOP_CONFIG` | another settings file |
| `DUOP_LANGS`, `DUOP_LAYOUTS`, `DUOP_KEYMAPS` | folders with languages, layouts, and key profiles (separated by `:`), instead of the usual ones |
| `DUOP_IMG_MODE` | how pictures are shown: `kitty`, `sixel`, `halfblock`, `blocks` |
| `DUOP_DU_PROGRESS_MS` | after how many milliseconds `Alt+D` shows its progress window (300 by default) |
| `DUOP_PKG_DIR`, `DUOP_PKG_REGISTRY`, `DUOP_PKG_REGISTRY_KEY` | the package folder, the registry, and its key ([EXTENSIONS_GUIDE.md](EXTENSIONS_GUIDE.md)) |
| `EDITOR`, `SHELL` | the external editor (`F4`) and the shell (`Ctrl+O`, the terminal panel) |
| `TMPDIR` | where compressed archives are unpacked for browsing |

---

## 13. Command line

### Starting

```bash
duop [OPTIONS] [LEFT_FOLDER [RIGHT_FOLDER]]
```

| Option | Action |
| :-- | :-- |
| `--lang ID` | interface language: `en`, `uk`, or your own pack |
| `--choosedir=FILE` | write the last folder to the file when you quit |
| `--check-config` | check `duoprc` |
| `-V`, `--version` / `-L`, `--license` / `-h`, `--help` | version / license / short help |

If it cannot start, Duop prints the reason and ends with status 1.

**Stay in the last folder after quitting.** Add this line to `~/.bashrc` and start Duop with the command `dcd`:

```bash
source /usr/local/share/duop/duop-cd.sh
```

### Archives without the window

```bash
duop l archive.zip                        # what is inside
duop t archive.tar.zst                    # is it whole: check it, writing nothing
duop x archive.7z ~/Folder                # unpack into a folder
duop x archive.zip ~/Folder report.txt    # take out one file
duop a copy.tar.zst Documents Photos      # pack two folders
duop a code.zip -C ~/project -9 --exclude .git --exclude '*.o' src README.md
duop x archive.zip --password-fd 3 3< password-file
```

- The extension decides the format of a new archive; `-0`…`-9` is the compression level (6 by default). `-C FOLDER` is where the files are taken from; their names must have no `..` and no leading `/`.
- Existing files are never replaced, and an existing archive is not overwritten. The safety rules are the same as in the window.
- `Ctrl+C` stops the work and removes what is unfinished.
- `duop l` prints the type and permissions, size, date, name, and the target of a link. Types: `d` folder, `l` symbolic link, `h` hard link, `c` special file.
- A folder named `x`, `t`, `l`, or `a`, given together with another one, is opened with `duop ./x`. Options are written after the command.

| Exit status | Meaning |
| :-- | :-- |
| 0 | done |
| 1 | done, but some entries were skipped or left, or the archive is damaged |
| 2 | error |
| 64 | wrong command |
| 130 | interrupted |

An example for a script, a nightly copy that is checked:

```bash
#!/bin/sh
name="/backup/docs-$(date +%F).tar.zst"
duop a "$name" -C "$HOME" Documents && duop t "$name" || echo "The copy failed" >&2
```

The `make headless` build has the same commands: it is a static program without the interface, for `FROM scratch` images.

---

## 14. Files from elsewhere

- **A separate process without rights takes files apart.** Pictures, compressed text, and archives are read by a process that can only read that one file and answer: it cannot open another one, change anything, start a program, or reach the network (seccomp, and Landlock from Linux 5.13). On a kernel without them it is just a separate process.
- **File names do not deceive.** Control characters never reach the terminal, and invisible signs and signs that turn the direction of the text are not drawn (`duop l` and `duop x` print `?`), so `photo_<sign>gpj.exe` cannot pass for a picture.
- **Links from an archive** cannot lead out of the folder you unpack into.
- **Git repositories from elsewhere** start no programs when you open their folder.
- **Not covered:** the programs in your `open` and `menu` rules and the packages you installed run with your rights.

---

## 15. Troubleshooting

### Keys

Most such problems are in the terminal: it keeps a key for itself or sends another code. Every action can also be run with `Ctrl+K` or given another key with a `bind` line.

| What you see | Why | What to do |
| :-- | :-- | :-- |
| `F1` or `F10` opens a menu of the terminal | the terminal takes the key | press `Esc`, then the digit, within 3 seconds: `Esc` `1` is `F1`, `Esc` `0` is `F10`. Or turn the key off in the terminal's settings |
| `Alt+1`…`Alt+9` opens a tab, not `F1`…`F9` | it does since version 3.13.0 | for the `F` keys press `Esc`, then the digit |
| a file whose name begins with a dot is not shown | hidden files are turned off | press `.` |
| `Alt+S` in `urxvt` opens the terminal's search | that is a key of `urxvt` itself | `Ctrl+K` or `bind` |
| `Ctrl+Shift+→` in `urxvt` selects a letter, not a word | `urxvt` sends the same code as for `Shift+→` | select with the mouse or with several `Shift+→` |
| `Ctrl+H` leaves the folder | for the terminal it is the same as `Backspace` | `.` switches hidden files |
| `Ctrl+Y` does not copy the path | the terminal does not support OSC 52 or forbids it | allow clipboard access in the terminal's settings; in `tmux`, `set -g set-clipboard on` |

### Looks

| What you see | What to do |
| :-- | :-- |
| wrong colours | you need a terminal with 24-bit colour |
| question marks or boxes instead of letters | check that `locale` says UTF-8 and that the font has the letters and box lines |
| a picture of large squares | the terminal cannot show pictures; try `kitty`, WezTerm, `foot`, or Konsole |

### Messages

| Message | What it means and what to do |
| :-- | :-- |
| Permission denied | you lack the rights; agree to repeat as root if you really need this action |
| Busy: in use or a mount point | `Alt+O` shows which program holds the file |
| Archive is too large to browse here | unpack it (`Alt+F9`) or raise `arc_open_max_mb` |
| Wrong password, or the encrypted data is damaged | check the keyboard layout and `Caps Lock`; if the password is right, the archive is damaged |
| This archive cannot be changed | only `.tar`, `.tar.gz`, `.tar.zst`, and `.zip` can be; unpack it and pack it again |
| Verification failed | the copy differs from the original and was not kept; repeat, and if it goes on, check the disk and the memory |
| The files in the pane have changed since the question | nothing was done; check the list and repeat |
| Not all was moved | what was added during the move is still at the source; move it again |
| Changed since then: left as it is | the copy you are undoing has been changed, so Duop did not remove it |
| The terminal stays in its folder | something runs or is half typed in it; finish the command |
| Command too long: not executed | too many files are marked for the menu entry; mark fewer |
| The connection ended, what has arrived is kept | the job has stopped; repeat the same copy, it goes on from there |
| After you log in to the server again the jobs are gone, or `tmux attach` finds no session | the server ends programs at logout: [what to do](#background-jobs) |
| This server cannot replace a file in one step | nothing was overwritten; delete the old file yourself and repeat |
| The server gave no SFTP answer | `.bashrc` on the server prints something at login; remove that output for non-interactive logins |
| Programs in … are not allowed to start (`duop ssh`) | name another folder: `duop ssh --dir /path server` |

### Report a bug

Write on the [project page](https://github.com/BlackKostia/duop/issues). Add the output of `duop --version`, the name of your terminal, what you pressed, what you expected, and what happened.

---

## 16. Frequently asked questions

**Can I use Duop without a mouse?** Yes, everything is available from the keyboard.

**I am used to Midnight Commander.** Add the line `keymap = mc` to `duoprc`. For vim users there is `keymap = vim`.

**Why does `Delete` not ask?** Because the file goes to the trash and `Ctrl+Z` brings it back at once. Only `F8` deletes for good, and it asks.

**Can I close the terminal while files are being copied?** Yes, the copy and the queue go on, and the next Duop shows them with `Alt+J`. On some servers two more commands are needed for that: [which ones](#background-jobs).

**Where does Duop keep its files?**

| What | Where |
| :-- | :-- |
| settings, your languages, layouts, and key profiles | `~/.config/duop/` |
| the operation log | `~/.local/state/duop/ops.log` |
| the archive cache and the copies for `duop ssh` | `~/.cache/duop/` |
| the trash (shared with other programs) | `~/.local/share/Trash/` |

**Does Duop open `.rar`?** No. If you have `unrar`, add entries to the `Alt+U` menu: `menu "List RAR" unrar l %p | less` and `menu "Unpack RAR" unrar x %p %D/`.

**Why does a `.docx` open as a folder?** Because it is a zip archive, and `open` rules do not apply to archives. A menu entry opens the document in its program: `menu "Open in its program" xdg-open %p`.

**Is there a version for macOS or Windows?** No, only Linux on `x86_64` and `aarch64`.

---

## Appendix A. Keyboard reference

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
| `Delete` | Move to the trash (`Ctrl+Z` restores); on a server and in an archive it asks and deletes for good |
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
| `Ctrl+U` | Swap the panes (in the `vim` profile: a page up; `bind <key> swap_panes` gives it a key there) |
| `Ctrl+T` / `Ctrl+W` | New / close tab |
| `Ctrl+PgDn` / `Ctrl+PgUp` | Next / previous tab (wraps) |
| `Alt+1` … `Alt+9` | The tab with that number |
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
| `Alt+F` | Quick search: jump to a name by its beginning (`Alt+F` / `↓` next, `↑` previous) |
| `.` | Show / hide dotfiles |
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
| `Alt+M` / `Alt+W` | Menu of the entry / Keys: terminal or panes |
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
`copy_path`, `tab_next`, `tab_prev`, `tab_1` … `tab_9`, `preview_up`, `preview_down`). `mc` and `vim` profiles are built
in. `duop --check-config` reports the line and reason of any mistake.

---

**Author**: Kostiantyn Nedbailo · **License**: MIT.
Full key reference: [HOTKEYS.md](HOTKEYS.md). Extensions: [EXTENSIONS_GUIDE.md](EXTENSIONS_GUIDE.md).
