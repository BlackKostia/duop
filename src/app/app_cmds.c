/* src/app/app_cmds.c - App file/editor/shell/transfer/delete command dispatchers
 * (freestanding C23; replaces src/app/app_cmds.s, kept as tests/harness/app_cmds_reference.s). */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_edit.h"
#include "duop_fs.h"
#include "duop_pal.h"
#include "duop_pkg.h"
#include "duop_stack.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

bool refuse_in_archive(App *app)
{
    const DirModel *m = (const DirModel *)(uintptr_t)((FilePane *)(uintptr_t)app->active_pane)->model;
    if (m->virtual_mode != 2) return false;
    App_set_status(app, i18n_get()->s[LS_arc_no_new], MSG_WARN);
    return true;
}

void App_show_dialog(App *app, void *dlg)
{
    app->active_dialog = (uint64_t)(uintptr_t)dlg;
    app->need_redraw = 1;
    if (!dlg) App_set_status(app, fs_errno_message(-ENOMEM), MSG_ERR);      /* the next key goes to the pane: say that no window asks */
}

static void open_input_dlg(App *app, const char *title, const char *prompt, const char *init, uint32_t op_tag)
{
    App_show_dialog(app, InputDialog_new(app, title, prompt, init, op_tag));
}

void App_cmd_newfile(App *app)
{
    if (refuse_in_archive(app)) return;
    const LangStrings *lang = i18n_get();
    open_input_dlg(app, lang->s[LS_app_title_newfile], lang->s[LS_app_prm_newfile], nullptr, OP_NEWFILE);
}

void App_cmd_start_filter(App *app)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    const LangStrings *lang = i18n_get();
    open_input_dlg(app, lang->s[LS_app_title_filter], lang->s[LS_app_prm_filter], m->filter, OP_FILTER);
}

void App_cmd_goto(App *app)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    const LangStrings *lang = i18n_get();
    open_input_dlg(app, lang->s[LS_app_title_goto], lang->s[LS_app_prm_goto], m->path, OP_GOTO);
}

void App_cmd_rename(App *app)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    FileEntry *fe = FilePane_get_selected_entry(pane);
    if (!fe) return;
    if (fe->flags & FE_IS_PARENT) {
        App_set_status(app, i18n_get()->s[LS_app_err_parent], MSG_WARN);
        return;
    }
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    const char *name = DirModel_entry_name(m, fe);
    if (m->virtual_mode == DM_SEARCH) name = path_basename(name);      /* it stays in its folder */
    const LangStrings *lang = i18n_get();
    open_input_dlg(app, lang->s[LS_app_title_rename], lang->s[LS_app_prm_rename], name, OP_RENAME);
}

void App_cmd_view(App *app)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    FileEntry *fe = FilePane_get_selected_entry(pane);
    if (!fe) return;
    if (fe->flags & (FE_IS_DIR | FE_LINK_DIR)) {
        App_set_status(app, i18n_get()->s[LS_app_err_isdir], MSG_WARN);
        return;
    }
    char full[PATH_MAX];
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    if (m->virtual_mode == 2) {
        int rc = arc_extract_selected(pane, full);
        if (rc == -EFBIG && App_arc_materialize(app, pane)) return;     /* a lazy archive (cached index): unpacked in the worker first */
        if (App_secret_wanted(app, rc, App_cmd_view)) return;
        if (rc != 0) {                                                  /* the member could not be read: say why */
            bool unsupported = rc == -EOPNOTSUPP || rc == -EACCES;
            const LangStrings *lang = i18n_get();
            App_set_status(app, unsupported ? lang->s[LS_arc_member_unsupported] : lang->s[LS_arc_member_bad], MSG_ERR);
            return;
        }
    } else {
        if (entry_full_path(full, m, fe) < 0) {
            App_set_status(app, fs_errno_message(-ENAMETOOLONG), MSG_ERR);
            return;
        }
        if (m->virtual_mode == 3) {
            App_vfs_view(app, full);
            return;
        }
    }
    App_open_viewer(app, full);
    if (m->virtual_mode == 2) App_view_temp_adopt(app, full);          /* `full` is an extracted temp member: the viewer owns it now */
}

static void edited(App *app) { reload_both_panes(app, nullptr); }

void App_cmd_edit(App *app)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    FileEntry *fe = FilePane_get_selected_entry(pane);
    if (!fe) return;
    if (fe->flags & (FE_IS_DIR | FE_LINK_DIR)) {
        App_set_status(app, i18n_get()->s[LS_app_err_isdir], MSG_WARN);
        return;
    }
    char full[PATH_MAX];
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    if (m->virtual_mode == 2) {
        App_set_status(app, i18n_get()->s[LS_arc_no_edit], MSG_WARN);
        return;
    }
    if (entry_full_path(full, m, fe) < 0) {
        App_set_status(app, fs_errno_message(-ENAMETOOLONG), MSG_ERR);
        return;
    }
    if (App_remote_edit(app, full)) return;
    if (App_edit_internal(app)) {
        (void)App_edit_open(app, full, full, edited);
        return;
    }
    (void)sys_exec_sh_arg(EDITOR_SCRIPT, full, (char **)(uintptr_t)app->envp);
    ScreenBuffer *scr = (ScreenBuffer *)(uintptr_t)app->screen;
    scr->force_full = 1;
    reload_both_panes(app, nullptr);
}

