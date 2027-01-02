/* src/fs/task_worker.c - the fork-isolated background worker for copy / move / delete (freestanding C23; replaces task_worker.s,
 * kept as tests/harness/task_worker_reference.s).
 *
 * fs_task_start forks one worker per batch. The worker owns a private copy of the address space (no threads: the allocator and the
 * global buffers stay race-free) and publishes progress into a MAP_SHARED page; a CLOEXEC pipe whose write end only the worker
 * holds hangs up the instant it exits, which wakes the UI event loop. Phase SCAN measures every item (live totals), phase RUN
 * executes them in order and stops at the first failure; after each item the counters are resynchronised to the scan's exact
 * cumulative totals. A move within one file system is a rename: its tree is not scanned. Every item, and every archive job but an
 * open for browsing, leaves a line in the journal of operations (ops_log.c), whatever its result. */
#include "duop_lane.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_undo.h"

int64_t g_task_start_ms;
intptr_t (*g_task_run_hook)(const TaskJob *job, TaskShared *shm);
intptr_t (*g_task_remote_hook)(const TaskJob *job, TaskShared *shm);
int g_task_wake_fd, g_task_op, g_task_parent_pid;
intptr_t (*g_task_log)(uint32_t op, intptr_t result, uint64_t bytes, const char *src, const char *dst) = ops_log_item;
static int g_task_pipe[2];
static const TaskJob *volatile g_tw_job;                              /* the job as it was given: a bit flipped in the pointer the worker holds makes it
                                                                          an empty job that "succeeds" (SEU) */
static volatile uint32_t g_tw_left;                                   /* its items that are not finished yet, for the same reason */

/* worker-private (one process per job): the paths of the current item */
static char g_tw_src[PATH_MAX], g_tw_dst[PATH_MAX];
static bool g_tw_join;                                                /* dst/<name>, not dst itself */

typedef struct TwCum { uint64_t bytes, files; } TwCum;        /* totals after the scan of item i */

[[noreturn]] void task_worker_exit(TaskShared *shm, intptr_t res)
{
    if (res != -ECANCELED && fs_progress_cancelled()) res = -ECANCELED;
    shm->result = res;
    __atomic_store_n(&shm->phase, TASK_PHASE_DONE, __ATOMIC_RELEASE);
    os_exit(0);                                                       /* fault-checked: worker process exit */
}

/* what join_dst means for this job: 0, or why a dst that has to be looked at cannot be */
static intptr_t tw_join(const TaskJob *job)
{
    g_tw_join = job->join_dst != 0;
    if (job->join_dst != TASK_JOIN_LOOK || job->op == TASK_OP_DELETE) return 0;
    FileStat st;
    intptr_t r = os_statat(AT_FDCWD, job->dst, &st, 1);
    g_tw_join = r >= 0 && (st.mode & S_IFMT) == S_IFDIR;
    return r == -ENOENT || r >= 0 ? 0 : r;
}

static bool tw_trash_many(const TaskJob *job) { return job->op == TASK_OP_TRASH && !job->dst[0]; }

/* MOVE: the device of the destination directory (an item on the same device is renamed, not scanned), or UINT64_MAX */
static uint64_t tw_move_dev(const TaskJob *job)
{
    if (job->op != TASK_OP_MOVE && !tw_trash_many(job)) return UINT64_MAX;
    const char *dir = job->dst;
    if (job->op == TASK_OP_TRASH) {
        tu_get_data_home((const char *const *)(uintptr_t)g_envp, g_tw_dst, PATH_MAX);
        dir = g_tw_dst;
    } else if (!g_tw_join) {
        path_dirname(job->dst, g_tw_dst, PATH_MAX);
        dir = g_tw_dst;
    }
    FileStat st;
    return os_statat(AT_FDCWD, dir, &st, 1) < 0 ? UINT64_MAX : st.dev;
}

static intptr_t tw_scan(const TaskJob *job, TaskShared *shm, TwCum *cum)
{
    uint64_t dev = tw_move_dev(job);
    shm->phase = TASK_PHASE_SCAN;
    const char *name = job->names;
    for (uint32_t i = 0; i < job->count; i++, name += str_len(name) + 1) {
        if (path_join(g_tw_src, job->src_dir, name, PATH_MAX) < 0) return -ENAMETOOLONG;
        FileStat st;
        if (dev != UINT64_MAX && os_statat(AT_FDCWD, g_tw_src, &st, 0) >= 0 && st.dev == dev) shm->total_files++;   /* a rename */
        else {
            int r = task_measure(g_tw_src);
            if (r < 0) return r;
        }
        cum[i] = (TwCum){shm->total_bytes, shm->total_files};
    }
    return 0;
}

static intptr_t tw_item(const TaskJob *job, const char *name)
{
    if (!*name) return -EIO;                                          /* a flipped pointer to the names: that would be all of src_dir (SEU) */
    int64_t r = path_join(g_tw_src, job->src_dir, name, PATH_MAX);  /* path-checked */
    if (r < 0) return r;
    if (g_tw_join) {
        if ((r = path_join(g_tw_dst, job->dst, path_basename(name), PATH_MAX)) < 0) return r;   /* path-checked; a search result is a path below src_dir */
    } else {
        (void)str_copy(g_tw_dst, job->dst, PATH_MAX);
    }
    fs_progress_begin(g_tw_src);
    g_copy_meta_err = 0;
    if (job->op == TASK_OP_DELETE) return fs_delete_recursive(g_tw_src);
    if (tw_trash_many(job)) r = trash_one(g_tw_src, (const char *const *)(uintptr_t)g_envp, g_tw_dst);      /* the name in the trash is found here */
    else if (job->op == TASK_OP_COPY) r = fs_copy_recursive(g_tw_src, g_tw_dst);
    else if (job->op == TASK_OP_TRASH) r = trash_copy_move(g_tw_src, g_tw_dst);   /* the trash on another filesystem: dst is its free name */
    else r = fs_move_recursive(g_tw_src, g_tw_dst);
    FileStat st;                                                      /* whatever was done, also a skip, something has the name now: a flipped pointer */
    return r >= 0 && os_statat(AT_FDCWD, g_tw_dst, &st, 0) == -ENOENT ? -EIO : r;   /* gives a copy another one, a flipped answer is a skip (SEU) */
}

