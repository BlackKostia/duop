/* src/app/app_arc_edit.c - changing an archive from its pane (freestanding C23; include/duop_app_int.h; the engine is src/fs/arc_edit.c).
 *
 * In an archive pane F8 deletes the marked entries (or the one under the cursor) after a confirmation and F6 renames the entry under the cursor
 * ('/' in the new name moves it below the folder shown); F5 in a real folder towards an archive pane adds the marked files there (names the
 * archive holds are kept). Each runs in the TaskWorker as TASK_OP_ARCEDIT, which writes the archive again and replaces it atomically. When it
 * is done every pane that showed the archive leaves it and opens it again (in the same folder when it still exists and opens at once).
 * A nested archive and the formats that cannot be written (7z, iso, deb, ...) are refused with the reason before anything starts. */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_arc.h"
#include "duop_arcedit.h"
#include "duop_arcunpack.h"
#include "duop_arcvfs.h"
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_task.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

void task_status_errno(App *app, int64_t neg_errno);

enum { ESTALE_ = 116, EROFS_ = 30 };

static char g_edit_file[PATH_MAX];                                   /* the archive of the running edit, and the folders the panes showed */
static char g_edit_sub[2][PATH_MAX];

static DirModel *model_of(FilePane *p) { return (DirModel *)(uintptr_t)p->model; }

/* the archive of pane m when it can be changed (else the reason is on the status line and NULL) */
static const char *editable(App *app, const DirModel *m)
{
    const LangStrings *ls = i18n_get();
    bool nested = false;
    const char *file = arc_vfs_file(m, &nested);
    int t = arc_detect_file(file);
    if (nested) App_set_status(app, ls->s[LS_arc_edit_nested], MSG_WARN);
    else if (t != ARC_TAR && t != ARC_TGZ && t != ARC_TZST && t != ARC_ZIP) App_set_status(app, ls->s[LS_arc_edit_rofmt], MSG_WARN);
    else return file;
    app->need_redraw = 1;
    return nullptr;
}

/* the marked entries of m (or the one under the cursor; only that one with cursor_only) as "name\0name\0..." after `first` (with its NUL): bytes
 * used, *count */
static size_t entries(DirModel *m, FilePane *p, char *out, size_t cap, const char *first, bool cursor_only, uint32_t *count)
{
    size_t used = str_copy(out, first, cap) + 1;
    bool marked = !cursor_only && DirModel_count_selected(m, nullptr) > 0;
    FileEntry *cur = FilePane_get_selected_entry(p);
    *count = 0;
    for (uint64_t i = 0; i < m->count; i++) {
        FileEntry *fe = DirModel_get_entry(m, (intptr_t)i);
        if (!fe || (fe->flags & FE_IS_PARENT) || !(marked ? (fe->flags & FE_SELECTED) : fe == cur)) continue;
        const char *n = DirModel_entry_name(m, fe);
        size_t l = str_len(n) + 1;
        if (used + l > cap) break;
        __builtin_memcpy(out + used, n, l);
        used += l;
        (*count)++;
    }
    return used;
}

static size_t names_room(const DirModel *m)
{
    size_t total = PATH_MAX + 16;
    for (uint64_t i = 0; i < m->count; i++) {
        FileEntry *fe = DirModel_get_entry((DirModel *)m, (intptr_t)i);
        if (fe) total += str_len(DirModel_entry_name((DirModel *)m, fe)) + 1;
    }
    return total;
}

/* the job: the archive, folder + entries from pane p, the edit op, dst (new name / archive folder) */
static void launch(App *app, const char *archive, DirModel *m, FilePane *p, const char *first, uint32_t op, const char *dst)
{
    size_t cap = names_room(m);
    TaskJob *job = mem_alloc(sizeof *job + cap);
    if (!job) {
        task_status_errno(app, -ENOMEM);
        return;
    }
    mem_zero(job, sizeof *job);
    job->names_len = entries(m, p, job->names, cap, first, op == ARC_EDIT_RENAME, &job->count);
    if (!job->count) {
        App_set_status(app, i18n_get()->s[LS_app_err_parent], MSG_WARN);
        mem_free(job);
        return;
    }
    job->op = TASK_OP_ARCEDIT;
    job->join_dst = op;
    (void)str_copy(job->src_dir, archive, PATH_MAX);
    (void)str_copy(job->dst, dst, PATH_MAX);
    (void)str_copy(g_edit_file, archive, PATH_MAX);
    for (int k = 0; k < 2; k++) {                                     /* where each pane was, to come back after the edit */
        DirModel *pm = model_of(k ? (FilePane *)(uintptr_t)app->right_pane : (FilePane *)(uintptr_t)app->left_pane);
        bool nested;
        g_edit_sub[k][0] = 0;
        if (pm->virtual_mode == 2 && !str_cmp(arc_vfs_file(pm, &nested), archive) && !nested) (void)str_copy(g_edit_sub[k], arc_vfs_sub(pm), PATH_MAX);
    }
    g_task_run_hook = arc_task_run;
    App_task_launch(app, job);
    mem_free(job);
}

/* the entry under the cursor of an archive pane, or NULL with the reason shown */
static FileEntry *cursor_entry(App *app, FilePane *p)
{
    FileEntry *fe = FilePane_get_selected_entry(p);
    if (fe && !(fe->flags & FE_IS_PARENT)) return fe;
    App_set_status(app, i18n_get()->s[LS_app_err_parent], MSG_WARN);
    return nullptr;
}

