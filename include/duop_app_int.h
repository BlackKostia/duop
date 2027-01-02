/* include/duop_app_int.h - Internal declarations shared across src/app C modules
 * (and between migrated C modules and remaining src/app asm modules during Phase A).
 * UI -> App entry points remain in include/duop_app.h (checked by test_c_app_api.py). */
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct App App;
typedef struct Event Event;
typedef struct FilePane FilePane;
typedef struct ViewAsDialog ViewAsDialog;
struct TaskJob;
struct TaskClaim;
typedef struct Dialog Dialog;
typedef struct InputDialog InputDialog;
struct FileEntry;

/* app_choosedir.c */
void App_write_choosedir(App *app, const char *out_path);
void app_mouse_hover(App *app, Event *evt);

/* app_arc.c */
int arc_nav_up(FilePane *fp);
int arc_handle_enter(App *app);
int arc_open_entry(App *app, FilePane *pane);                 /* the entry under pane's cursor as an archive (Enter and double click): 1 when handled */
int arc_extract_selected(FilePane *fp, char *out_tmp_path);
int arc_entered(App *app, FilePane *pane, int r);             /* the pane / status line after an archive was entered (arc_enter_model codes, or a negative errno): 0 when r is 0 (not an archive) */

/* app_arc_open.c: compressed archives are unpacked by a worker (TASK_OP_ARCOPEN) while the UI keeps running */
int App_arc_enter(App *app, FilePane *pane, const struct FileEntry *ent);   /* arc_enter_model, or ARC_ENTER_BACKGROUND once the worker runs: App_arc_open_done follows */
void App_arc_open_done(App *app, int64_t result);                           /* the worker was reaped: enter the archive, or say why not */
bool App_arc_materialize(App *app, FilePane *pane);                        /* a lazy archive (cached index) unpacked in the worker for a member too far in: false when the pane's archive is not lazy */
void App_arc_limits_init(void);                                             /* arc_open_max_mb, arc_mem_limit_mb and arc_bomb_ratio of duoprc, once */

/* app_cmds.c */
bool refuse_in_archive(App *app);                             /* a new file or folder inside an archive: true when it was refused */
/* $EDITOR is a program, or a command line with options as for git */
#define EDITOR_SCRIPT "e=${EDITOR:-vi}; if command -v \"$e\" >/dev/null 2>&1; then exec \"$e\" \"$1\"; fi; eval \"exec $e \\\"\\$1\\\"\""

/* app_view.c */
void App_open_viewer(App *app, const char *path);
void App_view_as_done(App *app, ViewAsDialog *dlg);
int App_cmd_view_mode(App *app);
void App_view_temp_adopt(App *app, const char *path);   /* the just-opened viewer owns this temp file; removed when it (or its handoff) closes */
void App_view_is_copy(const App *app);                  /* the just-opened viewer shows a copy from a server */
void App_view_temp_handoff(uint64_t from_dlg, uint64_t to_dlg);   /* move temp ownership on "View as" -> viewer */
void App_view_temp_on_close(uint64_t dlg);              /* called from App_close_dialog after a dialog is freed */

/* app_secret.c: the password of an encrypted archive */
bool App_secret_wanted(App *app, int64_t rc, void (*again)(App *app));   /* true when rc asks for a password: the dialog is open, `again` runs once it is given */
void App_secret_task_started(const struct TaskJob *job);
bool App_secret_task_done(App *app, int64_t rc);              /* the job ended with rc: true when it only waits for a password now */
void App_secret_confirm(App *app, const InputDialog *d);
bool App_secret_resume(App *app, bool ready);                 /* the archive was unpacked with the password: the command that asked runs again (ready), or is dropped */
void App_secret_tick(App *app);                               /* forgets a password nothing needs any more */

/* app_locks.c */
void App_cmd_locks(App *app);                                 /* Alt+O: the programs that hold the entry under the cursor */