intptr_t task_run_items(const TaskJob *job, TaskShared *shm)
{
    g_tw_job = job;
    g_tw_left = job->count;
    intptr_t r = tw_join(job);
    if (r < 0) return r;
    TwCum *cum = mem_alloc((size_t)job->count * sizeof(TwCum) + 16);   /* freed by the end of the worker */
    if (!cum) return -ENOMEM;
    r = tw_scan(job, shm, cum);
    if (r < 0) return r;
    shm->phase = TASK_PHASE_RUN;
    const char *name = job->names;
    for (uint32_t i = 0; i < job->count; i++, name += str_len(name) + 1) {
        if (fs_progress_cancelled()) return -ECANCELED;
        if (job != g_tw_job) return -EIO;
        shm->item = i;
        r = tw_item(job, name);
        (void)g_task_log(job->op, r == 0 ? g_copy_meta_err : r, cum[i].bytes - (i ? cum[i - 1].bytes : 0), g_tw_src, job->op == TASK_OP_DELETE ? nullptr : g_tw_dst);   /* best effort */
        if (r < 0) return r;
        shm->done_bytes = cum[i].bytes;                               /* exact resync after each item */
        shm->done_files = cum[i].files;
        g_tw_left--;
    }
    return job != g_tw_job || g_tw_left ? -EIO : 0;
}

[[noreturn]] static void task_worker_main(const TaskJob *job, TaskShared *shm)
{
    g_fs_progress = shm;
    os_mark_child_forked();
    os_uring_atfork_reset();
    os_signals_worker_mode();
    (void)os_set_pdeathsig(g_task_parent_pid, SIGTERM);               /* until it has another boss (task_boss_gone) */
    g_task_keepable = 1;
    task_quiet();
    os_raise_nofile(4096);
    if (job != g_tw_job) task_worker_exit(shm, -EIO);
    g_measure_bytes = job->op != TASK_OP_DELETE;
    if (fs_progress_cancelled()) task_worker_exit(shm, -ECANCELED);
    if (job->op > TASK_OP_DELETE && job->op != TASK_OP_TRASH) {      /* archive unpack / test / pack / open */
        intptr_t (*run)(const TaskJob *, TaskShared *) = job->op < TASK_OP_SFTP ? g_task_run_hook : g_task_remote_hook;
        intptr_t ar = run ? run(job, shm) : -ENOSYS;
        if (job->op != TASK_OP_ARCOPEN && job->op != TASK_OP_UNDO && job->op < TASK_OP_SFTP) (void)ops_log_item(job->op, ar, shm->done_bytes, job->src_dir, job->dst);   /* best effort; those with a server write a line for every item */
        task_worker_exit(shm, ar);
    }
    task_worker_exit(shm, task_run_items(job, shm));
}

/* the child for job, or with watch for one that runs elsewhere, and what the UI knows of it */
static intptr_t tw_fork(uint32_t op, const TaskJob *job, TaskShared *shm, int line, void (*watch)(int))
{
    intptr_t r = os_pipe_cloexec(g_task_pipe);
    if (r < 0) return r;
    g_task_op = (int)op;
    g_tw_job = job;
    g_task_paused = 0;
    g_task_pause_ms = g_task_cancel_at = 0;
    g_task_start_ms = os_clock_ms();
    g_task_parent_pid = (int)os_getpid();
    intptr_t pid = os_fork();
    if (pid == 0) {
        (void)os_close(g_task_pipe[0]);                               /* the worker keeps only the write end (closed by exit) */
        if (job) task_worker_main(job, shm);
        os_mark_child_forked();
        os_signals_worker_mode();
        g_fs_progress = shm;
        task_quiet();
        watch(line);                                                  /* it ends with the job, or with whoever looks after it */
        os_exit(0);                                                   /* fault-checked: watcher process exit */
    }
    if (pid < 0) {
        (void)os_close(g_task_pipe[0]);
        (void)os_close(g_task_pipe[1]);
        return pid;
    }
    g_task_pid = (int)pid;
    g_task_shm = shm;
    if (!job && shm->boss == g_task_parent_pid) shm->loose = 1;       /* its child asks for the boss itself */
    (void)os_close(g_task_pipe[1]);                                   /* only the worker holds the write end */
    g_task_wake_fd = g_task_pipe[0];
    return 0;
}

intptr_t fs_task_adopt(uint32_t op, TaskShared *shm, int line, void (*watch)(int line))
{
    return g_task_pid ? -EBUSY : tw_fork(op, nullptr, shm, line, watch);
}

intptr_t fs_task_start(const TaskJob *job)
{
    if (g_task_pid) return -EBUSY;
    intptr_t r = 0;
    TaskShared *shm = task_page_new(&r);
    if (!shm) return r;
    shm->phase = TASK_PHASE_SCAN;
    r = tw_fork(job->op, job, shm, -1, nullptr);
    if (r < 0) task_page_drop(shm);
    return r;
}

int fs_task_is_active(void) { return task_lanes_active() != 0; }

int fs_task_wake_fd(void) { return g_task_pid ? g_task_wake_fd : -1; }
