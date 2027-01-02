# Changelog

All notable changes of Duop, newest first. Versions follow [SemVer](https://semver.org). The published ones are on the [releases page](https://github.com/BlackKostia/duop/releases); the other versions were steps of development.

## 3.16.1 - 2027-01-02

### Changed
- `Alt+P` opens at once and reads the subfolders while letters are typed. Before, the window came only when all was read, up to two seconds later. New names join the list with the best one first, a cursor that was moved stays on its name, the bottom line counts the names, and `Esc` closes the window at any moment. Regression: `tests/test_c_fuzzy_dialog.py` (FZ5), `tests/test_search_ui.py` (SR8).
- `Alt+P` reads to the end, up to 131,072 entries. It gave up after two seconds before, so on a slow disk files deep down were missing from the list.

### Fixes
- `Alt+P` and `Ctrl+K` without memory for their window say so in the status line.

## 3.16.0 - 2027-01-02

### Added
- `Alt+F` is the quick search: the cursor jumps to the first name of the pane that begins with what is typed, and all files stay on the list. `Alt+F` or `Down` goes to the next one, `Up` to the one before, `*` and `?` work, either case of Latin and Cyrillic letters is the same. `Enter` opens what was found with one press, `Esc` leaves the cursor there, and every other key (`F3`, `F4`, `F5` and so on) closes the search and does its own work on that file. It is in the palette (`Ctrl+K`) too, and `bind <key> quick_search` gives it another key. Regression: `tests/test_quick_search_ui.py`.

## 3.15.1 - 2027-01-02

### Fixes
- A tab forgot its filter when another one was shown in between, although the manuals promise to keep it. It comes back with the tab now, in a folder, in an archive and on a server, with the cursor on the same file. Regression: `tests/test_tabs_places_ui.py` (PL6), `tests/test_sftp_write_ui.py` (SU5).
- A row of the file panel stood one column off, with a digit left over at its end, when the name had a character that takes no column of the terminal, such as a Hebrew point. Such names come from broken UTF-8 too. The widths are those of Unicode 15.1 now (`tools/gen_width.py`), and after a character that terminals count differently Duop says where the next one goes. Marks of this kind are left out on the screen, as accents written separately were before; that changes how Thai, Hindi and vocalized Arabic names look, not the names. Regression: `tests/test_width_ui.py`, `tests/test_c_utf8.py` (U4).
- `F8` without memory for its window showed nothing, and the `Enter` meant for it went to the panel. The status line says so now, also for `F2`, `F5`, `F6`, `F7`, `/` and `Ctrl+G`. Nothing was deleted in that case. Regression: `tests/test_c_app_cmds.py` (AC1d).

## 3.15.0 - 2027-01-02

### Added
- `Alt+A` sets setuid, setgid and sticky: they have a row of their own under `rwx`, for the arrows with `Space`, the mouse, and the keys `u`, `g` and `t`. Before, they were only shown in the octal number. Regression: `tests/test_c_attr_dialogs.py` (AD5), `tests/test_pane_upkeep_ui.py` (PU9).
- `mouse = off` in `duoprc`: Duop leaves the mouse to the terminal, so text is selected without `Shift` and a click does nothing. Regression: `tests/test_mouse_setting_ui.py`.
- `Alt+M` opens the menu of the right click for the entry under the cursor (`bind`: `context_menu`). Regression: `tests/test_no_mouse_ui.py` (NM1).
- `Alt+W` moves the keys between the terminal panel and the panes while both are on show (`bind`: `terminal_focus`); only the mouse reached the panes then. The shell follows the pane on the way back. Regression: NM2.
- `Ctrl+U` swaps the panes, as in Midnight Commander and FAR: each goes over with its folder, tabs, marks, filter and history, and the active one stays active. Beside the Preview the hidden pane comes out. It is in the palette (`Ctrl+K`) too, and `bind <key> swap_panes` gives it another key; in the `vim` profile `Ctrl+U` stays a page up. Regression: `tests/test_swap_ui.py`.

### Changed
- `o` in `Alt+A` goes to the numbers of the owner and the group, and a cursor shows it. Before, `u` and `g` did that and nothing on the screen changed, so that the digits typed next could change the group unnoticed.

### Fixes
- `Shift+Tab` chooses the button before in every window. It did nothing in the confirmations, so `Shift+Tab` and `Enter` after `F8` deleted the file. Regression: NM3.
- The help said that a right click marks a file; it opens a menu.
- setgid on a file whose group is not one of the user's: Linux drops the bit and reports success. Duop says that it was not allowed, or offers root rights as it does elsewhere. Regression: `tests/test_c_app_attr.py` (AAT6).

### Documentation
- `zaza42` is named among the developers, for testing and debugging.

## 3.14.0 - 2027-01-02

### Added
- Jobs go on after Duop has ended. `F10` while something runs offers three choices: stay (chosen first), quit and let the jobs go on in the background, or cancel them and quit. The queue goes on too. Regression: `tests/test_keep_jobs_ui.py` (KJ1, KJ7).
- A closed terminal or a broken SSH connection no longer stops the jobs. `keep_jobs = off` in `duoprc` brings the old way back. Regression: KJ2.
- The next Duop finds these jobs: it says how many run, `Alt+J` shows their progress, pauses and cancels them. What ended meanwhile is told once, with the reason of a failure. Regression: KJ3, KJ6.
- A question that comes while no Duop is open waits for the next one: a file that exists (nothing is overwritten by itself), the login of an `sftp://` server, also after its connection broke, root rights, the password of an archive. Regression: KJ4, KJ6, KJ8.
- The window at `F10` warns when the system ends the programs of a user at the logout (`KillUserProcesses` of systemd). Regression: `tests/test_c_logout_kills.py`.

### Fixes
- A paused job stayed as a stopped process with its unfinished file when Duop was killed. A pause is now kept by the job itself, which sees the end of Duop. Regression: KJ5.
- A hidden `.duop-ovw.*` file could stay when the terminal closed during a copy over an existing file. Regression: KJ2.
- What a killed Duop left of its jobs in `/tmp/duop-*` is removed by the next one.

### Documentation
- Both manuals describe the window at `F10`, how to come back to the jobs, what waits for an answer, and two warnings: servers that end everything at the logout, and a password `sftp://` server whose connection breaks. Both PDFs are made again.

## 3.13.0 - 2027-01-02

### Added
- `Alt+1` to `Alt+9` go straight to the tab with that number, as in a browser; the commands for `bind` are `tab_1` to `tab_9`. They were a second way to `F1`-`F9` before: press `Esc`, then the digit, for that, and it works with up to three seconds between the two now, not only when the terminal sends them together. Regression: `tests/test_keys_ui.py` (KT3), `tests/test_c_app_keys.py`, `tests/test_c_app_tabs.py`.

### Fixes
- `rxvt-unicode`: `Ctrl+PgUp` / `Ctrl+PgDn`, `Shift`, `Ctrl` and `Alt` with the arrows, `Home`, `End` and the function keys do what they do elsewhere, in the panes and in the editor: text is selected with `Shift`. Duop did not know the codes of this terminal. It sends the same code for `Ctrl+Shift+Right` as for `Shift+Right`, so that one selects a letter, not a word. Regression: KT1, `tests/test_c_input.py`.
- `st`: `Delete`, `Insert`, `Shift+Home` and `Shift+End`; the Linux console: `F1`-`F5`. Regression: KT2.
- `xterm` with its own settings: `Alt` with a letter was typed as another letter. Duop asks xterm for `Esc` and the letter, and gives it its own way back at the end. Regression: KT5.
- Hidden files are hidden on a server (`sftp://` and the other addresses) and in archives too: `.` and `show_hidden` had no effect there. Regression: KT6, `tests/test_sftp_write_ui.py` (SU7).
- `Delete` in an archive asks and deletes, as `F8` does; nothing happened before. `F4`, `Alt+D`, `Alt+S`, `Alt+H` and `Alt+B` say why they do not work in an archive or on a server. Regression: KT7, SU4, SU7.
- `Alt+F5`: the cursor stands at the end of a Cyrillic name, not behind it. Regression: KT8.
- The help no longer names `Ctrl+H` for hidden files: most terminals send the same code for `Backspace`, and it goes to the folder above. The key is `.`.

### Documentation
- The manuals in Ukrainian and English are longer: a quick start, 14 worked examples with pictures, the reference in short sections and tables, troubleshooting and questions. They say that jobs end together with Duop, and how to use `tmux` for a long copy. Both PDFs are made again.

## 3.12.0 - 2027-01-02

### Added
- `W` in the `F3` viewer wraps long lines: they go on in the next row, broken between words, and only the beginning of a line has a number. It works with the filter, the levels, a followed file and the colours, and a file that is one endless line stays quick. The choice lasts until Duop ends; `wrap_lines = on` in `duoprc` starts with it. Regression: `tests/test_viewer_wrap_ui.py` (WR1-WR8).

## 3.11.4 - 2027-01-02

### Fixes
- Bookmarks with long paths are no longer lost. Duop read the first 16 KB of its list and wrote back only those when a bookmark was added or removed; the list of `z` was cut the same way. Regression: `tests/test_c_nav_state.py` (NV4).
- `Alt+B` keeps the old name of an entry whose new name would be longer than 255 bytes, shows it in red and counts it. The name was cut without a word, and the extension with it. Regression: `tests/test_pane_upkeep_ui.py` (PU5).
- A folder that is deleted and made again, by a build or `git checkout`, is watched again, and changes are seen from the start: nothing was watched before the first key. Regression: `tests/test_pane_upkeep_ui.py` (PU1).
- What comes or goes while something is marked is shown when the last mark is gone; it stayed unseen until the next change. Regression: `tests/test_pane_upkeep_ui.py` (PU2).
- Disk Usage (`Alt+D`) has the right sizes in every tab, and leaving it brings back the order from before. Regression: `tests/test_pane_upkeep_ui.py` (PU3).
- The cursor stays on its entry when the order changes (`Ctrl+S`, `Alt+R`, a click on a column) and when hidden files come and go. Regression: `tests/test_pane_upkeep_ui.py` (PU4).
- `Alt+P` draws names with wide letters and emoji whole, and fits in a small window. Regression: `tests/test_pane_upkeep_ui.py` (PU8).
- `Ctrl+F` takes an emoji, and `Ctrl+F`, `Alt+P`, `Alt+B` and `z` show the end of a long text while it is typed. Regression: `tests/test_pane_upkeep_ui.py` (PU6).
- The bookmarks and `z` stay inside their window when the terminal is small, and a click beside it opens nothing. Regression: `tests/test_pane_upkeep_ui.py` (PU7).
- `Alt+A` shows setuid, setgid and sticky: `4755`, not `0755`. Regression: `tests/test_pane_upkeep_ui.py` (PU9).
- CR LF that the terminal pastes as it is makes one line end in the editor, not two. Regression: `tests/test_pane_upkeep_ui.py` (PU10).

## 3.11.3 - 2027-01-02

### Fixes
- `F3` and `/` in a window of 22 columns or less no longer end Duop. Regression: `tests/test_viewer_filter_ui.py` (VL9).
- `Alt+Y` between two local folders goes on after a symbolic link that cannot be made there. The sync stopped with "Filesystem operation failed", and the rest was not copied. Regression: `tests/test_sync_ui.py` (YU6).
- In the terminal panel a line holds as many characters as the window has columns. Cyrillic lines were broken at half the width, and `Backspace` left half a letter. Wide characters take two columns. Regression: `tests/test_term_panel_ui.py` (TE7), `tests/test_c_term_pane.py` (TP4).
- A subfolder with more than 512 changes no longer takes the git marks from the names after it. Regression: `tests/test_c_git_status.py` (GS2c), `tests/test_folder_places_ui.py` (FP6).
- A repository where `git status` takes longer than 2.5 seconds loses only its own marks. Every other one lost them until the restart. Regression: GS2b, FP6.
- The Disk Usage view (`Alt+D`) keeps the order chosen with `Ctrl+S` when a file changes. Regression: `tests/test_pane_views_ui.py` (PV2).
- `duop l` and `duop x` print `?` for signs that turn the direction of the text or take no room, so `photo_<sign>gpj.exe` does not look like a picture there either. Accents and the joiners of letters and emoji stay. Regression: `tests/test_untrusted_names.py` (UN2).

## 3.11.2 - 2027-01-01

### Security
- Opening a folder never starts a program of the Git repository in it. Duop asked `git status` after a look at `.git/config` only, and a repository from elsewhere could lead git to other settings. Now git gets exactly the repository that was checked, `config.worktree` is checked as well, a repository with a shared, incomplete or partial `.git` shows no marks, and git never fetches anything. A cloned repository could do it from a subfolder. Regression: `tests/test_git_trust.py` (GT6, GT7), `tests/test_c_git_trust.py` (GT2).
- A symbolic link from an archive cannot lead out of the folder through another link of the same archive. A target with `..` after a name is skipped and counted. Regression: `tests/test_untrusted_names.py` (UN1).
- `duop l` and `duop x` print names from an archive without control characters, which the terminal would have obeyed; `duop-inspect` 1.0.1 does the same. Regression: UN2, UN4.
- No control character of a name reaches the terminal from `Alt+P`. Signs that turn the direction of the text or take no room are not drawn, so `photo_<sign>gpj.exe` no longer looks like a picture. Regression: UN3.

### Fixes
- `F6` and `F5` towards a pane that shows an archive never offer the archive file itself as the target. With "Overwrite" the move replaced the whole archive, and `Ctrl+Z` could not bring it back. Regression: `tests/test_list_changes_ui.py` (LC5).
- The results of `Ctrl+F` stay on the screen after `Delete`, `F2`, `Alt+B`, `Ctrl+R` and every other change. The pane went back to the plain folder, and a second `Delete` took a folder there. `..`, `Backspace` or another folder leave the list. Regression: LC1.
- `F2` and `Alt+B` rename a search result in its own folder; they moved it to the folder the search began in. Regression: LC2, LC3.
- The byte editor of `F3` shows its cursor, and scrolling takes it along; after scrolling a digit went to a place nobody saw. New keys there: the arrows, `PgUp`, `PgDn`, `Home`, `End`. A failed save is said in the viewer. Regression: `tests/test_viewer_edit_ui.py` (VE1).
- The byte editor says that a file from an archive or a server is only a copy in the viewer; what was saved there got lost without a word. Regression: VE2, `tests/test_sftp_write_ui.py` (SU6).
- `duop .` and other relative folders on the command line become whole paths. `Backspace` did not go up there, and the trash stored a path that could not be restored. Regression: `tests/test_folder_places_ui.py` (FP1).
- An `$EDITOR` with options, such as `code --wait`, starts. Regression: VE5.
- The git marks in a subfolder of a repository belong to its own files; they were those of the top folder. Regression: FP5, `tests/test_c_git_status.py` (GS1b).
- Dragging an entry that is not marked takes this entry, not the marked ones. Regression: `tests/test_pane_views_ui.py` (PV1).
- The Disk Usage view (`Alt+D`) keeps the sizes of folders when something changes, and `Ctrl+R`, `Alt+D` and Duop's own changes measure again. Regression: PV2, PV3.
- In a pane with an archive or search results `--choosedir`, `Ctrl+O`, `Ctrl+K` and the terminal panel use the real folder behind it. Regression: FP2.
- `Ctrl+G` and `~` are in the history of the tab, and `Alt+Left` passes over folders that are gone. Regression: FP3.
- `Left` and `Right` show the rest of long lines in the viewer; the end of a line longer than the window could not be read. Regression: VE3.
- Cyrillic names are in the order of the alphabet, with `ґ`, `є`, `і` and `ї` in their places and capitals beside small letters. Regression: PV4, `tests/test_c_dir_sort.py` (DS6).
- A long Cyrillic name fills the whole input line, and the cursor stands where the next letter goes. Regression: PV5.
- The list of packages (`Alt+K`) scrolls with the cursor, and `D` asks before it removes a package. Regression: PV6.
- `Alt+=` leaves out hidden files while they are not on show. Regression: PV7.
- `{ext}` of a bulk rename leaves no dot behind for a name without an extension, and `.bashrc` counts as such a name. Regression: PV8.
- `F3` and `F4` read files of `/proc` and `/sys`, whose size is given as 0. Regression: VE4.
- `F7` and `Ctrl+N` take `/a/whole/path` and `~/path`; inside an archive they say that it works outside only. Regression: FP4, LC6.
- The shell in the terminal panel learns the new size of the window, and the panel understands "erase the line", character sets and titles that end in `ESC \`. Old letters stayed on the line, and output after a title was lost. Regression: `tests/test_term_panel_ui.py` (TE6).
- `scripts/install.sh` ends with an error when it could not write or unpack; it said "Installed" and left the old version. Regression: UN5.
- The title of an archive or a server no longer says "[Search]", and a folder that cannot be opened leaves the list it was chosen from as it is. Regression: LC4, LC6.

## 3.11.1 - 2027-01-01

### Fixes
- The terminal panel types its `cd` only when the shell waits at an empty prompt. After a half-typed command the `cd` and its Enter became part of it, so `rm -r old ` ran with the folder the pane had entered, and a program that was running took them for input. The status line says when the terminal stays in its folder. A folder whose name holds control characters is never typed. Regression: `tests/test_term_panel_ui.py` (TE1-TE3).
- `Delete` moves all marked entries to the trash; it took the one under the cursor. One `Ctrl+Z` brings them all back. Regression: `tests/test_trash_marks_ui.py`.
- `Alt+=` compares the sizes of all rows, not only of those that were on the screen, and loads both folders to the end first. Regression: `tests/test_search_ui.py` (SR7).
- `Ctrl+F` looks for a text in whole files (it stopped at 1 MiB and at a NUL byte), goes 256 folders down (was 16) and lists 50,000 hits (was 4,096). The status line says how many were found and whether anything was left out, and `Esc` stops a search. Regression: SR1, SR4.
- `F5`, `F6`, `Delete` and `Alt+F5` work on search results from subfolders; the copy and the move failed. What lies in a marked folder goes with it once. Regression: SR3.
- `Ctrl+F` and `Alt+P` say that they work in folders of this computer only; in an archive or on a server they left an empty pane. Regression: SR5, `tests/test_sftp_write_ui.py` (SU5).
- `Alt+P` lists up to 131,072 entries at any depth, near folders first (was 1,024), and says when there are more. Regression: SR6.
- Cyrillic and accented letters can be typed in `Ctrl+K`, `Alt+P`, `z` and the bulk rename, and the search, the filter and `Alt+P` find them in either case. Regression: SR2, `tests/test_c_string.py`.
- A tab that shows an archive or a server comes back there, and a tab whose folder was removed shows the nearest one that is left and says so. Closing a tab brings the sort order of the next one back. Regression: `tests/test_tabs_places_ui.py` (PL1-PL3), SU5.
- The bookmark of a folder on a server or of an archive opens it. Regression: PL5, SU5.
- `Backspace` in the pane of a server opens the folder above; it left an empty pane. Regression: SU5.
- After `exit` in the terminal panel `Enter`, or showing the panel again, starts a new shell. Regression: TE4.
- The keys of `bind` in `duoprc` are text in the terminal panel; they ran their commands there. Regression: TE5.
- `Ctrl+G` takes `~` and `~/folder`. Regression: PL4.
- `Alt+S` and `Alt+H` on a member of an archive are refused; they made a dead link. Regression: SR5.

## 3.11.0 - 2027-01-01

### Security
- Pictures, archive lists and compressed text are decoded in a process without rights: the `F9` preview, `F3` on a picture or a compressed file, and the archive lines of Properties. Such a process can read that one file and answer; it cannot open another file, change anything on the disk, start a program, reach the network, the terminal or a running copy (seccomp, and Landlock from Linux 5.13). A crafted file that takes a decoder over gets no further than a wrong picture. New `src/fs/isolate.c`, `src/fs/isolate_view.c`, `pal_sandbox.s`. Regression: `tests/test_isolate.py`.
- The same holds for everything else that reads an archive: entering it, `F3` and `F5` inside it, unpacking, testing and changing it, `duop x|t|l` and packages of extensions. The names and the data are taken apart without rights; the process that writes your files only copies bytes, checks their number and keeps its rules for names and links. A decoder that crashes costs its one member, and the rest is unpacked. Unpacking a large compressed tar can now be stopped with `Esc` while it is decompressed. Archives of many small compressed files unpack about a third slower, other kinds about as fast as before. New `src/fs/arc_job.c`, `src/fs/arc_box.c`. Regression: `tests/test_arc_isolate.py`.
- The binary is a static PIE: it is loaded at a random address, and its tables of functions and texts are read-only after the start (RELRO). It still is one static file without an interpreter or libraries. Regression: `tests/test_elf_hardening.py` (EH3).
- An overflown buffer on the stack ends the program by SIGABRT with the terminal restored instead of going on with a changed return address (`-fstack-protector-strong`, a random guard for every start). Regression: EH4.

## 3.10.10 - 2027-01-01

### Fixes
- A canceled `Ctrl+Z` or delete that has to copy to another disk removes its half copy; it stayed, and the next `Ctrl+Z` failed on it. Regression: `tests/test_small_fixes_ui.py` (SF1).
- A symbolic link that is already in the target folder is asked about like a file (overwrite, skip, rename); the copy stopped with "File exists". Regression: SF2.
- `F6` of a folder onto a folder of the same name on the same disk merges the two after "Overwrite"; it failed with "Directory not empty". `Ctrl+Z` takes the merge back, except what was overwritten. A folder moved onto the one it lies in is still refused. New `src/fs/move_merge.c`. Regression: SF3.
- `verify_copy` no longer reports an error for a good copy over a file in a folder without write permission. Regression: SF4.
- Changing a tar keeps the owners and groups of its members, numbers and names; they became `0:0`. Regression: SF5.
- The hex editor takes the digit `E`; it switched the editing off. `H` leaves the hex mode. Regression: SF6.
- A bulk rename says how many files kept their name because the new one is taken, and renames chains such as 1 -> 2, 2 -> 3 completely. Regression: SF7.
- A name without `/` in `F5`, `F6` and for links means the folder of the pane, not the one Duop was started in. Regression: SF8.
- Two running Duops no longer overwrite each other's bookmarks and list of frequent folders. Regression: SF9.
- setuid and setgid that are set in the same dialog as a new owner stay set. Regression: `tests/test_c_app_attr.py` (AAT5).

## 3.10.9 - 2026-12-30

### Fixes
- `F2`, `F5`, `F6`, `F8`, links and archive commands act on the files their dialog was opened for. A folder that was read again under the open dialog moved the cursor to a neighbour or dropped the marks, and Enter then deleted, moved or renamed another file. The panes now wait until the dialog is closed, and if the choice has changed all the same, nothing is done. Regression: `tests/test_no_loss_ui.py` (NL1).
- `F6` to another disk (and a move to a trash on another disk) removes from the source only what it has copied. Files that were added or written to while the copy ran were deleted with the source; they now stay there, and Duop says "Not all was moved". Regression: NL2.
- `F6` of a folder to a disk mounted inside that folder, reached by a symlink, is refused; it deleted both copies. Regression: `tests/test_c_file_ops_delete.py` (FD4).
- The hex editor asks before `Ctrl+S` replaces a file that another program has changed, and before the viewer closes with unsaved edits. Regression: NL3.
- `Ctrl+Z` after a move no longer takes a different file that has the same name and, as ext4 does, the inode number of the deleted one: the time of creation is compared too, and such a file stays where it is ("Changed since then"). The same check guards undoing a new file or folder. Regression: `tests/test_undo_ui.py` (UN9), which looks for a disk that reuses inode numbers.
- `Ctrl+Z` after a single rename (`F2`) no longer gives the old name to whatever file has the new one by now. When the file was replaced since, Duop says so and leaves it; `Ctrl+Z` once more renames it all the same, because editors that save into a new file replace it too. Regression: `tests/test_undo_rename_ui.py` (UN10).
- `F6` onto another name of the same file (a hard link) no longer says "Moved successfully" while the file stays: `rename` does nothing there. Duop now says "Source and destination are the same" and leaves both names. Regression: `tests/test_move_same_ui.py`.

### Reliability
- A copy no longer says "Copied successfully" over an empty file when a single-event upset flips one bit of the number of the new file and the data goes to the terminal instead. Before the file gets its name, Duop checks that the number still leads to it and that it is not shorter than the source; the worker also checks that it still holds the job it was given. Such a copy ends as an error and leaves nothing behind. Regression: `tests/test_copy_seu.py` (CS4).
- A move no longer says "Moved successfully" when nothing was moved, or was moved to a wrong name, after such an upset: both paths are digested before anything is looked at, the worker counts the items it finished, and the new name is looked at after the rename. Regression: `tests/test_move_seu.py`.

## 3.10.8 - 2026-12-30

### Reliability
- A move (same-filesystem rename) no longer loses data under a single-event upset: a stack bit-flip at the operation's `stat` sites could redirect a spilled copy of the destination-path pointer from `g_tw_dst` to another global (`g_task_pipe`), so `renameat` moved the source to a garbage name while reporting "Moved successfully". The rename target is now pinned into the operation's own stack frame, so a one-bit pointer flip can only yield junk the fingerprint re-check or the kernel rejects — an honest error, never silent data loss. Regression: `tests/test_move_seu.py`. (A rarer non-destructive mis-report — "moved" when nothing moved, source left intact — from a separate pointer vector remains; it loses no data.)

## 3.10.7 - 2026-12-30

### Fixes
- Viewing a file inside an archive with `F3` no longer leaves the extracted copy behind in the private temp directory: the viewer (and the "View as" dialog it may hand off to) now removes the member when it closes.

### Reliability
- Added a fault-injection regression (`tests/test_delete_ebusy.py`) pinning that a delete which hits `EBUSY` on `unlinkat` always reports an honest error ("Busy: in use"), never a silent failure.

## 3.10.6 - 2026-12-30

### Fixes
- Leaving an open archive with `Ctrl+G` (go to a path) now really leaves it: the pane dropped the archive's listing but kept its virtual mode, so a following `Ctrl+R` (reload) brought the archive back instead of re-reading the real folder. The archive context is now freed and the mode cleared on any way out, not only `..`.
- Duop no longer leaves an empty `/tmp/duop-<uid>-<pid>` directory behind: the private temp directory is removed on a clean exit (a `rmdir`, so a directory still holding a live file — e.g. an `ssh` `ControlPersist` socket — is left in place).

## 3.10.5 - 2026-12-30

### Reliability
- A copy can no longer report success while the destination is missing: the destination name is fingerprinted before the data is written and re-checked before the file is given its name, so a single-bit memory upset that corrupts the path is surfaced as an error instead of silently writing the file under the wrong name (the move and delete engines already did this).
- The Zstandard decoder refuses two malformed inputs it previously let through — a repeat offset that resolves to zero, and nonzero reserved bits in a sequence header — matching `zstd` 1.5 and the RFC.
- The Docker browser keeps filenames exactly as they are on the container, including names that are not valid UTF-8.

### Build
- Builds cleanly with GCC 15.

## 3.10.4 - 2026-12-30

### Function keys in terminals that steal them
- Some terminal emulators (Velocitty, GNOME Console and other GTK/libadwaita ones) keep `F2`, `F3`, `F4` and `F10` for their own menus, so those keys never reach Duop — exactly the Rename / View / Edit / Quit of the function bar. `Esc` followed by a digit is now an alias for the matching function key: `Esc 1`…`Esc 9` = `F1`…`F9`, `Esc 0` = `F10`. Typed as two keystrokes it passes through any terminal. Documented in [`docs/HOTKEYS.md`](docs/HOTKEYS.md).

### Fixes
- `arc_temp_open` (the scratch file of an archive opened for browsing) no longer stores to an SSE-aligned stack slot, which a PAL caller entering with the stack 8 bytes off the 16-byte boundary could have faulted on.

## 3.10.0 - unreleased

### Every feature is reachable without the mouse
- Switching tabs no longer needs the mouse: `Ctrl+PgDn` / `Ctrl+PgUp` move to the next / previous tab of the active pane, wrapping around (`Ctrl+T` / `Ctrl+W` still open and close them).
- Sorting from the keyboard: `Ctrl+S` cycles the sort column (Name → Size → Modified → Permissions) and `Alt+R` reverses the order — the same as clicking a column header.
- `Ctrl+Y` copies the full path of the entry under the cursor to the clipboard (OSC 52) — the context-menu "Copy path" without the mouse.
- `Alt+↑` / `Alt+↓` scroll the Preview pane, which only the mouse wheel did before.
- All of these are also commands you can rebind in `duoprc`: `tab_next`, `tab_prev`, `sort`, `sort_rev`, `copy_path`, `preview_up`, `preview_down`.

### Documentation
- A full user manual as a PDF, in English (`docs/duop-manual-en.pdf`) and Ukrainian (`docs/duop-manual-uk.pdf`).

## 3.9.0 - 2026-12-25

### Background jobs
- Up to three jobs run at the same time when they need different disks or servers: a copy to a USB stick goes on while another one comes from a server. `parallel_jobs = 1..4` in `duoprc` sets how many; `1` is one after the other, as before.
- Jobs of one disk or one server still wait for each other, and so does a job that would read or change what another one changes. The oldest one that may run starts first.
- The status line says how many run. In the window of `Alt+J` the keys `↑` and `↓` go from one to the other; pause and cancel are for the one that is shown. Quitting stops all of them.

### Fixes
- The question about an existing file closes when its job has ended meanwhile, so that its answer cannot reach the next job.

## 3.8.0 - published with 3.9.0

### Editor
- `F4` opens an editor of Duop's own when `$EDITOR` is not set, or with `editor = internal` in `duoprc`; `editor = external` keeps to `$EDITOR`, else `vi`. It has undo without a limit, finding and replacing, going to a line, syntax highlighting, automatic indentation, a selection by keys or mouse and the clipboard of the terminal. Files up to 256 MiB, also those of a server and of provider packages.
- A file is saved whole or not at all: a new file beside the old one takes its place with its rights, owner and attributes. Symbolic and hard links stay links. CR LF, a missing newline at the end and bytes that are no UTF-8 stay as they were.
- A file that another program changed meanwhile is never replaced without a question. When Duop is ended or loses its terminal, the unsaved text is left in `<name>.save`.

### Fixes
- A long pasted text no longer loses letters other than Latin.

## 3.7.0 - published with 3.9.0

### Files
- `Ctrl+Z` takes back a move, a copy, a rename (also many at once), a new folder and a new file, not only the trash: the last sixteen actions of a session, also what a failed or canceled job had done.
- What was moved comes back with everything done to it since, also from another disk; nothing is overwritten, and an entry whose place is taken can be tried again. A copy goes to the trash, and only while no file in it was changed.
- Undoing a job runs in the background with progress and cancel; the journal has a line `UNDO` for every entry.

### Fixes
- Canceling a move to the trash on another disk no longer leaves the original half removed when its copy was already complete.

## 3.6.0 - published with 3.9.0

### Viewer
- `/` in the `F3` viewer leaves only the lines that match a regular expression, while it is typed; `!` in front leaves the others. Lines keep their numbers, a file of any size is read without holding up the keys, and with `F` new lines that match appear by themselves. `Esc` shows the whole text around the line that was on top.
- `L` leaves warnings and errors, then errors only; a stack trace stays with its line. In a log the whole line has the colour of its level, also in `app.log.1`, `syslog-20261224` and `app.log.2.gz`. Levels are recognised in the formats of syslog, journald, nginx, Apache, PostgreSQL, MySQL, JSON, logfmt, glog and logcat.
- A `.gz`, `.zst`, `.xz`, `.bz2` or `.lzma` file is shown unpacked, its beginning at once and the rest as it comes; `Z` shows the file itself. A damaged one is shown up to the damage and says so.
- A log opened from a server or a provider package is highlighted by its name, as one on the disk.

### Fixes
- `arc_open_max_mb` and the other archive limits of `duoprc` also apply when the first thing opened is a file in the viewer.

## 3.5.0 - published with 3.9.0

### Files
- What ends with "Permission denied" can be done again as root: Duop asks, `sudo` (or `doas`) asks for the password on the terminal, and a process of its own does exactly this one operation: a copy, a move, a deletion, a new folder or file, a rename, new rights or a link. Duop itself never becomes root and sees no password.
- A batch goes on from the entry where it stopped. Progress, questions about conflicts, pause, cancel, the queue and the journal are those of every other job; when Duop ends, the process of root ends too.
- A file copied this way belongs to root, or to the owner of the file it replaces, and never gets setuid or capabilities; a move keeps everything. The trash, archives and `Ctrl+Z` do not use root.

## 3.4.0 - published with 3.9.0

### Servers
- `Alt+Y` makes the folders of both panes alike, also when one or both are on a server. Duop compares them with everything below, by size and time or (`C`) by content, and shows first what it would do: each row has its own direction, and `M` changes all of them (both ways, to the right, to the left, with or without deleting what is extra). Whatever replaces or deletes is asked about with its numbers.
- Right before each row both sides are looked at again: what somebody changed after the comparison stays as it is and is counted. A folder that cannot be read never counts as empty. What goes from this computer goes to the trash; a server has none.
- A copy of a file to or from a server goes on where the connection ended: repeat it with the same source and target. The part that arrived is used only while the source is unchanged and its last MiB is still the same; otherwise the copy starts anew.

### Packages
- A provider package can change files: `caps = write, mkdir, remove, rename` in its `manifest.ini` turns on `F4` to `F8`, `Ctrl+N` and `F2` in its pane, with progress, conflicts and the queue as elsewhere. A move reads the copy back before the source goes, and what a provider did not list in full is never deleted. Packages without the field stay for reading only.
- `duop-vfs-docker` 1.1.0 writes into containers that run and have a shell. A file gets its name when it is complete.
- New package `duop-vfs-rclone`: `rclone://` shows the storages of `rclone config` and works on their files: S3, WebDAV, SMB, FTP, Google Drive and the others that rclone knows. Storages without empty folders say so, and a move never loses one.
- `F5` copies files out of the pane of every provider package, also `search://`.

## 3.3.0 - published with 3.9.0

### Servers
- `sftp://` is built in: a server opens in a pane with `Ctrl+G`, without a package and without Python. Duop speaks SFTP itself over the system's `ssh`, so settings, keys and known hosts are those of `ssh`.
- `F5`, `F6`, `F7`, `F8`, `Ctrl+N`, `F2` and `Alt+A` work on a server: copies go there, back and between two servers, with progress, pause, the queue, questions about conflicts and the journal.
- A file is written under a temporary name, flushed (`fsync@openssh.com`) and only then gets its own; an existing file is replaced in one step (`posix-rename@openssh.com`). A server that cannot do this overwrites nothing, and one that does not confirm the flush is named.
- `F4` fetches a file, opens it in `$EDITOR` and saves what changed. The file on the server is read again first: when somebody else changed it, Duop asks. Links, rights and, where the server allows it, the owner stay; an edited copy that could not be saved is kept, and the status line says where.
- `F6` reads the copy back and compares it before the source goes. Links stay links, so a server cannot lead a copy out of its folder.
- A distant server costs a few round trips instead of one for each hundred files; a large file is read about as fast as with `sftp`.
- When a server cannot be opened, the status line gives the reason (an unknown host key, no permission, no such folder) instead of one sentence for all. The reasons of the `docker://` and `search://` packages are shown as well.
- A server that wants a password, the passphrase of a key or a yes to its host key: Duop asks whether to log in and gives the terminal to `ssh`, which puts its question itself. Duop neither reads nor keeps the answer. The connection then serves folders and files until 15 minutes pass without use.
- The package `duop-vfs-sftp` stays for this version: `DUOP_SFTP=package` takes it instead.

## 3.2.0 - published with 3.9.0

### Servers
- `duop ssh [user@]host [path]` starts Duop on a server where it is not installed: the binary, the language pack and the keyboard layouts are copied into `~/.cache/duop/<version>/`, checked by SHA-256 on the server and started there. The next visit copies nothing, `--clean` removes the files at the end.
- Login, keys and jump hosts are those of the system's `ssh`; one connection serves all steps, no password passes through Duop.
- For another type of machine the file of the release is downloaded after a question and checked against `SHA256SUMS`, or given with `--binary FILE`. A server that forbids to start programs in the folder (`noexec`), another system and a missing SHA-256 tool are named in plain words.
- A folder named `ssh` opens as `duop ./ssh`.
- Panes of provider packages (`sftp://`, `docker://`, `search://`) no longer stop the interface: folders and files are asked for in the background, the status line says what is waited for, `Esc` gives up and ends the provider with everything it started. A slow server is no longer cut off after 1.5 s of silence (now 20 s) or 30 s in all.
- `Ctrl+R` asks the provider again and keeps the cursor; `..` puts it on the folder it came from.

### Corrected
- A file operation in the other pane emptied the pane of a provider.
- After `Ctrl+G` from a provider's pane to a folder of this computer, the pane still took its files for those of the provider and did not show changes.

## 3.1.0 - 2026-12-24

### Keys
- `bind` in `duoprc` reaches every command, not 19 of them: panes, tabs, archives, the Drop Stack. `none` switches a key off, two keys can be swapped, and named keys (`Shift+F6`, `Alt+Left`, `Ctrl+\`) are understood.
- `keymap = mc` and `keymap = vim`: built-in profiles; your own go to `~/.config/duop/keymaps/`.
- Mistakes in `duoprc` are no longer skipped in silence: `duop --check-config` lists them with line and reason, the first one is on the status line after the start.

### Viewer
- Highlighting has tables for 22 languages instead of one list of words for all: Go, Rust, JavaScript and TypeScript, Java, Kotlin, C++, YAML, TOML, INI, SQL, HTML and XML, CSS, Dockerfile, Lua, diffs and logs are new. Comments in blocks, escaped quotes and letters outside ASCII in strings are drawn right.

### Installation
- Duop builds with gcc 15 and 16 again: v3.0.0 stopped with an error there, so on Arch and with Nix it could not be built.
- The AUR and Homebrew files carry the SHA-256 of the source archive; `scripts/release_checksums.sh` writes it after a release. Packages build with `make release WERROR=`, so a warning new in a compiler does not stop an installation.
- CI builds, installs and runs the `.deb`, the Arch package and the Nix flake in clean containers.

### Corrected
- The comparison with other file managers: `scripts/bench_compare.py` ran them without a controlling terminal (`lf` quit at once and was counted as "over 60 s") and added the memory of Python to that of Duop. All numbers are measured again.

## 3.0.0 - 2026-12-24

Everything since `v2.11.0`. Settings, packages, languages and command lines of `2.x` keep working.

### Archives
- New formats to read: `.7z`, `.iso` (Rock Ridge, Joliet), `.rpm`, `.cpio`, `.deb` / `.ar` / `.a`, `.lzma`, BCJ and Delta filters of xz, container image layers with their deleted files (2.13 - 2.23).
- Encrypted zip (ZipCrypto, WinZip AES) and 7z (AES-256, encrypted names too) can be read. The password is never in arguments, logs or caches (2.39 - 2.41).
- Archives are changed in place: delete, rename, add; the old or the new archive survives a crash, never a mixture (2.28, 2.34).
- `.tar.zst` with our own Zstandard compressor is the default of `Alt+F5`; exclude patterns, compression levels, hard links (2.25, 2.26).
- Archives inside archives open as folders, two levels deep (2.24).
- `duop l | t | x | a`: list, test, unpack and pack without the interface (2.27).
- Large compressed archives open while they are decoded and again at once: index cache, access points for gzip, xz, bzip2 and multi-frame zstd (2.30 - 2.33, 2.43).
- Inflate is at least twice as fast, CRC-32 uses SIMD (2.29, 2.42).

### Copying and moving
- Tasks started while another runs wait in a queue (2.19).
- `verify_copy`: every copied file is read back and compared by SHA-256 before it gets its name (2.20).
- `ops.log`: a journal of file operations (2.21).
- A copy keeps modes, times, extended attributes, ACLs, hard links and holes (2.41.1).
- A new file gets its name only when it is complete; moving to the trash on another filesystem runs in the background (2.18, 2.22).

### Every day
- Drop Stack (`Alt+X`, `Alt+Z`): files of any folders in one list, for copy, move, delete and pack (2.35).
- The `F3` viewer follows a growing file, also after rotation (`F`, 2.36).
- Two files side by side (2.37).
- Which programs hold a file (`Alt+O`, 2.38).

### Packages
- The package registry is checked by its Ed25519 signature and cannot be rolled back to an older one. An unsigned registry needs `--allow-unsigned-registry` (2.44).
- Read-only panes for `sftp://`, `docker://` and `search://`, as packages (2.45).

### Installing and starting
- A container image `FROM scratch` for amd64 and arm64: `packaging/oci/Dockerfile` (2.46).
- A start that fails says why and restores the terminal; a folder that cannot be read is an error, not an empty pane (2.47).
- `duop --version` no longer says x86-64 on aarch64 (3.0).
- Duop starts about twice as fast: the lookup of the language pack no longer begins from the first key each time (3.0).

### Changed behaviour to know about
- `duop pkg update` refuses a registry without a valid signature. The project's own key is not built in yet, so for now it needs `--allow-unsigned-registry` or a key in `DUOP_PKG_REGISTRY_KEY`.
- `Alt+F5` proposes `.tar.zst` instead of `.tar.gz`.
- The binary grew from 249 to 381 KiB (x86_64) and from 285 to 437 KiB (aarch64).

## 2.11.0 - 2026-11-24

Archives in freestanding C23: browsing, unpacking, testing and creating `.tar`, `.zip`, `.gz`, `.xz`, `.bz2`, `.zst`; streamed and checked, with protection against path escapes and decompression bombs.

## 2.7.0 - 2026-11-20

The first published release: the whole program above the assembly platform layer is freestanding C23, for x86_64 and aarch64.