/* app_vfs.c: panes of provider packages; the provider works in the background, Esc gives up */
void App_vfs_list(App *app, FilePane *pane, const char *uri, const char *focus);      /* uri into pane when the answer is there, the cursor on `focus` */
bool App_vfs_goto(App *app, FilePane *pane, const char *text);                        /* false: text is no URI of an installed package */
void App_vfs_read(App *app, const char *uri, void (*done)(App *app, const char *tmp, int err));   /* the file as tmp (the receiver's), or err: -EIO, -ECANCELED (said) */
void App_vfs_view(App *app, const char *uri);
void App_vfs_refresh(App *app);                               /* the active pane, when it is one of these */
bool App_vfs_cancel(App *app);                                /* true when there was something to give up */
void App_vfs_login(App *app);                                 /* yes to the question: ssh gets the terminal, then the request goes on */
void App_vfs_tick(App *app);
int App_vfs_timeout(App *app, int timeout_ms);
void App_vfs_shutdown(void);
void App_vfs_swap(void);                                      /* the panes have changed places */
void App_vfs_again(App *app, const char *focus);             /* something changed on a server: its panes are listed again, soon; focus: "" or the entry for the cursor */

/* app_remote.c: changes on a server */
bool App_remote_adopt(App *app, struct TaskJob *job);             /* a job with an address in it gets its op; false: it cannot be done, and that is said */
bool App_remote_ready(App *app, const struct TaskJob *job);       /* right before the worker starts; false: said */
bool App_remote_done(App *app, uint32_t op, int64_t result); /* false: not such a job */
bool App_remote_asking(void);                                /* a job waits for a login: nothing else starts */
void App_remote_login(App *app);                             /* yes to the question */
void App_remote_tick(App *app);
bool App_remote_dialog(App *app, Dialog *dlg);               /* a window with an answer about a server's pane; false: not one of these */
bool App_remote_refuse(App *app, bool both);                 /* true and said: the active pane (or one of both) has no files of this computer */
bool App_remote_trash(App *app);                             /* the same for the active pane; these two do what a server can instead */
bool App_remote_chmod(App *app);
bool App_remote_keeps(App *app);                             /* true and said: the active pane shows something that nobody can delete from */
void App_remote_single(App *app, uint32_t op, const char *src, const void *dst, const char *names, const char *focus);   /* SFTP_OP_*; names: "" or for SAVE */

/* app_remote_edit.c: F4 on a server */
bool App_remote_edit(App *app, const char *address);         /* false: the active pane shows this computer */
bool App_remote_edit_done(App *app, const struct TaskJob *job, int64_t result, uint32_t why, const char *text);      /* the end of a SAVE; true: ask whether to replace the file */
void App_remote_edit_kept(App *app, const struct TaskJob *job, const char *why);          /* the edited copy stays: says why and where */

/* app_root.c: an operation without permission, done again as root */
intptr_t App_root_step(App *app, uint32_t op, intptr_t err, const char *src, const void *dst, const char *focus);    /* one step (duop_root.h) that ended with err: 0 when that is said and asked about, else err */
void App_undo_group(App *app);                                                /* app_undo.c: the job on top of the undo stack is taken back by the worker */
void App_undo_record(const struct TaskJob *job);                                     /* before a job starts: a local copy or move is recorded */
void App_undo_recording(bool started);
void App_undo_recorded(void);                                                 /* a job was reaped: its record goes on the undo stack */
void App_undo_done(App *app, int64_t result);
void App_root_keep(const struct TaskJob *job);               /* the job that has started, for the case that it has no permission */
bool App_root_done(App *app, int64_t result);                /* the end of a job: true when it was one of root and is reported */
bool App_root_asking(void);                                  /* nothing else starts */
void App_root_start(App *app);                               /* yes to the question */
void App_root_tick(App *app);

/* app_sync.c */
struct SftpReport;
void App_cmd_sync(App *app);                                  /* Alt+Y */
void App_sync_start(App *app);                                /* the window was confirmed */
void App_sync_done(App *app, uint32_t op, int64_t result, const struct SftpReport *rep, const char *text);   /* the end of SFTP_OP_COMPARE / _SYNC */
void App_sync_tick(App *app);                                 /* opens the window once no other one is open */

