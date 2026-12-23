/* src/fs/proc_locks_job.c - the scan of proc_locks.c in a process of its own (freestanding C23; include/duop_locks.h).
 *
 * Results come through a pipe, each a ProcHold; the last one has pid 0 and the number of hidden processes (or -errno) in `how`. A pipe that ends
 * without it means the scan was not finished. A child stuck in the kernel cannot be waited for: it is killed and reaped by a later call. */
#include "duop_locks.h"
#include "duop_oop.h"
#include "duop_pal.h"

static int32_t g_stray[8];                                             /* killed, not reaped yet */

static void reap(int pid)
{
    int status;
    for (int i = 0; i < 8; i++) {
        if (!g_stray[i] && pid) {
            g_stray[i] = pid;
            pid = 0;
        }
        if (g_stray[i] && os_wait4(g_stray[i], &status, WNOHANG, nullptr) != 0) g_stray[i] = 0;
    }
}

static bool send_one(void *ctx, const ProcHold *p)
{
    const char *at = (const char *)p;
    for (size_t left = sizeof *p; left;) {
        intptr_t r = os_write(*(const int *)ctx, at, left);
        if (r == -EINTR) continue;
        if (r <= 0) return false;
        at += r;
        left -= (size_t)r;
    }
    return true;
}

[[noreturn]] static void child(const char *path, int ui, int out)
{
    os_mark_child_forked();
    os_sig_reset_pipe();
    (void)os_set_pdeathsig(ui, SIGKILL);
    HoldTarget *t = mem_alloc(sizeof *t);
    int r = t ? proc_hold_target(path, t) : -ENOMEM;
    if (!r) r = proc_hold_scan(t, ui, send_one, &out);
    ProcHold end = {.how = (uint32_t)r};
    (void)send_one(&out, &end);
    os_exit(0);
}

int hold_job_start(HoldJob *j, const char *path)
{
    int fds[2], ui = (int)os_getpid();
    hold_job_stop(j);
    j->n = j->part = 0;
    j->hidden = 0;
    int r = os_pipe_cloexec(fds);
    if (r < 0) return r;
    intptr_t pid = os_fork();
    if (pid == 0) {
        (void)os_close(fds[0]);
        child(path, ui, fds[1]);
    }
    (void)os_close(fds[1]);
    if (pid > 0) r = os_set_nonblock(fds[0]);
    if (pid < 0 || r < 0) {
        (void)os_close(fds[0]);
        if (pid < 0) return (int)pid;
        (void)os_kill((int)pid, SIGKILL);
        reap((int)pid);
        return r;
    }
    j->fd = fds[0];
    j->pid = (int32_t)pid;
    j->deadline = os_clock_ms() + HOLD_DEADLINE_MS;
    j->state = HOLD_RUNNING;
    return 0;
}

static void finish(HoldJob *j, int state)
{
    (void)os_close(j->fd);
    (void)os_kill(j->pid, SIGKILL);                                    /* not reaped yet, so the PID is still its own */
    reap(j->pid);
    j->state = state;
}

void hold_job_stop(HoldJob *j)
{
    if (j->state == HOLD_RUNNING) finish(j, HOLD_CUT);
    else reap(0);
}

bool hold_job_poll(HoldJob *j)
{
    bool news = false;
    while (j->state == HOLD_RUNNING) {
        intptr_t r = os_read(j->fd, (char *)&j->v[j->n] + j->part, sizeof(ProcHold) - j->part);
        if (r == -EINTR) continue;
        if (r == -EAGAIN) {
            if (os_clock_ms() < j->deadline) return news;
            r = 0;
        }
        news = true;
        if (r <= 0) {
            finish(j, HOLD_CUT);
            break;
        }
        j->part += (uint32_t)r;
        if (j->part < sizeof(ProcHold)) continue;
        j->part = 0;
        const ProcHold *p = &j->v[j->n];
        if (!p->pid) {
            j->hidden = (int32_t)p->how;
            finish(j, j->hidden < 0 ? HOLD_CUT : HOLD_DONE);
        } else if (j->n == HOLD_MAX) {
            finish(j, HOLD_CUT);
        } else {
            j->n++;
        }
    }
    return news;
}
