/* src/fs/sftp_file.c - one file or link from here to a server, back, or between two (freestanding C23; src/fs/sftp_tree.h).
 *
 * It is written under a name of its own next to where it goes, flushed, and only then gets its name: nobody ever sees half a file, and what was there
 * before stays until the new one is complete. A move reads the copy back and compares it before the source goes. */
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "sftp_tree.h"

static SftpWhy step(void) { return fs_progress_cancelled() ? SFTP_CANCELLED : SFTP_OK; }

/* the first name like t->dst that is free */
static SftpWhy free_name(SftpTree *t)
{
    SftpAttrs a;
    for (uint32_t n = 1; n < 1024; n++) {
        task_name_number(t->dst, n, t->last);
        SftpWhy why = side_stat(t->to, t->last, false, &a);
        if (side_absent(why)) return SFTP_OK;
        if (why) return why;
    }
    return sftp_fail(-EEXIST);
}

/* decides about t->last, the name to be: SFTP_OK, *skip when it is not wanted, *replace when it takes the place of something */
static SftpWhy settle(SftpTree *t, uint64_t size, bool fresh, bool *skip, bool *replace)
{
    SftpAttrs there = {};
    *skip = *replace = false;
    (void)str_copy(t->last, t->dst, PATH_MAX);
    SftpWhy why = fresh ? sftp_fail(-ENOENT) : side_stat(t->to, t->dst, false, &there);
    if (side_absent(why)) return SFTP_OK;
    if (why) return why;
    if ((there.mode & S_IFMT) == S_IFDIR) return sftp_fail(-EISDIR);
    intptr_t act = fs_task_ask_conflict(t->dst, size, there.size);
    if (act < 0) return SFTP_CANCELLED;
    if (act == CONFLICT_ACT_RENAME) return free_name(t);
    *skip = act == CONFLICT_ACT_SKIP;
    *replace = !*skip;
    t->kept += *skip;
    return *replace && t->to && !t->to->can_replace ? SFTP_NO_REPLACE : SFTP_OK;
}

/* a name next to t->last that nobody else has */
static SftpWhy tmp_name(SftpTree *t)
{
    static uint32_t seq;
    static const char hex[] = "0123456789abcdef";
    uint64_t v = ((uint64_t)os_clock_ms() << 24 ^ (uint64_t)os_getpid() << 44) + ++seq;
    size_t dir = (size_t)(path_basename(t->last) - t->last);
    if (dir > PATH_MAX - 40) return sftp_fail(-ENAMETOOLONG);
    mem_copy(t->tmp, t->last, dir);
    char *p = t->tmp + dir + str_copy(t->tmp + dir, ".duop-ovw.", 16);
    for (int i = 60; i >= 0; i -= 4) *p++ = hex[v >> i & 15];
    *p = 0;
    return SFTP_OK;
}

void sftp_drop(SftpTree *t)
{
    if (!t->tmp[0]) return;
    int err = g_sftp_errno;                                            /* the reason of the failure, not of this */
    SftpConn *last = g_sftp_last;                                      /* NULL between two folders here */
    char said[sizeof last->said];
    if (last) (void)str_copy(said, last->said, sizeof said);
    if (t->to) sftp_calm(t->to);
    (void)side_remove(t->to, t->tmp, false);                           /* best effort: the connection may be gone */
    if (last) (void)str_copy(last->said, said, sizeof said);
    g_sftp_last = last;
    g_sftp_errno = err;
    t->tmp[0] = 0;
}

/* the file to send: opened for reading, with what it is now */
SftpWhy sftp_open_local(const char *path, int *fd, FileStat *st)
{
    intptr_t r = os_openat(AT_FDCWD, path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0);
    if (r < 0) return sftp_fail(r);
    *fd = (int)r;
    r = os_fstat(*fd, st);
    if (r >= 0 && (st->mode & S_IFMT) != S_IFREG) r = -EOPNOTSUPP;
    if (r < 0) (void)os_close(*fd);
    return r < 0 ? sftp_fail(r) : SFTP_OK;
}

