/* src/app/app_stack.c - the commands of the Drop Stack (freestanding C23).
 *
 * Alt+X puts the marked entries of the active pane (else the one under the cursor) on the stack, or takes them off when all of them are there;
 * Alt+Z shows the stack in the active pane and leaves it again; Alt+Shift+X empties it. The files themselves are never touched here: F5 / F6 /
 * F8 on the entries of a stack pane go through App_stack_task (app_stack_task.c). */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_stack.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

void App_stack_status(App *app, int slot, uint64_t n, int kind)
{
    char msg[256];
    size_t at = str_copy(msg, i18n_get()->s[slot], sizeof msg - 24);
    (void)u64_to_dec(n, msg + at);
    App_set_status(app, msg, kind);
}

bool App_stack_refuse(App *app)
{
    const DirModel *m = (const DirModel *)(uintptr_t)((FilePane *)(uintptr_t)app->active_pane)->model;
    if (m->virtual_mode != DM_STACK) return false;
    App_set_status(app, i18n_get()->s[LS_stack_not_here], MSG_WARN);
    return true;
}

static void refresh_stack_panes(App *app)
{
    FilePane *panes[2] = {(FilePane *)(uintptr_t)app->left_pane, (FilePane *)(uintptr_t)app->right_pane};
    for (int i = 0; i < 2; i++)
        if (((DirModel *)(uintptr_t)panes[i]->model)->virtual_mode == DM_STACK) FilePane_reload_keep_cursor(panes[i], nullptr);
    App_sync_preview(app);
    app->need_redraw = 1;
}

/* the entry i of the listing when the command is about it: marked, or under the cursor when nothing is marked */
static FileEntry *chosen(DirModel *m, const FilePane *pane, bool marked, uint64_t i)
{
    FileEntry *e = DirModel_get_entry(m, (intptr_t)i);
    if (!e || (e->flags & FE_IS_PARENT)) return nullptr;
    return (marked ? (e->flags & FE_SELECTED) != 0 : i == pane->cursor) ? e : nullptr;
}

typedef enum { ALL_THERE, ADD, REMOVE } Pass;

/* one pass over the chosen entries: ALL_THERE counts those not on the stack yet; the others count what they changed, or stop at -errno */
static int64_t pass(DirModel *m, const FilePane *pane, bool marked, Pass what, char *path)
{
    int64_t n = 0;
    for (uint64_t i = 0; i < m->count; i++) {
        FileEntry *e = chosen(m, pane, marked, i);
        if (!e) continue;
        int64_t r = entry_full_path(path, m, e);
        if (r < 0) return r;
        if (what == ALL_THERE) {
            n += !drop_stack_has(path);
        } else if (what == REMOVE) {
            n += drop_stack_remove(path);
        } else {
            int a = drop_stack_add(path);
            if (a < 0) return a;
            n += a;
        }
    }
    return n;
}

void App_cmd_stack_toggle(App *app)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    if (m->virtual_mode == 2 || m->virtual_mode == 3) {
        App_set_status(app, i18n_get()->s[LS_stack_only_files], MSG_WARN);
        return;
    }
    bool marked = DirModel_count_selected(m, nullptr) > 0;
    if (!marked && !chosen(m, pane, false, pane->cursor)) return;
    char path[PATH_MAX];
    int64_t missing = pass(m, pane, marked, ALL_THERE, path);
    uint32_t before = drop_stack_count();
    int64_t n = missing > 0 ? pass(m, pane, marked, ADD, path) : missing < 0 ? missing : pass(m, pane, marked, REMOVE, path);
    if (n == -ENOSPC) App_stack_status(app, LS_stack_full, drop_stack_count() - before, MSG_WARN);
    else if (n < 0) App_set_status(app, fs_errno_message((int)n), MSG_ERR);
    else App_stack_status(app, missing ? LS_stack_added : LS_stack_removed, (uint64_t)n, MSG_OK);
    if (!marked && m->virtual_mode != DM_STACK) {                      /* on to the next entry, as Space does */
        pane->cursor++;
        FilePane_ensure_visible(pane);
    }
    refresh_stack_panes(app);
}

void App_cmd_stack_open(App *app)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    if (m->virtual_mode == DM_STACK) {
        FilePane_enter_parent(pane);
    } else if (m->virtual_mode == 2 || m->virtual_mode == 3) {         /* their listing belongs to a context that only ".." leaves */
        App_set_status(app, i18n_get()->s[LS_stack_only_files], MSG_WARN);
        return;
    } else if (!drop_stack_count()) {
        App_set_status(app, i18n_get()->s[LS_stack_empty], MSG_INFO);
        return;
    } else {
        m->filter[0] = 0;
        int r = drop_stack_populate(m);
        if (r < 0) App_set_status(app, fs_errno_message(r), MSG_ERR);
        pane->cursor = m->count > 1;
        pane->scroll = 0;
        FilePane_ensure_visible(pane);
    }
    App_sync_preview(app);
    app->need_redraw = 1;
}

void App_cmd_stack_clear(App *app)
{
    drop_stack_clear();
    App_set_status(app, i18n_get()->s[LS_stack_cleared], MSG_OK);
    refresh_stack_panes(app);
}
