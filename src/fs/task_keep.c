/* src/fs/task_keep.c - the record of a keeper: written by it, found and read by a Duop that starts later (freestanding C23; include/duop_keep.h). */
#include "duop_config.h"
#include "duop_keep.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "version.h"

#define KEEP_MAGIC 0x31305045454b5044ull        /* "DPKEEP01" */
#define DENTS 8192
#define PAST_MAX 65536

/* ---- the keeper ---- */

static bool failed(intptr_t m) { return m < 0 && m >= -4095; }

static intptr_t map(int fd) { return os_mmap(nullptr, sizeof(Keep), PROT_RW, MAP_SHARED, fd, 0); }

Keep *keep_create(intptr_t *err)
{
    static const char page[4096];
    static char path[PATH_MAX];
    *err = -EIO;
    if (tmp_ensure_dir(path, PATH_MAX) != 0 || str_cat(path, "/keep", PATH_MAX) >= PATH_MAX - 1) return nullptr;
    intptr_t fd = os_openat(AT_FDCWD, path, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        *err = fd;
        return nullptr;
    }
    intptr_t r = 0;
    for (size_t n = 0; r >= 0 && n < sizeof(Keep); n += sizeof page) r = sys_write_all((int)fd, page, sizeof page);
    if (r >= 0) r = map((int)fd);
    (void)os_close((int)fd);
    if (failed(r)) {
        (void)os_unlinkat(AT_FDCWD, path, 0);                          /* fault-checked: without its magic it says nothing */
        *err = r;
        return nullptr;
    }
    return (Keep *)r;
}

void keep_ready(Keep *k)
{
    k->pid = (int32_t)os_getpid();
    (void)str_copy(k->version, DUOP_VERSION, sizeof k->version);
    if (!fs_state_path(k->state, "")) k->state[0] = 0;
    __atomic_store_n(&k->magic, KEEP_MAGIC, __ATOMIC_RELEASE);
}

bool keep_hand_back(Keep *k, const TaskJob *job)
{
    static char path[PATH_MAX];
    int i = 0;
    while (i < KEEP_BACK && __atomic_load_n(&k->back[i], __ATOMIC_ACQUIRE) == BACK_READY) i++;
    if (i == KEEP_BACK) return false;
    intptr_t fd = tmp_open_unique("back", "", path, PATH_MAX);
    if (fd < 0) return false;
    intptr_t r = sys_write_all((int)fd, job, sizeof *job + (size_t)job->names_len);
    (void)os_close((int)fd);
    if (r < 0 || str_len(path) >= KEEP_FILE) {
        (void)os_unlinkat(AT_FDCWD, path, 0);                          /* fault-checked: a piece of a job is of no use */
        return false;
    }
    (void)str_copy(k->back_file[i], path, KEEP_FILE);
    __atomic_store_n(&k->back[i], BACK_READY, __ATOMIC_RELEASE);
    return true;
}

