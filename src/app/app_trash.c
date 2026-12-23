/* src/app/app_trash.c - a move to the trash on another filesystem runs in the background worker (freestanding C23).
 *
 * App_cmd_trash does the cheap half (a free trash name, its .trashinfo, the rename on the same filesystem). When the trash lies on another
 * filesystem the copy + delete becomes a TASK_OP_TRASH job - with progress, cancel and the queue - instead of blocking the UI. The paths of
 * every such job wait here, first in first out (the worker finishes jobs in the order they were started); when one is reaped,
 * App_trash_done turns it into an undo entry, or cleans up what a failure left: the .trashinfo goes unless a complete trash copy is there
 * (the original could not be removed), which keeps it, as the synchronous move always did. */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_stack.h"
#include "duop_string.h"
#include "duop_task.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "i18n_slots.h"

typedef struct { char src[PATH_MAX], trash[PATH_MAX], info[PATH_MAX]; } TrashJob;

static TrashJob *g_pend[TASK_QUEUE_MAX + 1];
static uint32_t g_head, g_count;

static TrashJob *pend_pop(void)
{
    if (!g_count) return nullptr;
    TrashJob *t = g_pend[g_head];
    g_pend[g_head] = nullptr;
    g_head = (g_head + 1) % (TASK_QUEUE_MAX + 1);
    g_count--;
    return t;
}

static void pend_drop_last(void)
{
    if (!g_count) return;
    uint32_t at = (g_head + g_count - 1) % (TASK_QUEUE_MAX + 1);
    TrashJob *t = g_pend[at];
    g_pend[at] = nullptr;
    g_count--;
    (void)os_unlinkat(AT_FDCWD, t->info, 0);                           /* fault-checked: nothing was moved, its .trashinfo goes */
    mem_free(t);
}

static TaskJob *make_job(const char *src, const char *trash)
{
    const char *base = path_basename(src);
    size_t n = str_len(base) + 1;
    TaskJob *job = mem_alloc(sizeof *job + n + 16);
    if (!job) return nullptr;
    mem_zero(job, sizeof *job + n + 16);
    job->op = TASK_OP_TRASH;
    job->count = 1;
    path_dirname(src, job->src_dir, PATH_MAX);
    (void)str_copy(job->dst, trash, PATH_MAX);
    (void)str_copy(job->names, base, n);
    job->names_len = n;
    return job;
}

void App_trash_launch(App *app, const char *src, const char *trash, const char *info)
{
    TrashJob *t = g_count <= TASK_QUEUE_MAX ? mem_alloc(sizeof *t) : nullptr;
    TaskJob *job = t ? make_job(src, trash) : nullptr;
    if (!job) {
        mem_free(t);
        (void)os_unlinkat(AT_FDCWD, info, 0);                          /* fault-checked: nothing was moved */
        task_status_errno(app, -ENOMEM);
        return;
    }
    (void)str_copy(t->src, src, PATH_MAX);
    (void)str_copy(t->trash, trash, PATH_MAX);
    (void)str_copy(t->info, info, PATH_MAX);
    g_pend[(g_head + g_count) % (TASK_QUEUE_MAX + 1)] = t;
    g_count++;
    bool busy = fs_task_is_active();
    uint32_t queued = task_queue_count();
    App_task_launch(app, job);
    mem_free(job);
    if (busy ? task_queue_count() == queued : !fs_task_is_active()) pend_drop_last();   /* neither started nor queued: the status says why */
}

/* a TASK_OP_TRASH job that was queued could not be started (App_task_queue_next): it is the oldest one waiting here */
void App_trash_not_started(void)
{
    TrashJob *t = pend_pop();
    if (!t) return;
    (void)os_unlinkat(AT_FDCWD, t->info, 0);                           /* fault-checked: nothing was moved */
    mem_free(t);
}

void App_trash_done(App *app, int64_t result)
{
    TrashJob *t = pend_pop();
    if (!t) return;
    if (result == 0) {
        drop_stack_leaving(t->src);
        undo_push(UNDO_TRASH, t->src, t->trash, t->info);
        App_set_status(app, i18n_get()->s[LS_msg_trashed], MSG_OK);
    } else {
        FileStat st;
        if (os_statat(AT_FDCWD, t->trash, &st, 0) < 0) (void)os_unlinkat(AT_FDCWD, t->info, 0);   /* fault-checked: no trash copy left */
        task_status_errno(app, result);
    }
    mem_free(t);
}
