/* src/app/app_secret.c - asking for the password of an encrypted archive (freestanding C23; include/duop_secret.h).
 *
 * Whatever needs it is tried first and says so: -ENOKEY (no password) or -EKEYREJECTED (the known one does not fit). Then the dialog opens, and
 * a confirmed password starts the same thing again: a command of the pane, or the unpack / test job, of which a copy is kept for that. The
 * password is forgotten as soon as no pane shows an archive and no job runs or waits. */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_arc.h"
#include "duop_classes.h"
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_secret.h"
#include "duop_string.h"
#include "duop_task.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

#define JOB_SKIP_LOCKED 4u                     /* TaskJob.join_dst: arc_task.c */

static TaskJob *g_ran;                         /* the unpack / test job that runs */
static TaskJob *g_wait;                        /* the one to start again with the password */
static void (*g_again)(App *app);              /* or the command */
static void (*g_resume)(App *app);             /* the command that got its password and waits for the worker to unpack the archive with it */

static void drop(TaskJob **j)
{
    mem_free(*j);
    *j = nullptr;
}

/* the dialog; job != NULL: what waits for it (owned from now on) */
static bool ask(App *app, int64_t rc, void (*again)(App *app), TaskJob *job)
{
    if (rc != -ENOKEY && rc != -EKEYREJECTED) return false;
    if (g_resume && !job) again = g_resume;    /* the worker found the password wrong: not Enter, but what was asked for */
    g_resume = nullptr;
    const DirModel *m = (const DirModel *)(uintptr_t)((FilePane *)(uintptr_t)app->active_pane)->model;
    const char *path = job ? job->src_dir : (const char *)m->path;
    InputDialog *d = app->active_dialog ? nullptr : PasswordDialog_new(app, path_basename(path), rc == -EKEYREJECTED, job != nullptr);
    drop(&g_wait);
    if (!d) {                                  /* another dialog is open, or no memory */
        mem_free(job);
        App_set_status(app, fs_errno_message((int)rc), MSG_WARN);
        return true;
    }
    g_wait = job;
    g_again = again;
    app->active_dialog = (uint64_t)(uintptr_t)d;
    app->need_redraw = 1;
    return true;
}

bool App_secret_wanted(App *app, int64_t rc, void (*again)(App *app)) { return ask(app, rc, again, nullptr); }

void App_secret_task_started(const TaskJob *job)
{
    if (job->op != TASK_OP_UNPACK && job->op != TASK_OP_ARCTEST) return;
    drop(&g_ran);
    size_t size = sizeof *job + (size_t)job->names_len;
    g_ran = mem_alloc(size + 16);              /* without it the password can still be given by a second try */
    if (g_ran) mem_copy(g_ran, job, size);
}

bool App_secret_task_done(App *app, int64_t rc)
{
    TaskJob *j = g_ran;
    g_ran = nullptr;
    if (!rc && g_task_skipped) secret_forget();        /* perhaps a wrong password that passed the check: ask the next time */
    if (j && g_keeper && (rc == -ENOKEY || rc == -EKEYREJECTED) && App_keep_hand_back(j)) {
        mem_free(j);
        return true;
    }
    if (j && ask(app, rc, nullptr, j)) return true;
    mem_free(j);
    return false;
}

void App_secret_hand_back(void)
{
    if (g_wait) (void)App_keep_hand_back(g_wait);
    drop(&g_wait);
}

void App_secret_confirm(App *app, const InputDialog *d)
{
    TaskJob *job = g_wait;
    void (*again)(App *) = g_again;
    g_wait = nullptr;
    g_again = nullptr;
    int rc = d->len ? secret_set(d->buf, d->len) : 0;
    if (rc) {
        App_set_status(app, fs_errno_message(rc), MSG_ERR);
    } else if (job) {
        if (d->len) job->join_dst &= ~JOB_SKIP_LOCKED;
        else job->join_dst |= JOB_SKIP_LOCKED;
        if (!d->len) secret_forget();          /* the one known does not fit */
        App_task_launch(app, job);
    } else if (again && d->len) {
        g_resume = again;
        again(app);
        if (!app->task_active) g_resume = nullptr;
    }
    mem_free(job);
}

bool App_secret_resume(App *app, bool ready)
{
    void (*f)(App *) = g_resume;
    g_resume = nullptr;
    if (f && ready) f(app);
    return f && ready;
}

void App_secret_tick(App *app)
{
    size_t n;
    if (!secret_get(&n) || app->task_active || task_queue_count()) return;
    const DirModel *l = (const DirModel *)(uintptr_t)((FilePane *)(uintptr_t)app->left_pane)->model;
    const DirModel *r = (const DirModel *)(uintptr_t)((FilePane *)(uintptr_t)app->right_pane)->model;
    if (l->virtual_mode != 2 && r->virtual_mode != 2) secret_forget();
}
