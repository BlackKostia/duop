/* src/app/app_locks.c - Alt+O: which programs hold the file under the cursor (freestanding C23; include/duop_locks.h). */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_locks.h"
#include "duop_pal.h"
#include "duop_stack.h"
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

void App_cmd_locks(App *app)
{
    FilePane *pane = (FilePane *)(uintptr_t)app->active_pane;
    const DirModel *m = (const DirModel *)(uintptr_t)pane->model;
    const FileEntry *fe = FilePane_get_selected_entry(pane);
    char path[PATH_MAX];
    int err = 0;
    if (m->virtual_mode == 3 || (!fe && dm_is_list(m))) {
        App_set_status(app, i18n_get()->s[LS_lk_not_here], MSG_WARN);
        return;
    }
    if (m->virtual_mode == 2 || !fe || (fe->flags & FE_IS_PARENT)) (void)str_copy(path, (const char *)m->path, sizeof path);   /* the archive; on "..": the folder shown */
    else if (entry_full_path(path, m, fe) < 0) err = -ENAMETOOLONG;
    Dialog *d = err ? nullptr : LocksDialog_new(app, path, &err);
    if (d) app->active_dialog = (uint64_t)(uintptr_t)d;
    else App_set_status(app, fs_errno_message(err), MSG_ERR);
    app->need_redraw = 1;
}
