/* src/fs/pkg_vfs_job.c - one call of a VFS provider in a process of its own (freestanding C23; VfsJob in include/duop_pkg.h).
 *
 * `<exec> LIST <uri>` prints the entries, `<exec> READ <uri> <tmp file>` writes the file; success is exit status 0. The UI reads the provider's
 * output when there is some and never waits for it. A provider that is silent for VFS_SILENCE_MS is stopped; one that goes on (an empty line is
 * no entry) may take as long as the user lets it. It gets neither the terminal's input nor its screen: stdin and stderr are /dev/null, and in a
 * session of its own neither it nor its ssh can open the terminal. Stopping ends the whole process group. */
#include "duop_pal.h"
#include "duop_pkg.h"
#include "duop_string.h"
#include "duop_sys.h"

#ifndef VFS_SILENCE_MS
#define VFS_SILENCE_MS 20000
#endif
#define VFS_LIST_FIRST 65536
#define VFS_LIST_MAX (8u << 20)    /* a listing beyond 8 MiB is refused, never cut */
#define VFS_EXIT_MS 10             /* its output has ended: how soon to look for the exit status again */

/* in the child: stdout is the pipe, stdin and stderr are nothing - what a provider or its ssh says must not land on the screen */
static bool child_fds(int out)
{
    intptr_t null = os_openat(AT_FDCWD, "/dev/null", O_RDWR | O_CLOEXEC, 0);
    return !os_is_err(null) && !os_is_err(os_dup2((int)null, 0)) && !os_is_err(os_dup2(out, 1)) && !os_is_err(os_dup2((int)null, 2));
}

/* the provider with its stdout in fds[1]: its pid or -errno */
[[gnu::noinline]] static int launch(const char *exe, const char *cmd, const char *uri, const char *file, char **envp, int out)
{
    int ui = (int)os_getpid(), pid = (int)os_fork();
    if (pid) return pid;
    os_mark_child_forked();
    os_sig_reset_pipe();
    (void)os_setsid();
    (void)os_set_pdeathsig(ui, SIGKILL);
    if (child_fds(out)) {
        const char *argv[] = {exe, cmd, uri, file, nullptr};
        (void)os_execve(exe, (char *const *)argv, envp);
    }
    os_exit(127);
}

static void drop_results(VfsJob *j)
{
    mem_free(j->buf);
    j->buf = nullptr;
    if (j->tmp[0]) (void)os_unlinkat(AT_FDCWD, j->tmp, 0);          /* no half-written file left behind */
    j->tmp[0] = 0;
}

static void close_fd(VfsJob *j)
{
    if (j->fd >= 0) (void)os_close(j->fd);
    j->fd = -1;
}

static void fail(VfsJob *j)
{
    close_fd(j);
    if (j->pid > 0) {                                               /* not reaped yet, so the number is still its own */
        (void)os_kill(-j->pid, SIGKILL);                            /* its ssh, its find ... */
        (void)os_kill(j->pid, SIGKILL);                             /* when it had no time for a group of its own */
        proc_reap_later(j->pid);
    }
    j->pid = 0;
    j->state = VFS_FAILED;
    drop_results(j);
}

void vfs_job_stop(VfsJob *j)
{
    if (j->state == VFS_RUNNING) fail(j);
    else drop_results(j);
    j->state = VFS_IDLE;
    proc_reap_later(0);
}

int vfs_job_start(VfsJob *j, char **envp, const char *uri, bool read)
{
    vfs_job_stop(j);
    j->fd = -1;
    j->len = j->cap = 0;
    char *exe = mem_alloc(PATH_MAX);
    int fds[2] = {-1, -1}, r = -ENOMEM;
    if (!exe) return r;
    if (!read) {
        j->buf = mem_alloc(VFS_LIST_FIRST);
        j->cap = VFS_LIST_FIRST;
        if (!j->buf) goto out;
    }
    r = -ENOENT;
    if (pkg_vfs_find_by_uri(envp, uri, exe) != 0 || pkg_ensure_exec(exe) < 0) goto out;
    r = -EIO;
    if (read && tmp_make_path("vfs_view", "", j->tmp, PATH_MAX) != 0) {
        j->tmp[0] = 0;
        goto out;
    }
    r = os_pipe_cloexec(fds);
    if (r < 0) goto out;
    r = launch(exe, read ? "READ" : "LIST", uri, read ? j->tmp : nullptr, envp, fds[1]);
    (void)os_close(fds[1]);
    j->fd = fds[0];
    if (r < 0) goto out;
    j->pid = r;
    j->state = VFS_RUNNING;
    j->heard = os_clock_ms();
    r = os_set_nonblock(fds[0]);
out:
    mem_free(exe);
    if (r < 0) {
        fail(j);
        j->state = VFS_IDLE;
    }
    return r < 0 ? r : 0;
}

/* room for more output: false beyond the limit or without memory */
static bool grow(VfsJob *j)
{
    if (j->len < j->cap) return true;
    size_t nc = j->cap * 2 > VFS_LIST_MAX ? VFS_LIST_MAX : j->cap * 2;
    char *nb = nc > j->cap ? mem_realloc(j->buf, nc) : nullptr;
    if (!nb) return false;
    j->buf = nb;
    j->cap = nc;
    return true;
}

/* the output that has arrived: 1 more may come, 0 it has ended, -1 failed */
static int take_output(VfsJob *j)
{
    static char drain[4096];                                        /* what READ prints is nobody's */
    for (int turns = 0; turns < 64; turns++) {                      /* keys come first: at most so much at once */
        if (j->buf && !grow(j)) return -1;
        intptr_t n = j->buf ? os_read(j->fd, j->buf + j->len, j->cap - j->len) : os_read(j->fd, drain, sizeof drain);
        if (n == -EINTR) continue;
        if (n == -EAGAIN) return 1;
        if (n <= 0) return n ? -1 : 0;
        if (j->buf) j->len += (size_t)n;
        j->heard = os_clock_ms();
    }
    return 1;
}

bool vfs_job_poll(VfsJob *j)
{
    if (j->state != VFS_RUNNING) return false;
    if (j->fd >= 0) {
        int r = take_output(j);
        if (r < 0) {
            fail(j);
            return true;
        }
        if (r == 0) close_fd(j);
    }
    if (j->fd < 0) {
        int status = 0;
        intptr_t w = os_wait4(j->pid, &status, WNOHANG, nullptr);
        if (w != 0 && w != -EINTR) {
            j->pid = 0;
            if (w > 0 && status == 0) j->state = VFS_DONE;
            else fail(j);
            return true;
        }
    }
    if (os_clock_ms() - j->heard < VFS_SILENCE_MS) return false;
    fail(j);
    return true;
}

int vfs_job_timeout(const VfsJob *j)
{
    if (j->state != VFS_RUNNING) return -1;
    if (j->fd < 0) return VFS_EXIT_MS;
    int64_t left = j->heard + VFS_SILENCE_MS - os_clock_ms();
    return left > 0 ? (int)left : 0;
}
