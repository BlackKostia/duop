/* src/fs/undo_run.c - a copy, a move or many new names taken back, in the worker (freestanding C23; include/duop_undo.h).
 *
 * What was moved goes back to its place unless something is there; what was copied goes to the trash unless it was changed. Everything that does not fit
 * the record stays as it is and is counted. An entry whose place is taken, or for which there is no room, is written to the file again for another try. */
#include "duop_undo.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"

#define MAX_DIR_DEPTH 512
#define DENTS_CAP 32752
#define SEEK_END 2

typedef struct { UndoRec rec; uint32_t state, next; } Kept;            /* then orig and cur */

static char g_orig[PATH_MAX], g_cur[PATH_MAX], g_dir[PATH_MAX];
static uint32_t g_state;                                               /* UM_* of the entry in work */
static uint8_t *g_kept;
static size_t g_kept_len, g_kept_cap;
static uint64_t g_done;

/* the sum of everything below dfd */
static intptr_t sum_dir(int dfd, int depth, uint64_t *sum)
{
    char *buf = depth < MAX_DIR_DEPTH ? mem_alloc(DENTS_CAP) : nullptr;
    if (!buf) return depth < MAX_DIR_DEPTH ? -ENOMEM : -ENAMETOOLONG;
    intptr_t r = 0, n = 0;
    while (r >= 0 && (n = os_dir_read(dfd, buf, DENTS_CAP)) > 0) {
        size_t pos = 0;
        uint8_t type;
        for (const char *name; r >= 0 && (name = os_dir_next_ex(buf, (size_t)n, &pos, &type));) {
            if (name[0] == '.' && (!name[1] || (name[1] == '.' && !name[2]))) continue;
            FileStat st;
            r = fs_progress_cancelled() ? -ECANCELED : os_statat(dfd, name, &st, 0);
            if (r < 0) break;
            *sum += undo_mark_of(&st, name);
            if ((st.mode & S_IFMT) != S_IFDIR) continue;
            intptr_t sub = os_openat(dfd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0);
            if (sub < 0) r = sub;
            if (sub < 0) break;
            r = sum_dir((int)sub, depth + 1, sum);
            (void)os_close((int)sub);
        }
    }
    mem_free(buf);
    return r < 0 ? r : n;
}

/* 0 while the copy at g_cur is what the copy left, -ESTALE when not */
static intptr_t untouched(const UndoRec *rec, const FileStat *st)
{
    uint64_t sum = undo_mark_of(st, g_cur);
    if ((st->mode & S_IFMT) == S_IFDIR) {
        intptr_t fd = os_openat(AT_FDCWD, g_cur, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0);
        if (fd < 0) return fd;
        intptr_t r = sum_dir((int)fd, 0, &sum);
        (void)os_close((int)fd);
        if (r < 0) return r;
    }
    return sum == rec->sum ? 0 : -ESTALE;
}

static intptr_t to_trash(void)
{
    static char item[PATH_MAX];
    return trash_one(g_cur, (const char *const *)(uintptr_t)g_envp, item);
}

static intptr_t back(void)
{
    intptr_t r = fs_rename_noreplace(g_cur, g_orig);
    if (r != -EXDEV) return r;
    return trash_copy_move(g_cur, g_orig);                             /* onto a free name, the original removed last */
}

/* .../files/name is not in the trash any more: its .../info/name.trashinfo goes too */
static void drop_info(void)
{
    static char info[PATH_MAX];
    path_dirname(g_cur, g_dir, PATH_MAX);
    path_dirname(g_dir, info, PATH_MAX);
    if (path_join(info, info, "info", PATH_MAX) < 0 || path_join(info, info, path_basename(g_cur), PATH_MAX) < 0) return;
    if (str_cat(info, ".trashinfo", PATH_MAX) < PATH_MAX - 1) (void)os_unlinkat(AT_FDCWD, info, 0);      /* fault-checked: the file itself is back */
}

/* the folder that a move emptied, with its old rights and room for what comes back */
static void remake_dir(const UndoRec *rec)
{
    if (os_mkdirat(AT_FDCWD, g_orig, 0700) >= 0) (void)!os_fchmodat(AT_FDCWD, g_orig, (rec->mode & 07777) | 0700);     /* fault-checked: 0700 is the safe side */
}