void App_cmd_arc_delete(App *app)
{
    FilePane *p = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = model_of(p);
    size_t cnt = DirModel_count_selected(m, nullptr);
    if (!editable(app, m) || (!cnt && !cursor_entry(app, p))) return;
    const LangStrings *ls = i18n_get();
    char what[PATH_MAX];
    if (cnt) {
        what[u64_to_dec(cnt, what)] = 0;
        (void)str_cat(what, ls->s[LS_app_sel_items_sfx], sizeof what);
    } else {
        (void)str_copy(what, DirModel_entry_name(m, FilePane_get_selected_entry(p)), sizeof what);
    }
    app->active_dialog = (uint64_t)(uintptr_t)ConfirmDialog_new(app, ls->s[LS_arc_edit_title_del], ls->s[LS_arc_edit_msg_del], what, OP_ARCDEL);
    app->need_redraw = 1;
}

void App_cmd_arc_rename(App *app)
{
    FilePane *p = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = model_of(p);
    FileEntry *fe = editable(app, m) ? cursor_entry(app, p) : nullptr;
    if (!fe) return;
    const LangStrings *ls = i18n_get();
    app->active_dialog = (uint64_t)(uintptr_t)InputDialog_new(app, ls->s[LS_arc_edit_title_ren], ls->s[LS_arc_edit_prm_ren], DirModel_entry_name(m, fe), OP_ARCREN);
    app->need_redraw = 1;
}

void App_cmd_arc_add(App *app)
{
    FilePane *p = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = model_of(p), *am = model_of(get_inactive_pane(app));
    if (!editable(app, am) || (!DirModel_count_selected(m, nullptr) && !cursor_entry(app, p))) return;
    const LangStrings *ls = i18n_get();
    char where[PATH_MAX];
    size_t n = str_copy(where, path_basename(arc_vfs_file(am, &(bool){false})), sizeof where);
    if (arc_vfs_sub(am)[0] && n + 1 < sizeof where) {
        where[n++] = '/';
        (void)str_copy(where + n, arc_vfs_sub(am), sizeof where - n);
    }
    app->active_dialog = (uint64_t)(uintptr_t)ConfirmDialog_new(app, ls->s[LS_arc_edit_title_add], ls->s[LS_arc_edit_msg_add], where, OP_ARCADD);
    app->need_redraw = 1;
}

void App_arc_delete_confirm(App *app)
{
    FilePane *p = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = model_of(p);
    const char *file = m->virtual_mode == 2 ? editable(app, m) : nullptr;
    if (file) launch(app, file, m, p, arc_vfs_sub(m), ARC_EDIT_DELETE, "");
}

void App_arc_rename_confirm(App *app, const char *text)
{
    FilePane *p = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = model_of(p);
    const char *file = m->virtual_mode == 2 && text && text[0] ? editable(app, m) : nullptr;
    if (file) launch(app, file, m, p, arc_vfs_sub(m), ARC_EDIT_RENAME, text);   /* only the entry under the cursor */
}

void App_arc_add_confirm(App *app)
{
    FilePane *p = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = model_of(p), *am = model_of(get_inactive_pane(app));
    const char *file = am->virtual_mode == 2 && m->virtual_mode == 0 ? editable(app, am) : nullptr;
    if (file) launch(app, file, m, p, m->path, ARC_EDIT_ADD, arc_vfs_sub(am));
}

/* the status line for the result of an edit */
static void done_status(App *app, int64_t result)
{
    const LangStrings *ls = i18n_get();
    uint32_t slot = result == -ESTALE_ ? LS_arc_edit_stale : result == -EBADMSG ? LS_arc_edit_damaged : result == -EOPNOTSUPP ? LS_arc_edit_unsup
                  : result == -EEXIST ? LS_arc_edit_exists : result == -EROFS_ ? LS_arc_edit_rofmt : 0;
    if (slot) {
        App_set_status(app, ls->s[slot], MSG_ERR);
    } else if (result) {
        task_status_errno(app, result);
    } else if (g_task_skipped) {
        char msg[256];
        size_t n = str_copy(msg, ls->s[LS_arc_edit_kept], sizeof msg);
        msg[n + u64_to_dec(g_task_skipped, msg + n)] = 0;
        App_set_status(app, msg, MSG_WARN);
    } else {
        App_set_status(app, ls->s[LS_arc_edit_done], MSG_OK);
    }
}

void App_arc_edit_done(App *app, int64_t result)
{
    for (int k = 0; k < 2 && !g_keeper; k++) {
        FilePane *p = k ? (FilePane *)(uintptr_t)app->right_pane : (FilePane *)(uintptr_t)app->left_pane;
        DirModel *m = model_of(p);
        bool nested;
        if (m->virtual_mode != 2 || str_cmp(arc_vfs_file(m, &nested), g_edit_file)) {
            if (m->virtual_mode == 0) (void)DirModel_reload(m);        /* the folder holding the archive: its size and time changed */
            continue;
        }
        int cur = arc_leave_model(m);                                  /* the pane showed the old archive: open it again */
        p->cursor = cur > 0 ? (uint32_t)cur : 0;
        p->scroll = 0;
        if (arc_open_entry(app, p) && m->virtual_mode == 2 && arc_vfs_goto(m, g_edit_sub[k])) p->cursor = 0;
        FilePane_ensure_visible(p);
    }
    done_status(app, result);
}