/* app_diff.c */
void App_cmd_diff_files(App *app);                            /* the files under the cursors of the two panes, side by side */
void App_cmd_tab_go(App *app, int idx);                       /* Alt+1 .. Alt+9: tab idx (from 0) of the active pane, if there is one */
void App_cmd_tab_next(App *app);                              /* Ctrl+PgDn: switch the active pane to the next tab (wraps) */
void App_cmd_tab_prev(App *app);                              /* Ctrl+PgUp: switch the active pane to the previous tab (wraps) */

/* app_pane_cmds.c - pane commands that had no key before */
void App_cmd_sort(App *app);                                  /* Ctrl+S: cycle the sort column (Name/Size/Modified/Perms) */
void App_cmd_sort_rev(App *app);                              /* Alt+R: reverse the sort order of the active pane */
void App_cmd_copy_path(App *app);                             /* Ctrl+Y: copy the current entry's full path (OSC 52) */
void App_cmd_preview_up(App *app);                            /* Alt+Up: scroll the Preview pane up */
void App_cmd_preview_down(App *app);                          /* Alt+Down: scroll the Preview pane down */
void App_cmd_swap(App *app);                                  /* Ctrl+U: the panes change places, each with its tabs */

/* app_toggles.c / app_cmds.s / app_layout.s / app_task_tick.s */
void App_layout(App *app);
void App_task_confirm_quit(App *app);
void App_cmd_rename(App *app);
void App_cmd_edit(App *app);
void App_cmd_mkdir(App *app);

/* app_du.c & app_cmdline.c & app_layout.s / app_cmds.s */
void App_render(App *app);
void App_reload_panes(App *app, const char *focus_name);
bool App_is_address(const char *text);                         /* "scheme://..." (app_remote.c) */
/* app_pin.c: a question about files and the panes under it */
void App_pin_tick(App *app);                                   /* before anything can change the panes: notes what a new question is about */
bool App_pin_holds(const App *app);                            /* such a question is open: the panes stay as they are */
bool App_pin_later(const App *app);                            /* the same; the panes are read again once it is closed */
bool App_pin_answer(App *app, const Dialog *dlg);              /* dlg is being closed: false when the files are not the same any more */
void reload_both_panes(App *app, const char *focus_name);
FilePane *get_inactive_pane(App *app);
void App_du_init(App *app);
void du_toggle(App *app);
void App_run_expanded_cmd(App *app, const char *tmpl, const char *cur_name, const char *cur_path);

/* app_task.c */
typedef struct ConflictDialog ConflictDialog;
void task_status_errno(App *app, int64_t neg_errno);
App *app_start(const char *left, const char *right, char **envp, int lang);   /* raw mode and the App; NULL: said why, terminal restored */
void App_task_start(App *app, int op, const char *dst_input);
void App_task_begun(App *app, uint32_t op);                   /* the worker runs: the UI state of a running task */
void App_task_tick(App *app);
void App_task_show(App *app);
void App_task_shutdown(App *app);
void App_task_conflict_done(App *app, int result, ConflictDialog *dlg);

/* app_menu.c, app_open.c & remaining app_* commands */
void App_cmd_usermenu(App *app);
void App_dispatch_action(App *app, int act_id);
void App_exec_menu_tmpl(App *app, const char *tmpl);
void App_cmd_start_filter(App *app);
void App_show_dialog(App *app, void *dlg);                    /* opens it; nullptr: there was no memory for it, and the status line says so */
void App_cmd_goto(App *app);
void App_cmd_newfile(App *app);
void App_cmd_shell(App *app);
void app_jump_virtual_entry(App *app, FilePane *pane, const char *full_path);

/* app_attr.c */
typedef struct ChmodDialog ChmodDialog;
void App_cmd_info(App *app);
void App_cmd_chmod(App *app);
void App_cmd_link(App *app, int is_hard);
void App_cmd_trash(App *app);
void App_cmd_undo(App *app);
void App_apply_chmod(App *app, ChmodDialog *dlg);
void App_apply_link(App *app, InputDialog *dlg, int is_hard);