/* 1 done, 0 nothing to count, or -errno */
static intptr_t undo_one(const UndoRec *rec)
{
    FileStat st;
    bool moved = rec->kind == UR_RENAMED || rec->kind == UR_TRASHED || (rec->kind == UR_MADE && rec->mode && g_state == UM_MOVED);
    if (rec->kind == UR_MARK) {
        g_state = rec->mode;
        return 0;
    }
    if (rec->kind == UR_DIR) {
        if (g_state == UM_MOVED) remake_dir(rec);
        return 0;
    }
    if (rec->kind == UR_OVER || (!moved && rec->mode && g_state != UM_KEPT)) return -ESTALE;    /* the last: a move that was cut short, both may be needed */
    intptr_t r = os_statat(AT_FDCWD, g_cur, &st, 0);
    if (r == -ENOENT || r == -ENOTDIR || (r >= 0 && (st.dev != rec->dev || st.ino != rec->ino))) return -ESTALE;
    if (r >= 0 && sys_birth(AT_FDCWD, g_cur) != rec->born) return -ESTALE;                     /* another entry with the inode of the old one */
    if (r >= 0 && !moved) r = untouched(rec, &st);
    if (r < 0) return r;
    fs_progress_begin(g_cur);
    r = moved ? back() : to_trash();
    if (r >= 0 && rec->kind == UR_TRASHED) drop_info();
    (void)g_task_log(TASK_OP_UNDO, r, 0, g_cur, moved ? g_orig : nullptr);          /* best effort */
    return r < 0 ? r : 1;
}

/* remembers the record in work for another try */
static void keep(const UndoRec *rec)
{
    size_t need = (sizeof(Kept) + rec->orig_n + rec->cur_n + 7) & ~(size_t)7;
    if (g_kept_len + need > g_kept_cap) {
        size_t cap = (g_kept_cap + need) * 2;
        uint8_t *m = mem_realloc(g_kept, cap);
        if (!m) return;
        g_kept = m;
        g_kept_cap = cap;
    }
    Kept k = {*rec, g_state, (uint32_t)need};
    uint8_t *to = g_kept + g_kept_len;
    mem_copy(to, &k, sizeof k);
    mem_copy(to + sizeof k, g_orig, rec->orig_n);
    mem_copy(to + sizeof k + rec->orig_n, g_cur, rec->cur_n);
    g_kept_len += need;
}

static void write_kept(int fd)
{
    for (size_t at = 0; at < g_kept_len;) {
        Kept k;
        mem_copy(&k, g_kept + at, sizeof k);
        const char *orig = (const char *)g_kept + at + sizeof k;
        if (!undo_log_put(fd, &k.rec, orig, orig + k.rec.orig_n)) return;
        const UndoRec mark = {.kind = UR_MARK, .mode = k.state};
        if (k.rec.kind == UR_MADE && k.rec.mode && !undo_log_put(fd, &mark, "", "")) return;
        at += k.next;
    }
}

/* how much there is to do: a new place on the same disk is one step, else the whole tree is copied */
static intptr_t measure(int fd, int64_t end)
{
    UndoRec rec;
    FileStat st;
    TaskShared *shm = g_fs_progress;
    while (end > 0 && (end = undo_log_last(fd, end, &rec, g_orig, g_cur)) >= 0) {
        if (fs_progress_cancelled()) return -ECANCELED;
        if (rec.kind != UR_RENAMED && rec.kind != UR_TRASHED && rec.kind != UR_MADE) continue;
        path_dirname(g_orig, g_dir, PATH_MAX);
        bool far = (rec.kind == UR_TRASHED || (rec.kind == UR_MADE && rec.mode)) && os_statat(AT_FDCWD, g_dir, &st, 1) >= 0 && st.dev != rec.dev;
        if (!far) shm->total_files++;
        else if (task_measure(g_cur) < 0) return -ECANCELED;
    }
    return end;
}

intptr_t undo_task_run(const TaskJob *job, TaskShared *shm)
{
    int fd = (int)job->count;
    UndoRec rec;
    intptr_t why = 0;
    int64_t end = os_lseek(fd, 0, SEEK_END);
    if (end < 0) return end;
    intptr_t r = measure(fd, end);
    if (r < 0) return r;
    shm->phase = TASK_PHASE_RUN;
    while (end > 0) {
        if (fs_progress_cancelled()) break;
        int64_t begin = undo_log_last(fd, end, &rec, g_orig, g_cur);
        if (begin < 0) return begin;
        r = undo_one(&rec);
        if (r == -ECANCELED) break;
        if (r < 0) {
            if (r == -EEXIST || r == -ENOSPC) keep(&rec);
            shm->skipped++;
            why = r;
        }
        g_done += r > 0;
        if (r) fs_progress_item();
        end = begin;
        r = os_ftruncate(fd, end);
        if (r < 0) return r;
    }
    if (end && g_state && rec.kind != UR_MARK) {                       /* canceled in the middle of an entry: what is left of it needs its end */
        const UndoRec mark = {.kind = UR_MARK, .mode = g_state};
        (void)undo_log_put(fd, &mark, "", "");
    }
    write_kept(fd);
    if (end) return -ECANCELED;
    return g_done ? 0 : why;
}