/* "<done> <failed> <why>" as a line of the state file */
static void note_past(const Keep *k)
{
    static char path[PATH_MAX];
    char line[640];
    if (!k->done && !k->failed) return;
    if (!fs_state_path(path, "jobs-ended")) return;
    size_t n = u64_to_dec(k->done, line);
    line[n++] = ' ';
    n += u64_to_dec(k->failed, line + n);
    line[n++] = ' ';
    if (k->failed)
        for (const char *p = k->said; *p; p++) line[n++] = *p == '\n' ? ' ' : *p;
    line[n++] = '\n';
    intptr_t fd = os_openat(AT_FDCWD, path, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return;
    (void)!sys_write_all((int)fd, line, n);                            /* fault-checked: a note for the next start; the journal has it all */
    (void)os_close((int)fd);
}

void keep_end(Keep *k)
{
    static char path[PATH_MAX];
    note_past(k);
    __atomic_store_n(&k->magic, 0, __ATOMIC_RELEASE);
    if (tmp_ensure_dir(path, PATH_MAX) == 0 && str_cat(path, "/keep", PATH_MAX) < PATH_MAX - 1) (void)os_unlinkat(AT_FDCWD, path, 0);      /* fault-checked: dead without us */
}

void keep_drop_fds(const int *keep, int n)
{
    static char buf[DENTS];
    static uint8_t is[1024];
    char link[48], to[64];
    intptr_t dir = os_openat(AT_FDCWD, "/proc/self/fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (dir < 0) return;
    for (intptr_t got; (got = os_dir_read((int)dir, buf, sizeof buf)) > 0;) {
        size_t pos = 0;
        for (const char *name; (name = os_dir_next(buf, (size_t)got, &pos));) {
            size_t fd = 0;
            if ((uint8_t)(*name - '0') > 9) continue;
            for (const char *p = name; *p; p++) fd = fd * 10 + (size_t)(*p - '0');
            if (fd < sizeof is) is[fd] = 1;
        }
    }
    (void)os_close((int)dir);
    for (int i = 0; i < n; i++)
        if (keep[i] >= 0 && (size_t)keep[i] < sizeof is) is[keep[i]] = 0;
    for (size_t fd = STDERR_FD + 1; fd < sizeof is; fd++) {
        if (!is[fd] || (intptr_t)fd == dir) continue;
        size_t at = str_copy(link, "/proc/self/fd/", sizeof link);
        link[at + u64_to_dec(fd, link + at)] = 0;
        intptr_t len = os_readlinkat(AT_FDCWD, link, to, sizeof to - 1);
        if (len <= 0) continue;
        to[len] = 0;
        if (to[0] != '/' || str_starts_with(to, "/dev/")) (void)os_close((int)fd);     /* "pipe:[..]", "socket:[..]", "anon_inode:..", a terminal */
    }
}

/* ---- whoever looks at it ---- */

static bool runs(int pid) { return pid > 0 && os_kill(pid, 0) >= 0; }

bool keep_alive(const Keep *k) { return __atomic_load_n(&k->magic, __ATOMIC_ACQUIRE) == KEEP_MAGIC && runs(k->pid); }

static bool ours(const FileStat *st) { return (st->mode & S_IFMT) == S_IFDIR && st->uid == (uint32_t)os_getuid() && (st->mode & 0777) == 0700; }

/* what the Duop or the keeper with this folder left when it was killed: only files that are known */
static void sweep(const char *dir)
{
    static char buf[DENTS];
    static char path[PATH_MAX];
    FileStat st;
    intptr_t fd = os_openat(AT_FDCWD, dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0);
    if (fd < 0) return;
    bool mine = os_fstat((int)fd, &st) == 0 && ours(&st);
    for (intptr_t n; mine && (n = os_dir_read((int)fd, buf, sizeof buf)) > 0;) {
        size_t pos = 0;
        for (const char *name; (name = os_dir_next(buf, (size_t)n, &pos));)
            if (str_starts_with(name, "job_") || str_starts_with(name, "root_") || str_starts_with(name, "back_") || !str_cmp(name, "keep"))
                if (path_join(path, dir, name, PATH_MAX) >= 0) (void)os_unlinkat(AT_FDCWD, path, 0);       /* fault-checked: best effort */
    }
    (void)os_close((int)fd);
    if (mine) (void)os_unlinkat(AT_FDCWD, dir, AT_REMOVEDIR);                    /* fault-checked: something else may lie there */
}

static bool same_setup(Keep *k)
{
    static char state[PATH_MAX];
    k->state[PATH_MAX - 1] = 0;
    if (!fs_state_path(state, "")) state[0] = 0;
    return !str_cmp(state, k->state);
}

/* the record in the folder of the Duop `owner` when it is one to look at */
static Keep *look(const char *dir, int owner)
{
    static char path[PATH_MAX];
    FileStat st;
    if (path_join(path, dir, "keep", PATH_MAX) < 0) return nullptr;
    intptr_t fd = os_openat(AT_FDCWD, path, O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0);
    if (fd == -ENOENT && !runs(owner)) sweep(dir);                     /* of a Duop that was killed, and had no keeper */
    if (fd < 0) return nullptr;
    bool whole = os_statat(AT_FDCWD, dir, &st, 0) == 0 && ours(&st) && os_fstat((int)fd, &st) == 0 && (st.mode & S_IFMT) == S_IFREG && st.size >= (int64_t)sizeof(Keep);
    intptr_t m = whole ? map((int)fd) : -EINVAL;
    (void)os_close((int)fd);
    if (failed(m)) return nullptr;
    Keep *k = (Keep *)m;
    k->version[sizeof k->version - 1] = 0;
    int32_t was = __atomic_load_n(&k->viewer, __ATOMIC_ACQUIRE), me = (int32_t)os_getpid();
    bool known = __atomic_load_n(&k->magic, __ATOMIC_ACQUIRE) == KEEP_MAGIC;
    if (known && !runs(k->pid)) sweep(dir);
    else if (known && !str_cmp(k->version, DUOP_VERSION) && same_setup(k) && !runs(was) && __atomic_compare_exchange_n(&k->viewer, &was, me, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return k;
    (void)os_munmap_raw(k, sizeof *k);
    return nullptr;
}

static int number_of(const char *s)
{
    int v = 0;
    for (; (uint8_t)(*s - '0') <= 9 && v < 100000000; s++) v = v * 10 + (*s - '0');
    return v;
}

int keep_find(Keep **out, int cap)
{
    static char buf[DENTS];
    static char path[PATH_MAX];
    char prefix[32] = "duop-";
    size_t p = 5 + u64_to_dec((uint64_t)os_getuid(), prefix + 5);
    (void)str_copy(prefix + p, "-", 2);
    intptr_t fd = os_openat(AT_FDCWD, "/tmp", O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (fd < 0) return 0;
    int found = 0;
    for (intptr_t n; found < cap && (n = os_dir_read((int)fd, buf, sizeof buf)) > 0;) {
        size_t pos = 0;
        for (const char *name; found < cap && (name = os_dir_next(buf, (size_t)n, &pos));)
            if (str_starts_with(name, prefix) && path_join(path, "/tmp", name, PATH_MAX) >= 0 && (out[found] = look(path, number_of(name + p + 1)))) found++;
    }
    (void)os_close((int)fd);
    return found;
}

void keep_release(Keep *k)
{
    __atomic_store_n(&k->viewer, 0, __ATOMIC_RELEASE);
    (void)os_munmap_raw(k, sizeof *k);
}

TaskShared *keep_page(const KeepLane *l)
{
    char path[KEEP_FILE];
    FileStat st;
    (void)str_copy(path, l->page, sizeof path);
    intptr_t fd = path[0] ? os_openat(AT_FDCWD, path, O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0) : -ENOENT;
    if (fd < 0) return nullptr;
    intptr_t m = os_fstat((int)fd, &st) < 0 || st.size < TASK_SHM_SIZE ? -EINVAL : os_mmap(nullptr, TASK_SHM_SIZE, PROT_RW, MAP_SHARED, (int)fd, 0);
    (void)os_close((int)fd);
    return failed(m) ? nullptr : (TaskShared *)m;
}

int keep_undo(const Keep *k, const KeepLane *l)
{
    char path[64] = "/proc/";
    if (l->undo < 0) return -1;
    size_t n = 6 + u64_to_dec((uint64_t)k->pid, path + 6);
    n += str_copy(path + n, "/fd/", 8);
    path[n + u64_to_dec((uint64_t)l->undo, path + n)] = 0;
    return (int)os_openat(AT_FDCWD, path, O_RDWR | O_CLOEXEC, 0);      /* refused after a password was typed there: then Ctrl+Z does not know the job */
}

static TaskJob *read_job(const char *path)
{
    FileStat st;
    intptr_t fd = os_openat(AT_FDCWD, path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC, 0);
    if (fd < 0) return nullptr;
    bool sane = os_fstat((int)fd, &st) == 0 && st.size > (int64_t)sizeof(TaskJob) && st.size < INT32_MAX;
    size_t n = sane ? (size_t)st.size : 0, at = 0;
    TaskJob *j = sane ? mem_alloc(n + 16) : nullptr;
    if (j) mem_zero(j, n + 16);
    for (intptr_t r; j && at < n && (r = sys_read_retry((int)fd, (char *)j + at, n - at)) > 0;) at += (size_t)r;
    (void)os_close((int)fd);
    if (j && at == n && j->names_len == n - sizeof *j) return j;
    mem_free(j);
    return nullptr;
}

TaskJob *keep_take_back(Keep *k)
{
    char path[KEEP_FILE];
    for (int i = 0; i < KEEP_BACK; i++) {
        if (__atomic_load_n(&k->back[i], __ATOMIC_ACQUIRE) != BACK_READY) continue;
        (void)str_copy(path, k->back_file[i], sizeof path);
        TaskJob *j = read_job(path);
        (void)os_unlinkat(AT_FDCWD, path, 0);                          /* fault-checked: it is taken */
        __atomic_store_n(&k->back[i], BACK_TAKEN, __ATOMIC_RELEASE);
        if (j) return j;
    }
    return nullptr;
}

static const char *number(const char *p, uint32_t *sum)
{
    uint32_t v = 0;
    for (; (uint8_t)(*p - '0') <= 9; p++) v = v * 10 + (uint32_t)(*p - '0');
    *sum += v;
    return p + (*p == ' ');
}

bool keep_past(uint32_t *done, uint32_t *failed_n, char *why, size_t cap)
{
    static char path[PATH_MAX];
    *done = *failed_n = 0;
    why[0] = 0;
    if (!fs_state_path(path, "jobs-ended")) return false;
    intptr_t fd = os_openat(AT_FDCWD, path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC, 0);
    if (fd < 0) return false;
    (void)os_unlinkat(AT_FDCWD, path, 0);                              /* fault-checked: said twice at worst */
    char *buf = mem_alloc(PAST_MAX + 1);
    intptr_t n = buf ? sys_read_retry((int)fd, buf, PAST_MAX) : 0;
    (void)os_close((int)fd);
    if (buf) buf[n > 0 ? n : 0] = 0;
    for (char *p = buf; p && *p;) {
        char *end = p;
        while (*end && *end != '\n') end++;
        bool more = *end;
        *end = 0;
        const char *rest = number(number(p, done), failed_n);
        if (*rest) (void)str_copy(why, rest, cap);
        p = end + more;
    }
    mem_free(buf);
    return *done || *failed_n;
}
