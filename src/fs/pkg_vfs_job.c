/* src/fs/pkg_vfs_job.c - one call of a VFS provider in a process of its own (freestanding C23; VfsJob in include/duop_pkg.h).
 *
 * `<exec> LIST <uri>` prints the entries, `<exec> READ <uri> <tmp file>` writes the file; success is exit status 0. The UI reads the provider's
 * output when there is some and never waits for it. A provider that is silent for VFS_SILENCE_MS is stopped; one that goes on (an empty line is
 * no entry) may take as long as the user lets it. It gets neither the terminal's input nor its screen: stdin is /dev/null, the last line it
 * writes to stderr is kept as the reason of a failure, and in a session of its own neither it nor its ssh can open the terminal. Stopping ends
 * the whole process group. sftp:// is built in: there the provider is Duop itself under another name (src/fs/sftp_main.c). */
#include "duop_pal.h"
#include "duop_pkg.h"
#include "duop_sftp.h"
#include "duop_string.h"
#include "duop_sys.h"

#ifndef VFS_SILENCE_MS
#define VFS_SILENCE_MS 20000
#endif
#define SELF "/proc/self/exe"
#define VFS_LIST_FIRST 65536
#define VFS_LIST_MAX (8u << 20)    /* a listing beyond 8 MiB is refused, never cut */
#define VFS_EXIT_MS 10             /* its output has ended: how soon to look for the exit status again */

/* in the child: stdout and stderr are pipes - what a provider or its ssh says must not land on the screen */
static bool child_fds(int out, int err)
{
    intptr_t null = os_openat(AT_FDCWD, "/dev/null", O_RDWR | O_CLOEXEC, 0);
    return !os_is_err(null) && !os_is_err(os_dup2((int)null, 0)) && !os_is_err(os_dup2(out, 1)) && !os_is_err(os_dup2(err, 2));
}

