/* src/app/app_tabs.c - keyboard tab switching for the active pane (freestanding C23).
 *
 * Ctrl+T / Ctrl+W open and close tabs (src/app/app_keys.c); these cycle the active
 * tab with Ctrl+PgDn / Ctrl+PgUp so every tab is reachable without the mouse. */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_ui.h"

static void app_tab_cycle(App *app, int dir)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    int count = (int32_t)pane->tab_count;
    if (count <= 1) return;                                   /* nothing to switch to */
    int idx = ((int32_t)pane->active_tab + dir + count) % count;
    if (!FilePane_tab_switch(pane, idx)) return;
    App_sync_preview(app);
    app->need_redraw = 1;
}

void App_cmd_tab_next(App *app) { app_tab_cycle(app, 1); }
void App_cmd_tab_prev(App *app) { app_tab_cycle(app, -1); }
