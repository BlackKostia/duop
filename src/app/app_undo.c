/* src/app/app_undo.c - Ctrl+Z for whole jobs (freestanding C23; include/duop_undo.h).
 *
 * Every copy and move on this machine is recorded by its worker; however the job ends, the record goes on the undo stack. Taking it back is a job of the
 * worker as well, with progress and cancel. While another job runs it is refused, not queued: the user would not see what it is about to change. */
#include "duop_app.h"
#include "duop_app_int.h"
#include "duop_lane.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_sftp.h"
#include "duop_string.h"
#include "duop_tui.h"
#include "duop_ui.h"
#include "duop_undo.h"
#include "i18n_slots.h"

#define SEEK_END 2

static UndoGroup g_recs[TASK_LANES], g_back;       /* the jobs that are recorded, the one that is taken back */
static bool g_records[TASK_LANES];
#define g_rec g_recs[task_lane()]
#define g_recording g_records[task_lane()]

void App_undo_record(const TaskJob *job)
{
    g_recording = false;
    bool trash = job->op == TASK_OP_TRASH && !job->dst[0];
    if (job->op != TASK_OP_COPY && job->op != TASK_OP_MOVE && !trash) return;
    intptr_t fd = undo_log_open();
    if (fd < 0) return;                                                /* no place for the record: the job matters more */
    g_rec = (UndoGroup){.fd = (int)fd, .op = job->op, .count = job->count};
    (void)str_copy(g_rec.name, job->names, sizeof g_rec.name);
    g_recording = true;
    undo_log_use((int)fd, job->op == TASK_OP_MOVE);
}

void App_undo_recording(bool started)
{
    undo_log_use(-1, false);                                           /* the worker has its own copy of this */
    if (!g_recording || started) return;
    (void)os_close(g_rec.fd);
    g_recording = false;
}

/* a record without entries is worth nothing */
static void push_or_close(const UndoGroup *g)
{
    if (!g_keeper && os_lseek(g->fd, 0, SEEK_END) > 0) undo_push_group(g);
    else (void)os_close(g->fd);
}

void App_undo_recorded(void)
{
    if (g_recording) push_or_close(&g_rec);
    g_recording = false;
}

void App_undo_adopt(int fd, uint32_t op, uint32_t count, const char *name)
{
    g_recording = fd >= 0;
    if (fd < 0) return;
    g_rec = (UndoGroup){.fd = fd, .op = op, .count = count};
    (void)str_copy(g_rec.name, name, sizeof g_rec.name);
}

int App_undo_fd(int lane, uint32_t *count, const char **name)
{
    *count = g_recs[lane].count;
    *name = g_recs[lane].name;
    return g_records[lane] ? g_recs[lane].fd : -1;
}

void App_undo_dropped(void)
{
    if (g_recording) (void)os_close(g_rec.fd);
    g_recording = false;
}

int App_undo_back_fd(void) { return g_back.fd ? g_back.fd : -1; }

void App_undo_group(App *app)
{
    if (fs_task_is_active()) {
        App_set_status(app, i18n_get()->s[LS_err_busy], MSG_ERR);
        return;
    }
    g_back = undo_take_group();
    size_t n = str_len(g_back.name) + 1;
    TaskJob *job = mem_alloc(sizeof *job + n + 16);
    if (job) {
        mem_zero(job, sizeof *job + n + 16);
        job->op = TASK_OP_UNDO;
        job->count = (uint32_t)g_back.fd;
        job->names_len = n;
        (void)str_copy(job->names, g_back.name, n);
        g_task_run_hook = undo_task_run;
        App_task_launch(app, job);
        mem_free(job);
    } else {
        task_status_errno(app, -ENOMEM);
    }
    if (!fs_task_is_active()) undo_push_group(&g_back);
}

static const char *what(uint32_t op)
{
    const LangStrings *l = i18n_get();
    if (op == TASK_OP_TRASH) return l->s[LS_app_title_delete];
    return l->s[op == TASK_OP_COPY ? LS_app_title_copy : op == TASK_OP_MOVE ? LS_app_title_move : LS_app_title_rename];
}

void App_undo_done(App *app, int64_t result)
{
    const LangStrings *l = i18n_get();
    char msg[512];
    size_t n;
    push_or_close(&g_back);
    if (result == -ESTALE) {
        App_set_status(app, l->s[LS_undo_stale], MSG_WARN);
        return;
    }
    if (result < 0) {
        task_status_errno(app, result);
        return;
    }
    if (g_task_skipped) {
        n = str_copy(msg, l->s[LS_undo_part], sizeof msg - 24);
        msg[n + u64_to_dec(g_task_skipped, msg + n)] = 0;
        App_set_status(app, msg, MSG_WARN);
        return;
    }
    n = str_copy(msg, l->s[LS_msg_undone], 64);                        /* "Undone: Move: a.txt (+2)" */
    n += str_copy(msg + n, ": ", 4);
    n += str_copy(msg + n, what(g_back.op), 64);
    n += str_copy(msg + n, ": ", 4);
    n += str_copy(msg + n, g_back.name, sizeof g_back.name);
    if (g_back.count > 1) {
        n += str_copy(msg + n, " (+", 4);
        n += u64_to_dec(g_back.count - 1, msg + n);
        (void)str_copy(msg + n, ")", 2);
    }
    App_set_status(app, msg, MSG_OK);
}
