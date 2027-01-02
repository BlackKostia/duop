/* src/app/app_close_dialog.c - Modal dialog close handler + Help/Mkdir triggers
 * (freestanding C23; replaces src/app/app_close_dialog.s,
 * kept as tests/harness/app_close_dialog_reference.s). */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_config.h"
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_pkg.h"
#include "duop_sftp.h"
#include "duop_stack.h"
#include "duop_string.h"
#include "duop_task.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

typedef struct RenameBuf {
    char old_p[PATH_MAX];
    char new_p[PATH_MAX];
} RenameBuf;

/* what was typed as a path: "/..." and "~/..." are whole ones, the rest starts in the folder of the pane. *focus: the name to find in the pane */
static intptr_t cd_typed(const App *app, const DirModel *m, const char *buf, char *full, const char **focus)
{
    intptr_t rc;
    *focus = buf;
    if (buf[0] == '~' && buf[1] == '/') {
        const char *h = cfg_getenv((char **)(uintptr_t)app->envp, "HOME=");
        rc = h && h[0] == '/' ? path_join(full, h, buf + 2, PATH_MAX) : -ENOENT;
    } else if (buf[0] == '/') {
        rc = str_copy(full, buf, PATH_MAX) < PATH_MAX - 1 ? 0 : -ENAMETOOLONG;
    } else {
        return path_join(full, m->path, buf, PATH_MAX);
    }
    char dir[PATH_MAX];
    path_dirname(full, dir, PATH_MAX);
    *focus = str_cmp(dir, m->path) ? nullptr : path_basename(full);
    return rc;
}

static intptr_t cd_mkdir(App *app, DirModel *m, const char *buf)
{
    if (buf[0] == '\0') return 0;
    char full[PATH_MAX];
    const char *focus;
    intptr_t rc = cd_typed(app, m, buf, full, &focus);
    if (rc < 0) return rc;
    rc = fs_mkdir(full);
    if (rc < 0) return App_root_step(app, TASK_OP_SFTP + SFTP_OP_MKDIR, rc, full, nullptr, focus ? focus : "");
    undo_push(UNDO_MKDIR, full, full, nullptr);
    reload_both_panes(app, focus);
    App_set_status(app, i18n_get()->s[LS_app_ok_mkdir], MSG_OK);
    return 0;
}

static intptr_t cd_newfile(App *app, DirModel *m, const char *buf)
{
    if (buf[0] == '\0') return 0;
    char full[PATH_MAX];
    const char *focus;
    intptr_t rc = cd_typed(app, m, buf, full, &focus);
    if (rc < 0) return rc;
    rc = fs_touch(full);
    if (rc < 0) return App_root_step(app, TASK_OP_SFTP + SFTP_OP_NEWFILE, rc, full, nullptr, focus ? focus : "");
    undo_push(UNDO_NEWFILE, full, full, nullptr);
    reload_both_panes(app, focus);
    App_set_status(app, i18n_get()->s[LS_app_ok_newfile], MSG_OK);
    return 0;
}

static intptr_t cd_rename(App *app, FilePane *pane, const char *buf)
{
    if (buf[0] == '\0') return 0;
    FileEntry *fe = FilePane_get_selected_entry(pane);
    if (!fe) return 0;
    RenameBuf *rb = mem_alloc(sizeof *rb);
    if (!rb) return -ENOMEM;
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    intptr_t rc = entry_full_path(rb->old_p, m, fe);
    if (rc >= 0) {
        if (buf[0] == '/') (void)str_copy(rb->new_p, buf, PATH_MAX);
        else {
            char dir[PATH_MAX];                                        /* an entry of a list is renamed in its own folder */
            path_dirname(rb->old_p, dir, PATH_MAX);
            rc = path_join(rb->new_p, dm_is_list(m) ? dir : m->path, buf, PATH_MAX);
        }
    }
    bool named = rc >= 0;
    if (named) rc = fs_rename_noreplace(rb->old_p, rb->new_p);
    if (named && rc < 0) {
        rc = App_root_step(app, TASK_OP_SFTP + SFTP_OP_RENAME, rc, rb->old_p, rb->new_p, path_basename(buf));
    } else if (rc >= 0) {
        panes_renamed(app, rb->old_p, rb->new_p);
        undo_push(UNDO_RENAME, rb->old_p, rb->new_p, nullptr);
        const char *now = m->virtual_mode == DM_SEARCH ? dir_search_rel(m, rb->new_p) : m->virtual_mode == DM_STACK ? rb->new_p : path_basename(buf);
        reload_both_panes(app, now);
        App_set_status(app, i18n_get()->s[LS_app_ok_rename], MSG_OK);
    }
    mem_free(rb);
    return rc;
}

