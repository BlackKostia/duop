/* src/app/app_sync.c - Alt+Y: the folders of both panes made alike (freestanding C23; include/duop_sync.h).
 *
 * The background worker compares them, src/ui/sync_dialog.c shows what would be done and lets the user change it, the worker does it. Login questions and
 * the end of a job come through app_remote.c, as with every job that may have a server on one side. */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_sftp.h"
#include "duop_string.h"
#include "duop_sync.h"
#include "duop_sys.h"
#include "duop_task.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

static struct {
    int32_t fd;                            /* the rows, a file without a name; 0: none */
    bool ready, open, content;             /* ready: the window is to open; open: it is */
    SyncPlan plan;
    char side[2][PATH_MAX];
} g;

static void forget(void)
{
    if (g.fd > 0) (void)os_close(g.fd);
    sync_plan_free(&g.plan);
    g.fd = 0;
    g.ready = g.open = false;
}

/* the rows belong to the job that runs: nothing here may touch them, and a sync never waits in the queue */
static bool busy(App *app)
{
    if (!fs_task_is_active()) return false;
    App_set_status(app, i18n_get()->s[LS_err_busy], MSG_WARN);
    return true;
}

static void launch(App *app, uint32_t op)
{
    TaskJob *job = mem_alloc(sizeof *job + 16);
    if (!job) {
        task_status_errno(app, -ENOMEM);
        return;
    }
    mem_zero(job, sizeof *job + 16);
    job->op = TASK_OP_SFTP + op;
    job->count = (uint32_t)g.fd;
    job->join_dst = g.content;
    (void)str_copy(job->src_dir, g.side[0], PATH_MAX);
    (void)str_copy(job->dst, g.side[1], PATH_MAX);
    App_task_launch(app, job);
    mem_free(job);
}

static void compare(App *app)
{
    char path[PATH_MAX];
    forget();
    int fd = tmp_open_unique("sync", "", path, PATH_MAX);
    if (fd < 0) {
        task_status_errno(app, fd);
        return;
    }
    (void)os_unlinkat(AT_FDCWD, path, 0);
    g.fd = fd;
    launch(app, SFTP_OP_COMPARE);
}

void App_cmd_sync(App *app)
{
    if (busy(app)) return;
    const uint64_t pane[2] = {app->left_pane, app->right_pane};
    for (int i = 0; i < 2; i++) {
        const DirModel *m = (const DirModel *)(uintptr_t)((FilePane *)(uintptr_t)pane[i])->model;
        const char *path = (const char *)m->path;
        bool server = m->virtual_mode == 3 && str_starts_with(path, "sftp://") && path[7];
        if (m->virtual_mode && !server) {
            App_set_status(app, i18n_get()->s[LS_sync_need], MSG_WARN);
            return;
        }
        (void)str_copy(g.side[i], path, PATH_MAX);
    }
    g.content = false;
    compare(app);
}

void App_sync_again(App *app, bool content)
{
    if (busy(app)) return;
    App_close_dialog(app, DLG_CANCEL);
    g.content = content;
    compare(app);
}

void App_sync_start(App *app)
{
    g.open = false;
    if (busy(app)) {                                                   /* a job of the queue came first: the window comes back */
        g.ready = true;
        return;
    }
    int r = sync_plan_store(g.fd, &g.plan);
    if (r < 0) task_status_errno(app, r);
    else launch(app, SFTP_OP_SYNC);
}

static void add(char *msg, size_t cap, uint16_t slot, uint64_t n)
{
    char num[24];
    num[u64_to_dec(n, num)] = 0;
    (void)str_cat(msg, i18n_get()->s[slot], cap);
    (void)str_cat(msg, num, cap);
}

static void compared(App *app)
{
    char msg[256] = "";
    int r = sync_plan_load(g.fd, &g.plan);
    if (r < 0) {
        task_status_errno(app, r);
        forget();
        return;
    }
    sync_mode(&g.plan, SYNC_MODE_NEWER);
    g.ready = g.plan.head->rows != 0;
    if (g.ready) return;
    add(msg, sizeof msg, LS_sync_alike, g.plan.head->same);
    App_set_status(app, msg, MSG_OK);
    forget();
}

void App_sync_done(App *app, uint32_t op, int64_t result, const SftpReport *rep, const char *text)
{
    char msg[512] = "";
    if (op == SFTP_OP_COMPARE && !result) {
        compared(app);
        return;
    }
    if (op == SFTP_OP_SYNC && (!result || rep->copied || rep->deleted)) {     /* also when it stopped: what is done so far */
        add(msg, sizeof msg, result ? LS_sync_stopped : LS_sync_done, rep->copied);
        if (rep->deleted) add(msg, sizeof msg, LS_sync_deleted, rep->deleted);
        if (rep->changed) add(msg, sizeof msg, LS_sync_changed, rep->changed);
        if (rep->failed) add(msg, sizeof msg, LS_sync_failed, rep->failed);
        if (text[0] || result) (void)str_cat(msg, "  -  ", sizeof msg);
    }
    (void)str_cat(msg, text[0] || !result ? text : fs_errno_message((int)result), sizeof msg);
    bool well = !result && !rep->changed && !rep->failed && !text[0];
    StatusBar_set_message((StatusBar *)(uintptr_t)app->status_bar, msg, well ? MSG_OK : result && result != -ECANCELED ? MSG_ERR : MSG_WARN, well ? 3500 : 15000);
    forget();
}

void App_sync_tick(App *app)
{
    if (app->active_dialog) return;
    if (!g.ready) {
        if (g.open) forget();                                          /* the window was closed */
        return;
    }
    g.ready = false;
    g.open = true;
    app->active_dialog = (uint64_t)(uintptr_t)SyncDialog_new(app, &g.plan, g.side[0], g.side[1]);
    app->need_redraw = 1;
    if (!app->active_dialog) task_status_errno(app, -ENOMEM);
}
