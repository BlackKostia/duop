/* src/fs/task_root.c - one job done again as root, the side of the interface (freestanding C23; include/duop_root.h).
 *
 * sudo has the terminal while it asks; Duop neither reads nor keeps the answer. The process of root leaves sudo as soon as it has the job and works
 * in the background, so nothing depends on how long sudo remembers a password. Here a child stands for it: it writes the journal of the user from the
 * lines it gets and ends when root has finished, so progress, conflicts, pause and cancel are those of every other job. */
#include "duop_config.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_root.h"
#include "duop_string.h"
#include "duop_sys.h"

#define SELF "/proc/self/exe"
#define WATCH_MS 200

static bool find_tool(char **envp, char *out) { return proc_find(envp, "sudo", out) || proc_find(envp, "doas", out); }

bool root_possible(char **envp)
{
    char path[PATH_MAX];
    return os_getuid() != 0 && find_tool(envp, path);
}

/* this program by its name, or by its process when the name leads elsewhere by now (an update, a deleted file) */
static void own_path(char *out)
{
    FileStat a, b;
    intptr_t n = os_readlinkat(AT_FDCWD, SELF, out, PATH_MAX - 1);
    out[n > 0 ? n : 0] = 0;
    if (n > 0 && os_statat(AT_FDCWD, out, &a, 1) == 0 && os_statat(AT_FDCWD, SELF, &b, 1) == 0 && a.dev == b.dev && a.ino == b.ino) return;
    size_t at = str_copy(out, "/proc/", PATH_MAX);
    at += u64_to_dec((uint64_t)os_getpid(), out + at);
    (void)str_copy(out + at, "/exe", PATH_MAX - at);
}

/* the file with an empty page and the job: its descriptor or -errno */
static intptr_t box(const TaskJob *job, char *path)
{
    static const char page[TASK_SHM_SIZE];
    RootHead h = {.magic = ROOT_MAGIC, .len = sizeof *job + job->names_len, .verify = g_copy_verify != nullptr};
    intptr_t fd = tmp_open_unique("root", "", path, PATH_MAX);
    if (fd < 0) return -EIO;
    intptr_t r = sys_write_all((int)fd, page, sizeof page);
    if (r >= 0) r = sys_write_all((int)fd, &h, sizeof h);
    if (r >= 0) r = sys_write_all((int)fd, job, (size_t)h.len);
    if (r >= 0) return fd;
    (void)os_unlinkat(AT_FDCWD, path, 0);                              /* fault-checked: holds no secret */
    (void)os_close((int)fd);
    return r;
}

static bool read_full(int fd, void *to, size_t n)
{
    for (size_t at = 0; at < n;) {
        while (os_poll_in(fd, WATCH_MS) <= 0)
            if (task_boss_gone(g_fs_progress)) return false;           /* the end of the pipe that this child holds goes, and root stops */
        intptr_t r = sys_read_retry(fd, (char *)to + at, n - at);
        if (r <= 0) return false;
        at += (size_t)r;
    }
    return true;
}

/* the child that stands for the process of root */
static void watch(int line)
{
    static char src[PATH_MAX], dst[PATH_MAX];
    RootLine l;
    while (read_full(line, &l, sizeof l)) {
        if (l.magic != ROOT_MAGIC || !l.src_n || !l.dst_n || l.src_n > PATH_MAX || l.dst_n > PATH_MAX) break;
        if (!read_full(line, src, l.src_n) || !read_full(line, dst, l.dst_n)) return;
        src[l.src_n - 1] = dst[l.dst_n - 1] = 0;
        (void)ops_log_item(l.op, l.result, l.bytes, src, dst);         /* best effort */
    }
    while (read_full(line, src, 1)) {}               /* something else was printed: no journal, but the end is still to be waited for */
}

intptr_t root_start(const TaskJob *job, char **envp, const char *bye)
{
    static char tool[PATH_MAX], self[PATH_MAX], path[PATH_MAX];
    int line[2];
    if (fs_task_is_active()) return -EBUSY;
    if (!find_tool(envp, tool)) return -ENOENT;
    own_path(self);
    intptr_t fd = box(job, path);
    if (fd < 0) return fd;
    intptr_t m = os_mmap(nullptr, TASK_SHM_SIZE, PROT_RW, MAP_SHARED, (int)fd, 0);
    intptr_t r = m < 0 && m >= -4095 ? m : os_pipe_cloexec(line);
    if (r >= 0) {
        TaskShared *shm = (TaskShared *)m;
        task_page_own(shm, path);
        const char *argv[] = {path_basename(tool), self, ROOT_FLAG, nullptr};
        const SysIo io = {(int)fd, line[1], bye};
        (void)sys_exec_argv_io(tool, (char **)(uintptr_t)argv, envp, &io);     /* fault-checked: the page says whether the job runs */
        (void)os_close(line[1]);
        r = __atomic_load_n(&shm->phase, __ATOMIC_ACQUIRE) ? fs_task_adopt(job->op, shm, line[0], watch) : -EPERM;
        (void)os_close(line[0]);                                       /* after a failure this ends the process of root */
    }
    if (r < 0 && !(m < 0 && m >= -4095)) task_page_drop((TaskShared *)m);
    else if (r < 0) (void)os_unlinkat(AT_FDCWD, path, 0);               /* fault-checked: a leftover holds no secret */
    (void)os_close((int)fd);
    return r;
}
