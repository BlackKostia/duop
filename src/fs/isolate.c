/* src/fs/isolate.c - a forked child that gives up its rights before it touches somebody else's file (freestanding C23; include/duop_isolate.h).
 *
 * In this order: the writable shared mappings of the UI go (the progress page of a running copy, the preview slots, the io_uring rings), every
 * descriptor but the kept ones is closed (the terminal, the folders, the connections), then Landlock and seccomp (pal_sandbox.s). On a kernel without
 * them the child still is a process of its own without descriptors. The parent reads the answer and trusts nothing in it. */
#include "duop_isolate.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_sys.h"
#include "duop_task.h"

bool g_isolated;

#define SILENCE_MS 30000                     /* a child that says nothing for so long is given up */
#define ANSWER_PIPE (1 << 20)                /* a picture is megabytes: fewer switches between the two processes */

typedef struct MapLine { uintptr_t addr[2]; int field, perm; bool shared, writable; } MapLine;

/* one character of /proc/self/maps: "start-end perms ...\n" */
static void map_char(MapLine *l, char c)
{
    if (c == '\n') {
        if (l->shared && l->writable) (void)os_munmap_raw((void *)l->addr[0], l->addr[1] - l->addr[0]);
        *l = (MapLine){0};
    } else if (c == '-' && l->field == 0) l->field = 1;
    else if (c == ' ') l->field = l->field < 2 ? 2 : 3;
    else if (l->field < 2) l->addr[l->field] = l->addr[l->field] << 4 | (uintptr_t)(c <= '9' ? c - '0' : c - 'a' + 10);
    else if (l->field == 2) {
        if (l->perm == 1) l->writable = c == 'w';
        if (l->perm == 3) l->shared = c == 's';
        l->perm++;
    }
}

static void drop_shared_memory(void)
{
    char buf[2048];
    MapLine l = {0};
    intptr_t fd = os_openat(AT_FDCWD, "/proc/self/maps", O_RDONLY | O_CLOEXEC, 0), n;
    if (fd < 0) return;
    while ((n = sys_read_retry((int)fd, buf, sizeof buf)) > 0)
        for (intptr_t i = 0; i < n; i++) map_char(&l, buf[i]);
    (void)os_close((int)fd);
}

static void close_between(int after, int before)
{
    if (before - after < 2) return;
    if (os_close_range((unsigned)after + 1, (unsigned)before - 1, 0) >= 0) return;
    for (int fd = after + 1; fd < before && fd < 1024; fd++) (void)os_close(fd);   /* Linux < 5.9 */
}

static void close_all_but(const int *keep, int n)
{
    for (int last = -1; last < INT32_MAX;) {
        int next = INT32_MAX;
        for (int k = 0; k < n; k++)
            if (keep[k] > last && keep[k] < next) next = keep[k];
        close_between(last, next);
        last = next;
    }
}

void isolate_self(const IsolateKeep *k)
{
    os_mark_child_forked();
    os_sig_reset_pipe();
    os_uring_atfork_reset();
    drop_shared_memory();
    g_fs_progress = nullptr;                                             /* that page is gone */
    intptr_t file = k->path ? os_openat(AT_FDCWD, k->path, O_PATH | O_CLOEXEC, 0) : -1;
    int keep[] = {k->out[0], k->out[1], k->out[2], k->in[0], k->in[1], (int)file};
    close_all_but(keep, 6);
    (void)os_sandbox_enter((int)file, k->out[0], k->out[1], k->out[2]);  /* best effort: an old kernel has neither */
    g_isolated = true;
}

int isolated_start_keep(Isolated *p, const IsolateKeep *keep, IsolatedFn fn, void *ctx)
{
    IsolateKeep k = *keep;
    int fds[2], parent = (int)os_getpid(), r = os_pipe_cloexec(fds);
    if (r < 0) return r;
    (void)os_fcntl(fds[1], F_SETPIPE_SZ, ANSWER_PIPE);                   /* fault-checked: only speed */
    intptr_t pid = os_fork();
    if (pid == 0) {
        if (!os_set_pdeathsig(parent, SIGKILL)) os_exit(0);
        k.out[0] = fds[1];
        isolate_self(&k);
        fn(ctx, fds[1]);
        os_exit(0);
    }
    (void)os_close(fds[1]);
    if (pid < 0) {
        (void)os_close(fds[0]);
        return (int)pid;
    }
    *p = (Isolated){(int)pid, fds[0]};
    return 0;
}

int isolated_start(Isolated *p, const char *path, IsolatedFn fn, void *ctx)
{
    IsolateKeep k = ISOLATE_NOTHING;
    k.path = path;
    return isolated_start_keep(p, &k, fn, ctx);
}

bool isolated_read(const Isolated *p, void *buf, size_t n)
{
    uint8_t *to = buf;
    while (n) {
        int ready = os_poll_in(p->fd, SILENCE_MS);
        if (ready == -EINTR) continue;
        intptr_t r = ready > 0 ? sys_read_retry(p->fd, to, n) : 0;
        if (r <= 0) return false;
        to += r;
        n -= (size_t)r;
    }
    return true;
}

void isolated_end(Isolated *p)
{
    (void)os_close(p->fd);
    (void)os_kill(p->pid, SIGKILL);                                      /* not reaped yet, so the number is still its own */
    proc_reap_later(p->pid);
    *p = (Isolated){0, -1};
}

void isolated_end_wait(Isolated *p)
{
    int status;
    (void)os_close(p->fd);
    (void)os_kill(p->pid, SIGKILL);
    while (os_wait4(p->pid, &status, 0, nullptr) == -EINTR) {}
    *p = (Isolated){0, -1};
}
