/* src/app/app_arc_open.c - Enter on a compressed archive: the TaskWorker unpacks it while the UI keeps running (freestanding C23).
 *
 * arc_enter_begin (src/fs/arc_open_bg.c) prepares the unlinked temporary file; this starts the worker (TASK_OP_ARCOPEN: progress dialog after
 * 300 ms, Esc / Cancel stops it) and remembers which pane asked. When the worker is reaped (task_finalize) App_arc_open_done enters the archive
 * in that pane - unless the user went to another folder meanwhile - or says why not. While a worker is busy with something else (a copy, an
 * unpack) the open is synchronous as before, with the smaller per-codec limits. A repeated Enter during the open does nothing. An archive entered
 * before opens from the index cache without the worker; App_arc_materialize runs the same worker for such a lazy archive when a member lies too far in,
 * and the pane keeps its folder while the data arrives. */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_arccache.h"
#include "duop_arclimits.h"
#include "duop_arcunpack.h"
#include "duop_arcvfs.h"
#include "duop_classes.h"
#include "duop_config.h"
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_task.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

static ArcOpening g_open;                      /* the open in flight (g_open_busy) */
static FilePane *g_open_pane;
static bool g_open_busy;
static bool g_open_materialize;                /* the open in flight gives the data to the lazy archive the pane shows (arc_materialize_begin) */

/* arc_open_max_mb, arc_mem_limit_mb and arc_bomb_ratio of duoprc reach the archive layer once, before the first archive is touched (workers fork afterwards) */
void App_arc_limits_init(void)
{
    static bool done;
    if (done) return;
    done = true;
    const Config *c = config_get();
    arc_limits_set(c->arc_open_max_mb, c->arc_mem_limit_mb, c->arc_bomb_ratio);
    if (c->arc_open_max_mb) g_arc_lazy_cap = ((uint64_t)c->arc_open_max_mb << 20) / 4;   /* a smaller open limit decodes less in the UI too */
}

/* starts the worker for the prepared open: true when it runs (the status line already tells why not otherwise) */
static bool launch(App *app)
{
    TaskJob *job = mem_alloc(sizeof *job + 16);
    if (!job) {
        task_status_errno(app, -ENOMEM);
        return false;
    }
    mem_zero(job, sizeof *job + 16);
    job->op = TASK_OP_ARCOPEN;
    job->count = (uint32_t)g_open.fd;
    job->join_dst = (uint32_t)g_open.type | (g_open.stream ? ARC_OPEN_STREAM : 0) | (g_open.keyed ? ARC_OPEN_KEYED : 0);
    (void)str_copy(job->src_dir, g_open.file, PATH_MAX);
    g_task_run_hook = arc_task_run;
    App_task_launch(app, job);
    mem_free(job);
    return app->task_active != 0;
}

int App_arc_enter(App *app, FilePane *ap, const FileEntry *ent)
{
    DirModel *m = (DirModel *)(uintptr_t)ap->model;
    App_arc_limits_init();
    if (g_open_busy) return ARC_ENTER_BACKGROUND;                  /* Enter again while the archive is unpacked: nothing more to do */
    if (fs_task_is_active()) return arc_enter_model(m, ent);        /* the worker is busy with something else: open it here */
    int r = arc_enter_begin(m, ent, &g_open);
    if (r != ARC_ENTER_BACKGROUND) return r;
    if (!launch(app)) {
        arc_opening_abort(&g_open);
        return ARC_ENTER_BACKGROUND;                               /* handled: the status line has the reason */
    }
    g_open_busy = true;
    g_open_pane = ap;
    return ARC_ENTER_BACKGROUND;
}

bool App_arc_materialize(App *app, FilePane *ap)
{
    if (g_open_busy) return true;                                  /* already unpacking: the progress dialog shows it */
    DirModel *m = (DirModel *)(uintptr_t)ap->model;
    if (fs_task_is_active()) {                                     /* only one worker: say so instead of blocking the UI on the decode */
        if (m->virtual_mode != 2 || !arc_source_grows(&((ArcVfs *)m->arc_ctx)->src)) return false;
        App_set_status(app, i18n_get()->s[LS_err_busy], MSG_WARN);
        return true;
    }
    int r = arc_materialize_begin(m, &g_open);
    if (r == 0) return false;
    if (r < 0) {
        task_status_errno(app, r);
        return true;
    }
    if (!launch(app)) {
        arc_opening_abort(&g_open);
        return true;
    }
    g_open_busy = g_open_materialize = true;
    g_open_pane = ap;
    return true;
}

void App_arc_open_done(App *app, int64_t result)
{
    if (!g_open_busy) return;
    g_open_busy = false;
    FilePane *ap = g_open_pane;
    if (g_open_materialize) {
        g_open_materialize = false;
        int r = arc_materialize_finish((DirModel *)(uintptr_t)ap->model, &g_open, result);
        if (r == 1 && App_secret_resume(app, true)) return;           /* what waited for the password goes on */
        if (r == 1) App_set_status(app, i18n_get()->s[LS_arc_ready], MSG_OK);
        else if (r != 0) (void)arc_entered(app, ap, r);
        (void)App_secret_resume(app, false);
        app->need_redraw = 1;
        return;
    }
    int r = arc_enter_finish((DirModel *)(uintptr_t)ap->model, &g_open, result);
    (void)arc_entered(app, ap, r);
    (void)App_secret_resume(app, false);
}
