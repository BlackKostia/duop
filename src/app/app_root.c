/* src/app/app_root.c - an operation that ended without permission, done again as root (freestanding C23; include/duop_root.h).
 *
 * Duop itself never becomes root. When a copy, move or delete, a new folder or file, a rename, a link or new rights end with -EACCES or -EPERM, the
 * status line says so and a window asks whether to do exactly this through sudo. A batch goes on from the entry where it stopped. The question waits
 * until no job runs; until its answer nothing from the queue starts. */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_classes.h"
#include "duop_config.h"
#include "duop_lane.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_root.h"
#include "duop_sftp.h"
#include "duop_stack.h"
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

static struct {
    TaskJob *lasts[TASK_LANES];        /* the job that runs in a lane, or ran last */
    TaskJob *job;                      /* the one that is asked about, or that root does */
    char focus[256];
    enum { CALM, WANTS, ASKED, RUNS } state;
} g;
#define last lasts[task_lane()]

static void forget(void)
{
    mem_free(g.job);
    g.job = nullptr;
    g.state = CALM;
}

static bool may(const App *app, int64_t err)
{
    return (err == -EACCES || err == -EPERM) && g.state == CALM && root_possible((char **)(uintptr_t)app->envp);
}

void App_root_keep(const TaskJob *job)
{
    mem_free(g.last);
    g.last = nullptr;
    if (!job || job->op > TASK_OP_DELETE) return;
    size_t n = sizeof *job + job->names_len;
    if ((g.last = mem_alloc(n))) mem_copy(g.last, job, n);
}

/* what was done of the last job goes from its names */
static void ask_rest(void)
{
    TaskJob *job = g.last;
    size_t at = 0;
    for (uint32_t i = 0; i < g_task_item && job->count > 1; i++, job->count--) at += str_len(job->names + at) + 1;
    job->names_len -= at;
    mem_move(job->names, job->names + at, (size_t)job->names_len);
    g.job = job;
    g.last = nullptr;
    g.focus[0] = 0;
    g.state = WANTS;
    if (!g_keeper) return;
    (void)App_keep_hand_back(job);                                     /* without room it has failed, and that is said */
    forget();
}

intptr_t App_root_step(App *app, uint32_t op, intptr_t err, const char *src, const void *dst, const char *focus)
{
    TaskJob *job = may(app, err) ? mem_alloc(sizeof *job) : nullptr;
    if (!job) return err;
    mem_zero(job, sizeof *job);
    job->op = op;
    (void)str_copy(job->src_dir, src, PATH_MAX);
    if (op == TASK_OP_SFTP + SFTP_OP_CHMOD) mem_copy(job->dst, dst, sizeof(SftpRights));
    else if (dst) (void)str_copy(job->dst, dst, PATH_MAX);
    (void)str_copy(g.focus, focus, sizeof g.focus);
    g.job = job;
    g.state = WANTS;
    task_status_errno(app, err);
    App_root_tick(app);
    return 0;
}

bool App_root_done(App *app, int64_t result)
{
    if (g.state != RUNS) {
        if (g.last && may(app, result)) ask_rest();
        return false;
    }
    if (g.focus[0]) App_reload_panes(app, g.focus);
    if (result) {
        task_status_errno(app, result);
    } else {
        if (g.job->op == TASK_OP_SFTP + SFTP_OP_RENAME) drop_stack_rename(g.job->src_dir, g.job->dst);
        App_set_status(app, i18n_get()->s[LS_root_done], MSG_OK);
    }
    forget();
    return true;
}

void App_root_hand_back(void)
{
    if (!App_root_asking()) return;
    if (g.job->op <= TASK_OP_DELETE) (void)App_keep_hand_back(g.job);  /* a single step is done with two keys again */
    forget();
}

bool App_root_asking(void) { return g.state == WANTS || g.state == ASKED; }

/* "Delete: /etc/one (+2)" in the width of the window: a long path loses its beginning, never the name that is agreed to */
static void describe(const App *app, char *out, size_t cap)
{
    static char path[PATH_MAX];
    int room = app->term_w < 70 ? (int)app->term_w - 12 : 58;
    size_t n = str_copy(out, ProgressDialog_title_for((int)g.job->op), cap);
    n += str_copy(out + n, ": ", cap - n);
    if (!g.job->count || path_join(path, g.job->src_dir, g.job->names, PATH_MAX) < 0) (void)str_copy(path, g.job->src_dir, PATH_MAX);
    char more[32] = "";
    if (g.job->count > 1) {
        size_t m = str_copy(more, " (+", sizeof more);
        m += u64_to_dec(g.job->count - 1, more + m);
        (void)str_copy(more + m, ")", sizeof more - m);
    }
    room -= (int)utf8_display_width(out) + (int)str_len(more);
    const char *from = path;
    while (*from && ((int)utf8_display_width(from) > room - (from > path) || str_len(from) + sizeof more + n + 4 > cap || ((uint8_t)*from & 0xc0) == 0x80)) from++;
    if (from > path) n += str_copy(out + n, "…", cap - n);
    n += str_copy(out + n, from, cap - n);
    (void)str_copy(out + n, more, cap - n);
}

void App_root_tick(App *app)
{
    if (app->active_dialog || (g.state != WANTS && g.state != ASKED) || fs_task_is_active()) return;
    if (g.state == ASKED) {                                            /* the window was closed without a yes */
        forget();
        App_task_queue_next(app);
        return;
    }
    char what[256];
    describe(app, what, sizeof what);
    app->active_dialog = (uint64_t)(uintptr_t)ConfirmDialog_new(app, i18n_get()->s[LS_root_title], i18n_get()->s[LS_root_ask], what, OP_ROOT);
    app->need_redraw = 1;
    if (app->active_dialog) g.state = ASKED;
    else forget();
}

/* the process of root has a working folder of its own */
static intptr_t whole_dst(TaskJob *job)
{
    static char here[PATH_MAX], text[PATH_MAX];
    if (!job->dst[0] || job->dst[0] == '/' || job->op == TASK_OP_DELETE || job->op == TASK_OP_SFTP + SFTP_OP_CHMOD) return 0;
    intptr_t r = os_getcwd(here, sizeof here);
    if (r < 0) return r;
    (void)str_copy(text, job->dst, PATH_MAX);
    r = path_join(job->dst, here, text, PATH_MAX);
    return r < 0 ? r : 0;
}

void App_root_start(App *app)
{
    if (!g.job || g.state != ASKED) return;
    intptr_t r = whole_dst(g.job);
    if (r >= 0) {
        g_copy_verify = g_cfg_verify_copy ? fs_verify_same : nullptr;
        r = root_start(g.job, (char **)(uintptr_t)app->envp, i18n_get()->s[LS_root_bye]);
        ((ScreenBuffer *)(uintptr_t)app->screen)->force_full = 1;
        app->need_redraw = 1;
    }
    if (r >= 0) {
        g.state = RUNS;
        App_lane_claim(nullptr);
        App_task_begun(app, g.job->op);
        return;
    }
    if (r == -EPERM) App_set_status(app, i18n_get()->s[LS_root_failed], MSG_ERR);
    else task_status_errno(app, r);
    forget();
    App_task_queue_next(app);
}
