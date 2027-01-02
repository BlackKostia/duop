/* src/app/app_tabs.c - keyboard tab switching for the active pane (freestanding C23).
 *
 * Ctrl+T / Ctrl+W open and close tabs (src/app/app_keys.c); these cycle the active
 * tab with Ctrl+PgDn / Ctrl+PgUp and go straight to one with Alt+1 .. Alt+9. */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_arcvfs.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"

/* the folder of the archive file, and into it: 0, 1 when it is unpacked first, or why not */
static intptr_t open_archive(App *app, FilePane *pane, const char *file, const char *sub)
{
    static char dir[PATH_MAX];
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    path_dirname(file, dir, sizeof dir);
    intptr_t r = DirModel_chdir(m, dir);
    if (r < 0) return r;
    intptr_t at = DirModel_find_by_name(m, path_basename(file));
    pane->cursor = at > 0 ? (uint32_t)at : 0;
    pane->scroll = 0;
    if (at < 0) return -ENOENT;
    if (!arc_open_entry(app, pane)) return -ENOTDIR;
    if (m->virtual_mode != 2) return 1;
    if (arc_vfs_goto(m, sub)) pane->cursor = 0;
    return 0;
}

int App_place(App *app, FilePane *pane, const char *path, const char *sub, intptr_t why)
{
    if (App_vfs_goto(app, pane, path)) return 1;
    return why == -ENOTDIR ? (int)open_archive(app, pane, path, sub) : (int)why;
}

/* what DirModel_chdir could not show: an address (1: asked for, the answer comes later), an archive, or a folder that is gone - then the nearest one
 * that is left, and the status line names the reason */
int App_tab_place(App *app, FilePane *pane, const char *path, const char *sub, intptr_t why)
{
    int r = App_place(app, pane, path, sub, why);
    if (r >= 0) return r;
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    static char dir[PATH_MAX];
    (void)str_copy(dir, path, sizeof dir);
    while (dir[0] == '/' && dir[1]) {
        path_dirname(dir, dir, sizeof dir);
        if (DirModel_chdir(m, dir) >= 0) break;
    }
    pane->cursor = pane->scroll = 0;
    task_status_errno(app, r);
    return 0;
}

void App_cmd_tab_go(App *app, int idx)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    if (idx == (int32_t)pane->active_tab || !FilePane_tab_switch(pane, idx)) return;      /* there already, or no such tab */
    App_sync_preview(app);
    app->need_redraw = 1;
}

static void app_tab_cycle(App *app, int dir)
{
    const FilePane *pane = (const FilePane *)(uintptr_t)app->active_pane;
    int count = (int32_t)pane->tab_count;
    if (count == 0) return;
    App_cmd_tab_go(app, ((int32_t)pane->active_tab + dir + count) % count);
}

void App_cmd_tab_next(App *app) { app_tab_cycle(app, 1); }
void App_cmd_tab_prev(App *app) { app_tab_cycle(app, -1); }