static void cd_filter(App *app, FilePane *pane, DirModel *m, const char *buf)
{
    StatusBar *sb = (StatusBar *)(uintptr_t)app->status_bar;
    sb->msg_expire_ms = 0;
    (void)str_copy(m->filter, buf, FILTER_MAX);
    DirModel_apply_filter(m);
    pane->cursor = 0; pane->scroll = 0;
    FilePane_ensure_visible(pane);
    App_sync_preview(app);
}

static intptr_t cd_goto(App *app, FilePane *pane, const char *buf)
{
    if (buf[0] == '\0') return 0;
    StatusBar *sb = (StatusBar *)(uintptr_t)app->status_bar;
    sb->msg_expire_ms = 0;
    if (App_vfs_goto(app, pane, buf)) return 0;
    char home[PATH_MAX];
    if (buf[0] == '~' && (!buf[1] || buf[1] == '/')) {
        const char *h = cfg_getenv((char **)(uintptr_t)app->envp, "HOME=");
        if (h && h[0] == '/' && path_join(home, h, buf + 1, sizeof home) >= 0) buf = home;
    }
    intptr_t rc = FilePane_nav_to(pane, buf);
    if (rc < 0) return rc;
    App_sync_preview(app);
    return 0;
}

static intptr_t cd_dispatch_ok(App *app, Dialog *dlg, int result)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    InputDialog *idlg = (InputDialog *)dlg;
    const char *buf = (const char *)idlg->buf;
    if (App_remote_dialog(app, dlg)) return 0;
    switch (dlg->op_tag) {
    case OP_MKDIR: return cd_mkdir(app, m, buf);
    case OP_NEWFILE: return cd_newfile(app, m, buf);
    case OP_RENAME: return cd_rename(app, pane, buf);
    case OP_COPY: App_task_start(app, TASK_OP_COPY, buf); break;
    case OP_MOVE: App_task_start(app, TASK_OP_MOVE, buf); break;
    case OP_DELETE: App_task_start(app, TASK_OP_DELETE, nullptr); break;
    case OP_QUIT: App_quit_done(app, QuitDialog_choice(dlg)); break;
    case 25: App_pkg_install_confirm(app, idlg); break;
    case OP_FILTER: cd_filter(app, pane, m, buf); break;
    case OP_GOTO: return cd_goto(app, pane, buf);
    default: return App_close_dialog_ext(app, dlg, pane, m, result);
    }
    return 0;
}

void App_close_dialog(App *app, int result)
{
    Dialog *dlg = (Dialog *)(uintptr_t)app->active_dialog;
    if (!dlg) return;
    app->active_dialog = 0;
    app->need_redraw = 1;

    if (!App_pin_answer(app, dlg) && result == DLG_OK) {
        App_set_status(app, i18n_get()->s[LS_sel_changed], MSG_WARN);
    } else if (result == DLG_OK) {
        intptr_t err = cd_dispatch_ok(app, dlg, result);
        if (err < 0) {
            reload_both_panes(app, nullptr);
            App_set_status(app, fs_errno_message((int)err), MSG_ERR);
        }
    }
    Object_free((Object *)dlg);
    App_view_temp_on_close((uint64_t)(uintptr_t)dlg);                 /* a viewer that owned an extracted archive member: remove it now */
}

void App_cmd_help(App *app)
{
    app->active_dialog = (uint64_t)(uintptr_t)HelpDialog_new(app);
    app->need_redraw = 1;
}

void App_cmd_mkdir(App *app)
{
    if (refuse_in_archive(app)) return;
    const LangStrings *lang = i18n_get();
    app->active_dialog = (uint64_t)(uintptr_t)InputDialog_new(
        app, lang->s[LS_app_title_mkdir], lang->s[LS_app_prm_mkdir], nullptr, OP_MKDIR);
    app->need_redraw = 1;
}