/* on the way between two servers the file rests here, without a name */
SftpWhy sftp_rest_here(SftpTree *t, SftpAttrs a, int *fd)
{
    char path[PATH_MAX];
    intptr_t r = tmp_open_unique("sftp", "", path, PATH_MAX);
    if (r < 0) return sftp_fail(-ENOSPC);
    (void)os_unlinkat(AT_FDCWD, path, 0);
    *fd = (int)r;
    SftpWhy why = sftp_get(t->from, t->src, *fd, SFTP_WRITE, nullptr, a.size, UINT64_MAX);
    if (why) (void)os_close(*fd);
    return why;
}

SftpWhy sftp_send(SftpTree *t, SftpAttrs *a)
{
    FileStat st = {}, now;
    int fd = -1;
    SftpWhy why = t->from ? sftp_rest_here(t, *a, &fd) : sftp_open_local(t->src, &fd, &st);
    if (why) return why;
    if (!t->from) *a = (SftpAttrs){.size = (uint64_t)st.size, .mode = st.mode, .mtime = st.mtime < 0 ? 0 : (uint32_t)st.mtime};
    const SftpMark mark = t->from ? (SftpMark){a->size, a->mtime, 0, 0} : (SftpMark){a->size, (uint64_t)st.mtime, (uint64_t)st.mtime_nsec, st.ino};
    uint64_t sent = sftp_part_take(t, &mark, fd);
    if (!sent) why = step();
    if (!why && !sent) why = tmp_name(t);
    if (!why) why = sftp_put(t->to, fd, t->tmp, *a, &sent);
    if (!why && sent != a->size) why = SFTP_CHANGED;
    if (!why && t->verify) why = sftp_get(t->to, t->tmp, fd, SFTP_COMPARE, nullptr, sent, UINT64_MAX);
    if (why == SFTP_ENDED && sftp_part_keep(t, &mark, sent)) why = SFTP_PART;
    if (!why && !t->from && (os_fstat(fd, &now) < 0 || now.size != st.size || now.mtime != st.mtime || now.mtime_nsec != st.mtime_nsec)) why = SFTP_CHANGED;
    (void)os_close(fd);
    return why;
}

/* the unfinished file of the last time, only when it is ours alone; else a new one */
static intptr_t open_part(SftpTree *t, uint64_t *done)
{
    FileStat st;
    if (*done) {
        intptr_t fd = os_openat(AT_FDCWD, t->tmp, O_WRONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0);
        if (fd >= 0 && os_fstat((int)fd, &st) >= 0 && (st.mode & S_IFMT) == S_IFREG && st.nlink == 1 && st.uid == (uint32_t)os_getuid()) return fd;
        if (fd >= 0) (void)os_close((int)fd);
        *done = 0;
    }
    intptr_t fd = fo_overwrite_open(AT_FDCWD, t->last, 0600, t->tmp);
    if (fd < 0) t->tmp[0] = 0;
    return fd;
}

static SftpWhy download(SftpTree *t, SftpAttrs a)
{
    const SftpMark mark = {a.size, a.mtime, 0, 0};
    uint64_t done = sftp_part_take(t, &mark, -1);
    if (fs_progress_cancelled()) return SFTP_CANCELLED;
    intptr_t fd = open_part(t, &done);
    if (fd < 0) return sftp_fail(fd);
    SftpWhy why = sftp_get(t->from, t->src, (int)fd, SFTP_WRITE, &done, a.size, UINT64_MAX);
    bool keep = why == SFTP_ENDED && a.size && os_fsync((int)fd) >= 0;
    const int64_t ts[4] = {a.mtime, 0, a.mtime, 0};
    FileStat st;
    intptr_t r = why ? 0 : os_fchmod((int)fd, a.mode ? a.mode & 0777 : 0644);
    if (r < 0 || (!why && os_utimensat((int)fd, nullptr, ts, 0) < 0))
        if (!g_copy_meta_err) g_copy_meta_err = EPERM;
    if (!why) {
        while ((r = os_fsync((int)fd)) == -EINTR) {}
        if (r == -EINVAL) r = 0;
        if (r >= 0) r = os_fstat((int)fd, &st);
        if (r < 0) why = sftp_fail(r);
        else if ((uint64_t)st.size != a.size && (a.size || t->move)) why = SFTP_CHANGED;      /* 0: some files in /proc do not know */
    }
    r = os_close((int)fd);
    if (!why && r < 0) why = sftp_fail(r);
    if (keep && r >= 0 && sftp_part_keep(t, &mark, done)) return SFTP_PART;
    if (why || !t->verify) return why;
    fd = os_openat(AT_FDCWD, t->tmp, O_RDONLY | O_NOFOLLOW | O_CLOEXEC, 0);
    if (fd < 0) return sftp_fail(fd);
    why = sftp_get(t->from, t->src, (int)fd, SFTP_COMPARE, nullptr, (uint64_t)st.size, UINT64_MAX);
    (void)os_close((int)fd);
    return why == SFTP_ENDED && sftp_part_keep(t, &mark, done) ? SFTP_PART : why;
}

