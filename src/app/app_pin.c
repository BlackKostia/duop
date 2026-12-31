/* src/app/app_pin.c - a question about files is answered for the files it was asked about (freestanding C23).
 *
 * A dialog names the entry under the cursor or counts the marked ones, and Enter acts on what is there then. While such a dialog is open the
 * panes do not read their folders again: that would drop the marks and move the cursor to a neighbour. What was chosen is also digested when
 * the dialog opens, and if it is not the same at the answer, nothing is done. */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_arcvfs.h"
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_seu.h"
#include "duop_ui.h"

static struct {
    const Dialog *dlg;                                                 /* the open question, else NULL */
    uint64_t sum;
    bool stale;                                                        /* a pane is to be read again after it */
} g;

static bool about_files(const Dialog *d)
{
    switch (d->op_tag) {
    case OP_RENAME: case OP_COPY: case OP_MOVE: case OP_DELETE: case OP_SYMLINK: case OP_HARDLINK:
    case OP_PACK: case OP_UNPACK: case OP_ARCDEL: case OP_ARCREN: case OP_ARCADD: return true;
    default: return false;
    }
}

static uint64_t mix(uint64_t h, const char *s) { return (h ^ seu_fingerprint(s)) * 0x9E3779B97F4A7C15ull; }

static uint64_t folder(uint64_t h, const FilePane *p)
{
    const DirModel *m = (const DirModel *)(uintptr_t)p->model;
    h = mix(h + m->virtual_mode, (const char *)m->path);
    return m->virtual_mode == 2 ? mix(h, arc_vfs_sub(m)) : h;
}

static uint64_t chosen(App *app)
{
    const FilePane *p = (const FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = (DirModel *)(uintptr_t)p->model;
    uint64_t h = folder(folder(app->active_pane == app->left_pane, p), get_inactive_pane(app));
    bool marked = DirModel_count_selected(m, nullptr) > 0;
    for (uint64_t i = marked ? 0 : p->cursor; i < m->count; i++) {
        const FileEntry *e = DirModel_get_entry(m, (intptr_t)i);
        if (e && (!marked || (e->flags & FE_SELECTED))) h = mix(h, DirModel_entry_name(m, e));
        if (!marked) break;
    }
    return h;
}

void App_pin_tick(App *app)
{
    const Dialog *d = (const Dialog *)(uintptr_t)app->active_dialog;
    if (d && about_files(d)) {
        if (g.dlg != d) g.sum = chosen(app);
        g.dlg = d;
        return;
    }
    g.dlg = nullptr;
    if (!g.stale) return;
    g.stale = false;
    App_reload_panes(app, nullptr);
}

bool App_pin_holds(const App *app)
{
    return g.dlg && app->active_dialog == (uint64_t)(uintptr_t)g.dlg;
}

bool App_pin_later(const App *app)
{
    if (!App_pin_holds(app)) return false;
    g.stale = true;
    return true;
}

bool App_pin_answer(App *app, const Dialog *dlg)
{
    bool same = g.dlg != dlg || g.sum == chosen(app);
    g.dlg = nullptr;
    return same;
}
