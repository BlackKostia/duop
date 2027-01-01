/* src/app/app_view.c - F3 file viewer dispatch (image "Open as" dialog vs direct viewer)
 * and Alt+V preview mode cycle (freestanding C23; replaces src/app/app_view.s,
 * kept as tests/harness/app_view_reference.s). */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_img.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_ui.h"

/* A member extracted from an archive for F3 is a temp file in the private temp dir. It must outlive the "View as"
 * dialog (which may hand off to the viewer), so ownership is tracked by the owning dialog's pointer rather than
 * unlinked eagerly: App_close_dialog reports every close, and the file goes when its owner (or its handoff) closes. */
static char g_view_temp[PATH_MAX];
static uint64_t g_view_temp_dlg;
static uint64_t g_view_copy;                                          /* the viewer (or the "View as" dialog before it) of any such copy */

static void view_temp_drop(void)
{
    if (g_view_temp[0]) (void)os_unlinkat(AT_FDCWD, g_view_temp, 0);
    g_view_temp[0] = 0;
    g_view_temp_dlg = 0;
}

void App_view_is_copy(const App *app) { g_view_copy = app->active_dialog; }

int App_view_copy(App *app, const void *viewer)
{
    (void)app;
    return g_view_copy && g_view_copy == (uint64_t)(uintptr_t)viewer;
}

void App_view_temp_adopt(App *app, const char *path)
{
    App_view_is_copy(app);
    view_temp_drop();                                                  /* a previous one never reached a close */
    if (!app->active_dialog) { (void)os_unlinkat(AT_FDCWD, path, 0); return; }   /* no viewer opened: remove now */
    (void)str_copy(g_view_temp, path, sizeof g_view_temp);
    g_view_temp_dlg = app->active_dialog;
}

void App_view_temp_handoff(uint64_t from_dlg, uint64_t to_dlg)
{
    if (g_view_copy == from_dlg) g_view_copy = to_dlg;
    if (g_view_temp_dlg && g_view_temp_dlg == from_dlg) g_view_temp_dlg = to_dlg;
}

void App_view_temp_on_close(uint64_t dlg)
{
    if (g_view_copy == dlg) g_view_copy = 0;
    if (g_view_temp_dlg && g_view_temp_dlg == dlg) view_temp_drop();
}

void App_open_viewer(App *app, const char *path)
{
    App_arc_limits_init();                                             /* a compressed file is unpacked within them */
    uint8_t head[32];
    size_t n = 0;
    (void)fs_read_file_head(path, head, sizeof head, &n);
    int fmt = img_detect(head, n, path);
    if (fmt) app->active_dialog = (uint64_t)(uintptr_t)ViewAsDialog_new(app, path, fmt);
    else app->active_dialog = (uint64_t)(uintptr_t)ViewerDialog_new(app, path);
    app->need_redraw = 1;
}

void App_view_as_done(App *app, ViewAsDialog *dlg)
{
    ViewerDialog *v = ViewerDialog_new(app, (const char *)dlg->path);
    if (!v) return;
    ViewerDialog_set_mode(v, (int)dlg->choice);
    app->active_dialog = (uint64_t)(uintptr_t)v;
    App_view_temp_handoff((uint64_t)(uintptr_t)dlg, app->active_dialog);   /* the viewer, not this dialog, now owns the temp */
    app->need_redraw = 1;
}

int App_cmd_view_mode(App *app)
{
    if (app->right_mode == RIGHT_MODE_PREVIEW)
        PreviewPane_cycle_mode((PreviewPane *)(uintptr_t)app->preview_pane);
    return 1;
}