/* the last look before the source of a move goes: it is what was copied, and not the copy itself under another address */
static SftpWhy may_go(SftpTree *t, SftpAttrs a)
{
    SftpAttrs now;
    static char other[PATH_MAX];
    SftpWhy why = side_stat(t->from, t->src, false, &now);
    if (why) return why;
    if (now.size != a.size || now.mtime != a.mtime || (now.mode & S_IFMT) != (a.mode & S_IFMT)) return SFTP_CHANGED;
    size_t dir = (size_t)(path_basename(t->src) - t->src);
    mem_copy(other, t->src, dir);
    if (str_copy(other + dir, path_basename(t->tmp), PATH_MAX - dir) + 1 >= PATH_MAX - dir) return sftp_fail(-ENAMETOOLONG);
    why = side_stat(t->from, other, false, &now);
    return !why ? sftp_fail(-FS_ERR_SAME) : side_absent(why) ? SFTP_OK : why;
}

/* the name, and for a move the end of the source */
static SftpWhy finish(SftpTree *t, SftpAttrs a, bool replace)
{
    SftpWhy why = t->move ? may_go(t, a) : SFTP_OK;
    if (!why) why = step();
    if (!why) why = side_commit(t->to, t->tmp, t->last, replace);
    if (why) return why;
    t->tmp[0] = 0;
    if (t->move && !t->to) {                                           /* the name has to be on the disk as well */
        path_dirname(t->last, t->tmp, PATH_MAX);
        intptr_t fd = os_openat(AT_FDCWD, t->tmp, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
        intptr_t r = fd < 0 ? fd : os_fsync((int)fd);
        if (fd >= 0) (void)os_close((int)fd);
        t->tmp[0] = 0;
        if (r < 0 && r != -EINVAL && r != -EACCES) return sftp_fail(r);
    }
    return t->move ? side_remove(t->from, t->src, false) : SFTP_OK;
}

SftpWhy sftp_copy_file(SftpTree *t, SftpAttrs a, bool fresh)
{
    bool skip, replace;
    t->tmp[0] = 0;
    fs_progress_begin(t->src);
    SftpWhy why = settle(t, a.size, fresh, &skip, &replace);
    if (!why && !skip) {
        why = t->to ? sftp_send(t, &a) : download(t, a);
        if (!why) why = finish(t, a, replace);
        if (why) sftp_drop(t);
    }
    if (!why) fs_progress_item();
    return why;
}

SftpWhy sftp_copy_link(SftpTree *t, bool fresh)
{
    static char target[PATH_MAX];
    bool skip, replace;
    SftpAttrs a;
    t->tmp[0] = 0;
    fs_progress_begin(t->src);
    SftpWhy why = settle(t, 0, fresh, &skip, &replace);
    if (!why && !skip) {
        why = side_stat(t->from, t->src, false, &a);
        if (!why) why = side_readlink(t->from, t->src, target, sizeof target);
        if (!why) why = tmp_name(t);
        if (!why) why = side_symlink(t->to, target, t->tmp);
        if (!why) why = finish(t, a, replace);
        if (why) sftp_drop(t);
    }
    if (!why) fs_progress_item();
    return why;
}
