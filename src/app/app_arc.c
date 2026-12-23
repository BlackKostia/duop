/* src/app/app_arc.c - App/FilePane glue for Archive VFS navigation and extraction
 * (freestanding C23; replaces src/app/app_arc.s, kept as tests/harness/app_arc_reference.s). */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_arc.h"
#include "duop_arcvfs.h"
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_pal.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

int arc_nav_up(FilePane *fp)
{
    int idx = arc_nav_up_model((DirModel *)(uintptr_t)fp->model);
    if (idx < 0) return 0;
    fp->cursor = (uint32_t)idx;
    fp->scroll = 0;
    FilePane_ensure_visible(fp);
    return 1;
}

/* what the archive layer's answer r means for the pane and the status line: 1 when it was an archive's business (entered a folder / archive, went up, said why not,
 * started the background open), 0 when the entry is no archive. A negative r is the -errno of a failed background open. */
static void enter_again(App *app) { (void)arc_handle_enter(app); }

int arc_entered(App *app, FilePane *ap, int r)
{
    if (r == 0) return 0;
    if (r < 0) {
        task_status_errno(app, r);
        return 1;
    }
    if (r == ARC_ENTER_LOCKED || r == ARC_ENTER_WRONG_KEY) return App_secret_wanted(app, r == ARC_ENTER_LOCKED ? -ENOKEY : -EKEYREJECTED, enter_again);
    if (r == ARC_ENTER_BACKGROUND) return 1;                         /* the worker runs: the progress dialog and arc_enter_finish follow */
    if (r == ARC_ENTER_NEED_DATA) {                                  /* a nested archive in a lazy one, too far in: unpack the outer one first */
        if (!App_arc_materialize(app, ap)) App_set_status(app, i18n_get()->s[LS_arc_too_big], MSG_WARN);
        return 1;
    }
    if (r >= 4) {                                                    /* an archive that cannot be entered: say why instead of opening it as a file */
        const LangStrings *lang = i18n_get();
        App_set_status(app, r == 5 ? lang->s[LS_arc_too_big] : r == 6 ? lang->s[LS_arc_format_unsupported] : lang->s[LS_arc_not_archive], MSG_WARN);
        app->need_redraw = 1;
        return 1;
    }
    if (r == 2) {
        (void)arc_nav_up(ap);
    } else {
        ap->cursor = 0;
        ap->scroll = 0;
        if (r == 3) App_set_status(app, i18n_get()->s[LS_arc_truncated], MSG_OK);
    }
    app->need_redraw = 1;
    return 1;
}

/* the entry under the cursor of `ap` as an archive: 1 when the archive layer took it (entered a folder / archive, went up, said why not), 0 when it is no archive */
int arc_open_entry(App *app, FilePane *ap)
{
    FileEntry *e = FilePane_get_selected_entry(ap);
    return arc_entered(app, ap, App_arc_enter(app, ap, e));
}

int arc_handle_enter(App *app) { return arc_open_entry(app, (FilePane *)(uintptr_t)app->active_pane); }

int arc_extract_selected(FilePane *fp, char *out_tmp_path)
{
    FileEntry *e = FilePane_get_selected_entry(fp);
    return (int)arc_extract_entry((DirModel *)(uintptr_t)fp->model, e, out_tmp_path);   /* 0 or -errno */
}