/* the provider with its stdout and stderr in fds: its pid or -errno. exe is argv[0] too, but the built-in one goes by its own name */
[[gnu::noinline]] static int launch(const char *exe, const char *cmd, const char *uri, const char *const more[2], char **envp, const int fds[2])
{
    int ui = (int)os_getpid(), pid = (int)os_fork();
    if (pid) return pid;
    os_mark_child_forked();
    os_sig_reset_pipe();
    (void)os_setsid();
    (void)os_set_pdeathsig(ui, SIGKILL);
    if (child_fds(fds[0], fds[1])) {
        const char *argv[] = {str_cmp(exe, SELF) ? exe : SFTP_PROGRAM, cmd, uri, more[0], more[0] ? more[1] : nullptr, nullptr};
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

static void close_fd(int32_t *fd)
{
    if (*fd >= 0) (void)os_close(*fd);
    *fd = -1;
}

/* the last line of stderr so far goes to why: a program that floods it waits for the next look */
static void take_words(VfsJob *j)
{
    char part[512];
    for (int turns = 0; j->err_fd >= 0 && turns < 128; turns++) {
        intptr_t n = os_read(j->err_fd, part, sizeof part);
        if (n == -EINTR) continue;
        if (n <= 0) return;
        for (intptr_t i = 0; i < n; i++) {
            uint8_t b = (uint8_t)part[i];
            if (b == '\n') j->why_all = true;
            if (b == '\n' || b == '\r') continue;
            if (j->why_all) j->why_n = 0;
            j->why_all = false;
            if (j->why_n < sizeof j->why - 1) j->why[j->why_n++] = b < 32 || b == 127 ? '?' : (char)b;
        }
        j->why[j->why_n] = 0;
    }
}

static void fail(VfsJob *j)
{
    take_words(j);
    close_fd(&j->fd);
    close_fd(&j->err_fd);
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
    j->why[0] = 0;
    j->state = VFS_IDLE;
    proc_reap_later(0);
}

/* what runs for uri: 0 or -errno */
static int find_exe(char **envp, const char *uri, char *exe)
{
    if (sftp_builtin(envp, uri)) {
        (void)str_copy(exe, SELF, PATH_MAX);
        return 0;
    }
    return pkg_vfs_find_by_uri(envp, uri, exe) == 0 && pkg_ensure_exec(exe) >= 0 ? 0 : -ENOENT;
}

bool vfs_job_known(char **envp, const char *uri)
{
    char exe[PATH_MAX];
    return sftp_builtin(envp, uri) || pkg_vfs_find_by_uri(envp, uri, exe) == 0;
}

/* the temporary file of a READ: its name ends with that of the file (the end of a long one), so the viewer knows what it is */
static int temp_for(const char *uri, char *out)
{
    char tail[72] = "_";
    size_t n = str_len(uri), from = n;
    while (from && uri[from - 1] != '/' && n - from < sizeof tail - 2) from--;
    for (size_t i = from; i < n; i++) {
        char c = uri[i];
        bool plain = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '.' || c == '-';
        tail[1 + i - from] = plain ? c : '_';
    }
    tail[1 + n - from] = 0;
    return tmp_make_path("vfs_view", tail, out, PATH_MAX);
}

/* READ without a: into a new temporary file */
static int begin(VfsJob *j, char **envp, const char *cmd, const char *uri, const char *a, const char *b)
{
    bool read = !a && !str_cmp(cmd, "READ"), list = !str_cmp(cmd, "LIST");
    vfs_job_stop(j);
    j->code = -1;
    j->counted = j->number = 0;
    j->fd = j->err_fd = -1;
    j->len = j->cap = 0;
    j->why_n = 0;
    j->why_all = false;
    char *exe = mem_alloc(PATH_MAX);
    int out[2] = {-1, -1}, err[2] = {-1, -1}, r = -ENOMEM;
    if (!exe) return r;
    if (list) {
        j->buf = mem_alloc(VFS_LIST_FIRST);
        j->cap = VFS_LIST_FIRST;
        if (!j->buf) goto out;
    }
    r = find_exe(envp, uri, exe);
    if (r < 0) goto out;
    r = -EIO;
    if (read && temp_for(uri, j->tmp) != 0) {
        j->tmp[0] = 0;
        goto out;
    }
    r = os_pipe_cloexec(out);
    if (r < 0) goto out;
    j->fd = out[0];
    r = os_pipe_cloexec(err);
    if (r < 0) goto out;
    j->err_fd = err[0];
    r = launch(exe, cmd, uri, (const char *const[]){read ? j->tmp : a, b}, str_cmp(exe, SELF) ? envp : sftp_env(envp), (const int[]){out[1], err[1]});
    if (r < 0) goto out;
    j->pid = r;
    j->state = VFS_RUNNING;
    j->heard = os_clock_ms();
    r = os_set_nonblock(j->fd);
    if (r >= 0) r = os_set_nonblock(j->err_fd);
out:
    close_fd(&out[1]);
    close_fd(&err[1]);
    mem_free(exe);
    if (r < 0) {
        fail(j);
        j->state = VFS_IDLE;
    }
    return r < 0 ? r : 0;
}

int vfs_job_start(VfsJob *j, char **envp, const char *uri, bool read) { return begin(j, envp, read ? "READ" : "LIST", uri, nullptr, nullptr); }

int vfs_job_call(VfsJob *j, char **envp, const char *cmd, const char *uri, const char *a, const char *b) { return begin(j, envp, cmd, uri, a, b); }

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

/* what others than LIST print is nobody's, but for a number: how many bytes are done */
static void take_numbers(VfsJob *j, const char *p, size_t n)
{
    for (; n; n--, p++) {
        if ((uint8_t)(*p - '0') <= 9 && j->number < UINT64_MAX / 10 - 9) {
            j->number = j->number * 10 + (uint64_t)(*p - '0');
            continue;
        }
        if (*p == '\n' && j->number) j->counted = j->number;
        j->number = 0;
    }
}

/* the output that has arrived: 1 more may come, 0 it has ended, -1 failed */
static int take_output(VfsJob *j)
{
    static char drain[4096];
    for (int turns = 0; turns < 64; turns++) {                      /* keys come first: at most so much at once */
        if (j->buf && !grow(j)) return -1;
        intptr_t n = j->buf ? os_read(j->fd, j->buf + j->len, j->cap - j->len) : os_read(j->fd, drain, sizeof drain);
        if (n == -EINTR) continue;
        if (n == -EAGAIN) return 1;
        if (n <= 0) return n ? -1 : 0;
        if (j->buf) j->len += (size_t)n;
        else take_numbers(j, drain, (size_t)n);
        j->heard = os_clock_ms();
    }
    return 1;
}

bool vfs_job_poll(VfsJob *j)
{
    if (j->state != VFS_RUNNING) return false;
    take_words(j);
    if (j->fd >= 0) {
        int r = take_output(j);
        if (r < 0) {
            fail(j);
            return true;
        }
        if (r == 0) close_fd(&j->fd);
    }
    if (j->fd < 0) {
        int status = 0;
        intptr_t w = os_wait4(j->pid, &status, WNOHANG, nullptr);
        if (w != 0 && w != -EINTR) {
            j->pid = 0;
            if (w > 0 && status == 0) {
                take_words(j);
                close_fd(&j->err_fd);
                j->state = VFS_DONE;
            } else {
                if (w > 0 && !(status & 0x7F)) j->code = status >> 8 & 0xFF;
                fail(j);
            }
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