/* the Drop Stack: app_stack.c, app_stack_task.c */
void App_cmd_stack_toggle(App *app);                          /* Alt+X: the marked entries (or the cursor's) on the stack, or off it when all are there */
void App_cmd_stack_open(App *app);                            /* Alt+Z: the stack in the active pane, and back */
void App_cmd_stack_clear(App *app);                           /* Alt+Shift+X */
bool App_stack_refuse(App *app);                              /* true (and says so) in a stack pane: the command needs one folder */
void App_stack_status(App *app, int slot, uint64_t n, int kind);   /* the text of a slot followed by a number */
void App_stack_task(App *app, int op, const char *dst);       /* TASK_OP_COPY / MOVE / DELETE of the chosen entries of a stack pane */
typedef struct StackNames {                                    /* the chosen entries for one archive */
    char *base;                                                /* the deepest folder that holds them all; one block with names: mem_free(base) */
    char *names;                                               /* relative to base, "name\0name\0..." */
    size_t used;
    uint32_t count;
} StackNames;
int App_stack_names(App *app, StackNames *out);               /* 0, -ENOENT nothing there, -EXDEV no common folder but the root, -ENOMEM */

/* app_ext.c */
typedef struct DirModel DirModel;
void App_cmd_unpack(App *app);                                /* Alt+F9, F5 in an archive pane: ask where to, then unpack (app_arc_cmds.c) */
void App_cmd_pack(App *app);                                  /* Alt+F5: ask for the archive to create from the marked entries (app_pack_cmds.c) */
void App_pack_confirm(App *app, const char *path);           /* the dialog confirmed: start the TaskWorker pack */
void App_cmd_arctest(App *app);                               /* Alt+Shift+F9: decode and verify every member, write nothing */
void App_unpack_confirm(App *app, const char *dst);           /* the Unpack dialog was confirmed */
/* changing an archive from its pane (app_arc_edit.c): F8 / F6 in it, F5 into it from a real folder; the confirmations; the end of the task */
void App_cmd_arc_delete(App *app);
void App_cmd_arc_rename(App *app);
void App_cmd_arc_add(App *app);
void App_arc_delete_confirm(App *app);
void App_arc_rename_confirm(App *app, const char *text);
void App_arc_add_confirm(App *app);
void App_arc_edit_done(App *app, int64_t result);
void App_task_launch(App *app, const struct TaskJob *job);           /* fs_task_start + the UI state of a running task (app_task.c) */
/* app_keep.c: jobs that go on without this Duop (include/duop_keep.h) */
extern bool g_keeper;                                                /* this process is a keeper: it has no panes and no windows */
intptr_t App_keep_start(App *app);                                   /* what runs and waits goes to a keeper: 0 (nothing is left here), or -errno (nothing has changed) */
void App_keep_arm(const App *app);                                   /* before a wait: shall a closed terminal leave the jobs to a keeper? */
bool App_keep_hangup(void);                                          /* the terminal is gone */
bool App_keep_hand_back(const struct TaskJob *job);                  /* keeper: only a user can answer what this job needs; true: it waits for one */
void App_keep_ended(App *app, int64_t result);                       /* keeper: a job was reaped and reported */
void App_remote_hand_back(void);                                     /* keeper: the questions that were open when the interface ended */
void App_root_hand_back(void);
void App_secret_hand_back(void);
/* app_keep_view.c: the jobs of a keeper in this Duop */
void App_keep_look(App *app);                                        /* looks for keepers, and says what ended since the last time */
void App_keep_tick(App *app);
int App_keep_timeout(int timeout_ms);
bool App_keep_foreign(int lane);                                     /* the job of this lane is that of a keeper */
bool App_keep_finished(App *app);                                    /* the job of the chosen lane has ended: true when it was one of a keeper and is reported */
uint32_t App_keep_waiting(void);                                     /* how many jobs wait at keepers */
void App_keep_leave(App *app, bool stop);                            /* they are left alone, or told to cancel everything */
void App_lane_claimed(const struct TaskClaim *c);                    /* app_task_lane.c: what the job of the chosen lane needs, known already */
const struct TaskClaim *App_lane_claim_of(int lane);
int App_lane_free(void);                                             /* a lane for another job, or -1 */
void App_undo_adopt(int fd, uint32_t op, uint32_t count, const char *name);  /* app_undo.c: the record of the job in the chosen lane */
int App_undo_fd(int lane, uint32_t *count, const char **name);       /* that of a job that runs, or -1 */
int App_undo_back_fd(void);
void App_undo_dropped(void);                                         /* the record of the job in the chosen lane is not ours */
void App_quit_done(App *app, uint32_t how);                          /* the window of F10: QUIT_* (duop_ui.h) */
void App_task_enqueue(App *app, const struct TaskJob *job);          /* a job started while one runs waits its turn (app_task_queue.c) */
bool App_task_run(App *app, const struct TaskJob *job, int lane);     /* starts it in this lane, which is free; false: the status line says why not */
void App_lane_go(App *app, int lane);                                /* app_task_lane.c: choose a lane, for a moment */
void App_lane_front(App *app, int lane);                             /* choose the lane that is shown; another one when nothing runs in it */
int App_lane_for(const struct TaskJob *job);                         /* the lane where it can start now, or -1: it has to wait */
void App_lane_claim(const struct TaskJob *job);                      /* what the job of the chosen lane needs; NULL: everything */
void App_lane_begun(App *app, int was);                              /* a job has started in the chosen lane, `was` was in front */
bool App_remote_holds(int lane);                                     /* its job waits for an answer of the user */
void App_task_queue_next(App *app);                                  /* a task ended: start the oldest waiting job */
void App_trash_launch(App *app, const char *src, const char *trash, const char *info);   /* the copy of a move to the trash, in the worker (app_trash.c) */
void App_trash_done(App *app, int64_t result);                       /* a TASK_OP_TRASH job was reaped: the undo entry, or the cleanup */
/* app_tabs.c: a place that is no folder - an address (1: asked for) or an archive (0: entered, 1: later, sub is the folder inside), or -errno. why: of the chdir */
int App_place(App *app, FilePane *pane, const char *path, const char *sub, intptr_t why);
bool App_search_refuse(App *app, bool archives);                     /* app_search.c: the pane shows a server (or an archive): said */
void App_search_begin(App *app);                                     /* dir_search_run is watched from now on */
bool App_search_said(App *app, int hits);                            /* it has ended: false when nothing was found, and all was seen */
void App_resized(App *app);                                          /* app_loop.c: the terminal has another size */
bool App_trash_marked(App *app);                                     /* the marked entries go to the trash in one job; false: none is marked */
void App_trash_not_started(void);                                    /* a queued TASK_OP_TRASH job could not start */
intptr_t App_close_dialog_ext(App *app, Dialog *dlg, FilePane *pane, DirModel *model, int dlg_res);
int app_handle_ext_key(App *app, int key, int mods);

/* app_layout.c */
void App_preview_fire(App *app);

/* app_keys.c */
void handle_key(App *app, Event *evt);

/* app_events.c */
void App_events_init(App *app);
int App_events_timeout(App *app);
void App_events_tick(App *app);
void App_events_shutdown(App *app);
void App_events_swap(App *app);                               /* the panes have changed places: what is kept per side goes with them */

/* app_quick.c: the quick search */
typedef struct ScreenBuffer ScreenBuffer;
typedef struct Theme Theme;
void App_cmd_quick_search(App *app);                          /* Alt+F: starts it; once more: the next name */
bool App_quick_key(App *app, const Event *evt);               /* every key goes through here first: true when it was one of the search */
void App_quick_end(App *app);                                 /* a click ends it */
void App_quick_draw(const App *app, ScreenBuffer *scr, const Theme *th);

/* app_loop.c */
void App_run(App *app);

/* app.c */
typedef struct ObjectVtbl ObjectVtbl;
extern const ObjectVtbl App_vtbl;
App *App_new(const char *left_path, const char *right_path, char **envp, int lang_override);
void App_dtor(App *app);