void App_cmd_shell(App *app)
{
    char cwd[PATH_MAX];
    if (os_getcwd(cwd, PATH_MAX) < 0) cwd[0] = '\0';
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    static char dir[PATH_MAX];
    dm_local_dir(m, dir);
    (void)os_chdir(dir);
    (void)sys_exec_sh_arg("exec \"${SHELL:-/bin/sh}\"", nullptr, (char **)(uintptr_t)app->envp);
    if (cwd[0] != '\0') (void)os_chdir(cwd);
    ScreenBuffer *scr = (ScreenBuffer *)(uintptr_t)app->screen;
    scr->force_full = 1;
    reload_both_panes(app, nullptr);
}

static void open_transfer_dlg(App *app, uint32_t op_tag)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    if (op_tag == OP_COPY && m->virtual_mode == 2) {                 /* F5 inside an archive unpacks it */
        App_cmd_unpack(app);
        return;
    }
    if (op_tag == OP_MOVE && m->virtual_mode == 2) {                 /* F6 inside an archive renames the entry (app_arc_edit.c) */
        App_cmd_arc_rename(app);
        return;
    }
    if (op_tag == OP_COPY && m->virtual_mode == 0 &&
        ((DirModel *)(uintptr_t)get_inactive_pane(app)->model)->virtual_mode == 2) {   /* F5 towards an archive pane adds to it */
        App_cmd_arc_add(app);
        return;
    }
    if (dm_is_list(m) && ((DirModel *)(uintptr_t)get_inactive_pane(app)->model)->virtual_mode == 2) {
        App_set_status(app, i18n_get()->s[LS_stack_not_here], MSG_WARN);                                /* an archive takes files of one folder only */
        return;
    }
    if (((DirModel *)(uintptr_t)get_inactive_pane(app)->model)->virtual_mode == 2) {     /* its path is the archive file: that would be replaced */
        App_set_status(app, i18n_get()->s[LS_arc_only_copies], MSG_WARN);
        return;
    }
    if (DirModel_count_selected(m, nullptr) == 0) {
        FileEntry *fe = FilePane_get_selected_entry(pane);
        if (!fe) return;
        if (fe->flags & FE_IS_PARENT) {
            App_set_status(app, i18n_get()->s[LS_app_err_parent], MSG_WARN);
            return;
        }
    }
    FilePane *inact = get_inactive_pane(app);
    DirModel *im = (DirModel *)(uintptr_t)inact->model;
    const LangStrings *lang = i18n_get();
    int is_mv = (op_tag == OP_MOVE);
    const char *title = is_mv ? lang->s[LS_app_title_move] : lang->s[LS_app_title_copy];
    const char *prompt = is_mv ? lang->s[LS_app_prm_move] : lang->s[LS_app_prm_copy];
    open_input_dlg(app, title, prompt, im->path, op_tag);
}

void App_cmd_copy(App *app) { open_transfer_dlg(app, OP_COPY); }
void App_cmd_move(App *app) { open_transfer_dlg(app, OP_MOVE); }

void App_cmd_delete(App *app)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    if (m->virtual_mode == 2) {                                      /* F8 inside an archive deletes from it (app_arc_edit.c) */
        App_cmd_arc_delete(app);
        return;
    }
    if (App_remote_keeps(app)) return;
    size_t cnt = DirModel_count_selected(m, nullptr);
    const LangStrings *lang = i18n_get();
    if (cnt != 0) {
        char buf[128];
        buf[u64_to_dec((uint64_t)cnt, buf)] = '\0';
        (void)str_cat(buf, lang->s[LS_app_sel_items_sfx], sizeof buf);
        App_show_dialog(app, ConfirmDialog_new(app, lang->s[LS_app_title_delete], lang->s[LS_app_msg_del_many], buf, OP_DELETE));
        return;
    }
    FileEntry *fe = FilePane_get_selected_entry(pane);
    if (!fe) return;
    if (fe->flags & FE_IS_PARENT) {
        App_set_status(app, lang->s[LS_app_err_parent], MSG_WARN);
        return;
    }
    const char *name = DirModel_entry_name(m, fe);
    App_show_dialog(app, ConfirmDialog_new(app, lang->s[LS_app_title_delete], lang->s[LS_app_msg_del_one], name, OP_DELETE));
}
