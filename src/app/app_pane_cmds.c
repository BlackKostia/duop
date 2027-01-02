/* src/app/app_pane_cmds.c - pane commands that were reachable only with the mouse, now keyed too
 * (freestanding C23): sort by column (Ctrl+S) and reverse order (Alt+R), copy the path to the
 * clipboard (Ctrl+Y), and scroll the Preview pane (Alt+Up / Alt+Down). */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_config.h"
#include "duop_fs.h"
#include "duop_stack.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

void App_cmd_sort(App *app)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    m->sort_mode = (m->sort_mode + 1) % (SORT_EXT + 1);          /* NAME -> SIZE -> MTIME -> EXT -> NAME */
    m->sort_desc = 0;
    uint32_t at = FilePane_cursor_entry(pane);
    DirModel_sort(m);
    FilePane_cursor_to(pane, at);
    App_sync_preview(app);
    app->need_redraw = 1;
}

void App_cmd_sort_rev(App *app)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    m->sort_desc ^= 1;
    uint32_t at = FilePane_cursor_entry(pane);
    DirModel_sort(m);
    FilePane_cursor_to(pane, at);
    App_sync_preview(app);
    app->need_redraw = 1;
}

void App_cmd_copy_path(App *app)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    DirModel *m = (DirModel *)(uintptr_t)pane->model;
    if ((uint64_t)pane->cursor >= m->count) return;
    char *buf = mem_alloc(PATH_MAX);
    if (!buf) return;
    if (entry_full_path(buf, m, &m->entries[m->order[pane->cursor]]) >= 0) {
        osc52_copy_text(buf);
        App_set_status(app, i18n_get()->s[LS_msg_copied_path], MSG_INFO);
        app->need_redraw = 1;
    }
    mem_free(buf);
}

static void app_preview_scroll(App *app, int delta)
{
    if (app->right_mode != RIGHT_MODE_PREVIEW) return;          /* only the Preview pane scrolls this way */
    PreviewPane_scroll((PreviewPane *)(uintptr_t)app->preview_pane, delta);
    app->need_redraw = 1;
}

void App_cmd_preview_up(App *app) { app_preview_scroll(app, -3); }
void App_cmd_preview_down(App *app) { app_preview_scroll(app, 3); }
