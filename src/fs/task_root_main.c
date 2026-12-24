/* src/fs/task_root_main.c - the process of root that does one job and ends (freestanding C23; include/duop_root.h).
 *
 * Three processes: the one that sudo waits for takes the job and leaves once it runs; the second, in a session of its own, watches the interface and
 * does what the interface cannot do to a process of root - signals for a cancel and a pause; the third works, with the code of every other job. */
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_root.h"
#include "duop_sftp.h"
#include "duop_string.h"
#include "duop_sys.h"

#define AT_EMPTY_PATH 0x1000
#define TICK_MS 50
#define START_TICKS 200                 /* the start takes a moment; after 10 s something is wrong */

static bool ends(const char *s)                                        /* a text that ends within its PATH_MAX bytes */
{
    for (size_t i = 0; i < PATH_MAX; i++)
        if (!s[i]) return true;
    return false;
}

/* a copy of the job of our own, checked: what else can write into the file must not change it under way */
static TaskJob *take(RootHead *h)
{
    FileStat st;
    if (os_fstat(STDIN_FD, &st) < 0 || (st.mode & S_IFMT) != S_IFREG || os_lseek(STDIN_FD, TASK_SHM_SIZE, 0) < 0) return nullptr;
    if (sys_read_retry(STDIN_FD, h, sizeof *h) != (intptr_t)sizeof *h || h->magic != ROOT_MAGIC) return nullptr;
    if (h->len < sizeof(TaskJob) || h->len > INT32_MAX || st.size != (int64_t)(TASK_SHM_SIZE + sizeof *h + h->len)) return nullptr;
    TaskJob *job = mem_alloc((size_t)h->len + 1);
    if (!job) return nullptr;
    for (size_t at = 0; at < h->len;) {
        intptr_t r = sys_read_retry(STDIN_FD, (char *)job + at, (size_t)h->len - at);
        if (r <= 0) return nullptr;
        at += (size_t)r;
    }
    size_t names = 0, left = (size_t)h->len - sizeof *job;
    for (size_t i = 0; i < left; i++) names += !job->names[i];
    if (job->names_len != left || job->count > names) return nullptr;
    if (!ends(job->src_dir) || job->src_dir[0] != '/') return nullptr;
    if (job->op == TASK_OP_DELETE || job->op == TASK_OP_SFTP + SFTP_OP_MKDIR || job->op == TASK_OP_SFTP + SFTP_OP_NEWFILE || job->op == TASK_OP_SFTP + SFTP_OP_CHMOD) return job;
    return ends(job->dst) && job->dst[0] == '/' ? job : nullptr;
}

/* rights and owner of exactly the entry at path: a link put there meanwhile does not lead elsewhere */
static intptr_t set_rights(const char *path, const SftpRights *want)
{
    char by_fd[40] = "/proc/self/fd/";
    FileStat st;
    intptr_t fd = os_openat(AT_FDCWD, path, O_PATH | O_NOFOLLOW | O_CLOEXEC, 0);
    if (fd < 0) return fd;
    intptr_t r = os_fstat((int)fd, &st);
    if (r >= 0 && want->own) r = os_fchownat((int)fd, "", want->uid, want->gid, AT_EMPTY_PATH);
    by_fd[14 + u64_to_dec((uint64_t)fd, by_fd + 14)] = 0;
    if (r >= 0 && (st.mode & S_IFMT) != S_IFLNK) r = os_fchmodat(AT_FDCWD, by_fd, want->mode & 07777);       /* last: chown clears setuid */
    (void)os_close((int)fd);
    return r;
}

static intptr_t one_step(const TaskJob *job)
{
    SftpRights want;
    switch (job->op) {
    case TASK_OP_SFTP + SFTP_OP_MKDIR: return fs_mkdir(job->src_dir);
    case TASK_OP_SFTP + SFTP_OP_NEWFILE: return fs_touch(job->src_dir);
    case TASK_OP_SFTP + SFTP_OP_RENAME: return fs_rename_noreplace(job->src_dir, job->dst);
    case ROOT_OP_HARDLINK: return os_linkat(AT_FDCWD, job->src_dir, AT_FDCWD, job->dst, 0);
    case ROOT_OP_SYMLINK: return os_symlinkat(job->src_dir, AT_FDCWD, job->dst);
    case TASK_OP_SFTP + SFTP_OP_CHMOD:
        mem_copy(&want, job->dst, sizeof want);
        return set_rights(job->src_dir, &want);
    default: return -EINVAL;
    }
}

