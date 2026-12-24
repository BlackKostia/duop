/* src/app/app_edit.c - F4: the editor of Duop, or $EDITOR (freestanding C23; include/duop_edit.h). */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_config.h"
#include "duop_edit.h"
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_sys.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

bool App_edit_internal(const App *app)
{
    if (g_cfg_editor) return g_cfg_editor == CFG_EDITOR_INTERNAL;
    const char *own = env_getenv((char **)(uintptr_t)app->envp, "EDITOR");
    return !own || !*own;
}

bool App_edit_open(App *app, const char *path, const char *title, void (*done)(App *app))
{
    Dialog *d;
    int r = EditDialog_new(app, path, title, done, &d);
    if (!r) {
        app->active_dialog = (uint64_t)(uintptr_t)d;
        app->need_redraw = 1;
        return true;
    }
    if (r == EDIT_BINARY || r == -EFBIG) App_set_status(app, i18n_get()->s[r == EDIT_BINARY ? LS_ed_binary : LS_ed_big], MSG_WARN);
    else task_status_errno(app, r);
    return false;
}

void App_edit_end(App *app)
{
    g_edit_home = env_getenv((char **)(uintptr_t)app->envp, "HOME");
    edit_dialog_rescue((Dialog *)(uintptr_t)app->active_dialog);
    edit_clip_free();
    copy_meta_end();
}
