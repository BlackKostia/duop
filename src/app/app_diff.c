/* src/app/app_diff.c - "Compare two files" of the palette: the files under the cursors of the two panes (freestanding C23). */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_diff.h"
#include "duop_fs.h"
#include "duop_pal.h"
#include "duop_pkg.h"
#include "duop_stack.h"
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

typedef struct { char path[PATH_MAX], name[PATH_MAX]; bool temp, ask; } Side;   /* the file to read, what to call it, whether it is our copy; ask: a provider has it */
static Side *g_two;                                                    /* the comparison that waits for a provider */

/* the file under the pane's cursor; a member of an archive or of an extension's pane as a temporary copy. False: the status line says why */
static bool pane_file(App *app, FilePane *pane, Side *s)
{
    const LangStrings *ls = i18n_get();
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    const FileEntry *fe = FilePane_get_selected_entry(pane);
    s->temp = s->ask = false;
    if (!fe || (fe->flags & (FE_IS_DIR | FE_LINK_DIR))) {
        App_set_status(app, ls->s[LS_diff_need], MSG_WARN);
        return false;
    }
    if (m->virtual_mode == 2) {
        if (path_join(s->name, (const char *)m->path, DirModel_entry_name(m, fe), PATH_MAX) < 0)
            (void)str_copy(s->name, DirModel_entry_name(m, fe), PATH_MAX);
        int rc = arc_extract_selected(pane, s->path);
        s->temp = rc == 0;
        if (rc == -EFBIG && App_arc_materialize(app, pane)) return false;   /* unpacked in the worker first */
        if (App_secret_wanted(app, rc, App_cmd_diff_files)) return false;
        if (rc) App_set_status(app, ls->s[rc == -EOPNOTSUPP || rc == -EACCES ? LS_arc_member_unsupported : LS_arc_member_bad], MSG_ERR);
        return rc == 0;
    }
    if (entry_full_path(s->path, m, fe) < 0) {
        App_set_status(app, fs_errno_message(-ENAMETOOLONG), MSG_ERR);
        return false;
    }
    (void)str_copy(s->name, s->path, PATH_MAX);
    s->ask = m->virtual_mode == 3;
    return true;
}

static void show(App *app, const Side *s)
{
    const LangStrings *ls = i18n_get();
    TextDiff d;
    uint64_t where = 0;
    int r = text_diff_open(s[0].path, s[1].path, &d, &where);
    switch (r) {
    case DIFF_OK: {
        Dialog *dlg = DiffDialog_new(app, &d, s[0].name, s[1].name);
        if (dlg) app->active_dialog = (uint64_t)(uintptr_t)dlg;
        else App_set_status(app, fs_errno_message(-ENOMEM), MSG_ERR);
        break;
    }
    case DIFF_SAME: App_set_status(app, ls->s[LS_diff_same], MSG_OK); break;
    case DIFF_BINARY: App_stack_status(app, LS_diff_binary, where, MSG_WARN); break;
    case DIFF_TOO_BIG: App_set_status(app, ls->s[LS_diff_too_big], MSG_WARN); break;
    case DIFF_TOO_FAR: App_set_status(app, ls->s[LS_diff_too_far], MSG_WARN); break;
    case -EINVAL: App_set_status(app, ls->s[LS_diff_need], MSG_WARN); break;   /* a pipe, a device */
    default: App_set_status(app, fs_errno_message(r), MSG_ERR); break;
    }
}

static void drop(void)
{
    for (int k = 0; k < 2; k++)
        if (g_two[k].temp) (void)os_unlinkat(AT_FDCWD, g_two[k].path, 0);      /* mapped by now, or not needed */
    mem_free(g_two);
    g_two = nullptr;
}

static void go_on(App *app);

static void got(App *app, const char *tmp, int err)
{
    if (err) {
        drop();
        return;
    }
    Side *s = &g_two[g_two[0].ask ? 0 : 1];
    (void)str_copy(s->path, tmp, PATH_MAX);
    s->temp = true;
    s->ask = false;
    go_on(app);
}

/* the next file a provider has to give, one after the other; with both here, the window */
static void go_on(App *app)
{
    for (int k = 0; k < 2; k++) {
        if (!g_two[k].ask) continue;
        App_vfs_read(app, g_two[k].name, got);
        return;
    }
    show(app, g_two);
    drop();
}

void App_cmd_diff_files(App *app)
{
    if (g_two) (void)App_vfs_cancel(app);                              /* asked anew: got() drops the old one */
    app->need_redraw = 1;
    g_two = mem_alloc(2 * sizeof *g_two);
    if (!g_two) {
        App_set_status(app, fs_errno_message(-ENOMEM), MSG_ERR);
        return;
    }
    g_two[0].temp = g_two[1].temp = false;
    if (pane_file(app, (FilePane *)(uintptr_t)app->left_pane, &g_two[0]) && pane_file(app, (FilePane *)(uintptr_t)app->right_pane, &g_two[1])) go_on(app);
    else drop();
}