/* one line of the journal, which the interface writes: it belongs to the user */
static intptr_t send(uint32_t op, intptr_t result, uint64_t bytes, const char *src, const char *dst)
{
    static char buf[sizeof(RootLine) + 2 * PATH_MAX];
    RootLine l = {.magic = ROOT_MAGIC, .bytes = bytes, .result = result, .op = op};
    if (!dst) dst = "";
    l.src_n = (uint32_t)str_len(src) + 1;
    l.dst_n = (uint32_t)str_len(dst) + 1;
    if (l.src_n > PATH_MAX || l.dst_n > PATH_MAX) return -ENAMETOOLONG;
    mem_copy(buf, &l, sizeof l);
    mem_copy(buf + sizeof l, src, l.src_n);
    mem_copy(buf + sizeof l + l.src_n, dst, l.dst_n);
    return sys_write_all(STDOUT_FD, buf, sizeof l + l.src_n + l.dst_n);
}

[[noreturn]] static void work(const TaskJob *job, TaskShared *shm, bool verify, int boss)
{
    os_mark_child_forked();
    os_signals_worker_mode();
    g_task_parent_pid = boss;
    if (!os_set_pdeathsig(boss, SIGKILL)) os_exit(1);
    os_raise_nofile(4096);
    g_fs_progress = shm;
    g_task_log = send;
    g_copy_verify = verify ? fs_verify_same : nullptr;
    g_copy_new_owner = job->op == TASK_OP_COPY;
    g_measure_bytes = job->op != TASK_OP_DELETE;
    if (fs_progress_cancelled()) task_worker_exit(shm, -ECANCELED);
    if (job->op >= TASK_OP_COPY && job->op <= TASK_OP_DELETE) task_worker_exit(shm, task_run_items(job, shm));
    shm->phase = TASK_PHASE_RUN;
    task_worker_exit(shm, one_step(job));
}

/* Until the worker has ended: a cancel, or an interface that is gone, interrupts what it waits for; a pause stops it */
static void guard(int worker, TaskShared *shm)
{
    bool stopped = false;
    int status;
    while (os_wait4(worker, &status, WNOHANG, nullptr) != worker) {
        bool alone = os_poll_in(STDOUT_FD, 0) > 0;                     /* a pipe without a reader */
        if (alone) __atomic_store_n(&shm->cancel, 1, __ATOMIC_RELEASE);
        bool cancel = __atomic_load_n(&shm->cancel, __ATOMIC_ACQUIRE);
        bool stop = !cancel && __atomic_load_n(&shm->paused, __ATOMIC_ACQUIRE);
        if (stop != stopped) (void)os_kill(worker, stop ? SIGSTOP : SIGCONT);
        stopped = stop;
        if (cancel) (void)os_kill(worker, SIGTERM);
        (void)os_poll_in(-1, TICK_MS);
    }
}

[[noreturn]] static void leave_sudo(const TaskJob *job, TaskShared *shm, bool verify)
{
    os_mark_child_forked();
    (void)os_setsid();                                                 /* fault-checked: a fresh child leads no group, this cannot fail */
    os_signals_worker_mode();
    (void)os_chdir("/");
    intptr_t null = os_openat(AT_FDCWD, "/dev/null", O_RDWR | O_CLOEXEC, 0);
    if (null < 0 || os_dup2((int)null, STDIN_FD) < 0 || os_dup2((int)null, STDERR_FD) < 0) os_exit(1);    /* sudo waits for its terminal to be let go */
    int me = (int)os_getpid();
    __atomic_store_n(&shm->phase, TASK_PHASE_SCAN, __ATOMIC_RELEASE);  /* before the worker, which goes on from here */
    int worker = (int)os_fork();
    if (!worker) work(job, shm, verify, me);
    if (worker < 0) task_worker_exit(shm, worker);
    guard(worker, shm);
    os_exit(0);
}

int root_main(void)
{
    RootHead h;
    int status;
    signals_install();
    if (os_getuid() != 0) return 2;
    TaskJob *job = take(&h);
    if (!job) return 3;
    intptr_t m = os_mmap(nullptr, TASK_SHM_SIZE, PROT_RW, MAP_SHARED, STDIN_FD, 0);
    if (m < 0 && m >= -4095) return 3;
    TaskShared *shm = (TaskShared *)m;
    int pid = (int)os_fork();
    if (!pid) leave_sudo(job, shm, h.verify);
    if (pid < 0) return 4;
    for (int i = 0; i < START_TICKS && !__atomic_load_n(&shm->phase, __ATOMIC_ACQUIRE); i++) {
        if (os_wait4(pid, &status, WNOHANG, nullptr) == pid) break;
        (void)os_poll_in(-1, TICK_MS);
    }
    return __atomic_load_n(&shm->phase, __ATOMIC_ACQUIRE) ? 0 : 4;
}
