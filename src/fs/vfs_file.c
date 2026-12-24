/* src/fs/vfs_file.c - one file from a provider, to it, or between two (freestanding C23; src/fs/vfs_tree.h).
 *
 * Here a file is written under a name of its own and gets the real one when it is complete; a provider promises the same for WRITE. A move reads the
 * copy back and compares it before the source goes, and never takes away what turns out to be the copy itself under another address. */
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "vfs_tree.h"

static SftpWhy of(intptr_t r) { return r >= 0 ? SFTP_OK : r == -ECANCELED ? SFTP_CANCELLED : sftp_fail(r); }

/* what lies under the name path now: SFTP_OK with it, -ENOENT */
static SftpWhy look(const VfsTree *t, const char *path, const VfsNames *there, VfsEntry *e)
{
    if (t->to) return there && vfs_find(there, path_basename(path), e) ? SFTP_OK : sftp_fail(-ENOENT);
    SftpAttrs a;
    SftpWhy why = side_stat(nullptr, path, false, &a);
    if (!why) *e = (VfsEntry){.size = a.size, .mtime = a.mtime, .mode = a.mode};
    return why;
}

/* decides about t->last, the name to be */
static SftpWhy settle(VfsTree *t, uint64_t size, const VfsNames *there, bool *skip, bool *replace)
{
    VfsEntry e;
    *skip = *replace = false;
    (void)str_copy(t->last, t->dst, PATH_MAX);
    SftpWhy why = look(t, t->dst, there, &e);
    if (side_absent(why)) return SFTP_OK;
    if (why) return why;
    if ((e.mode & S_IFMT) == S_IFDIR) return sftp_fail(-EISDIR);
    if (t->move && t->from && t->to) return sftp_fail(-EEXIST);        /* both may be the same file, and nobody can tell */
    intptr_t act = fs_task_ask_conflict(t->dst, size, e.size);
    if (act < 0) return SFTP_CANCELLED;
    *skip = act == CONFLICT_ACT_SKIP;
    *replace = act == CONFLICT_ACT_OVERWRITE;
    t->kept += *skip;
    if (act != CONFLICT_ACT_RENAME) return SFTP_OK;
    for (uint32_t n = 1; n < 1024; n++) {
        task_name_number(t->dst, n, t->last);
        why = look(t, t->last, there, &e);
        if (side_absent(why)) return SFTP_OK;
        if (why) return why;
    }
    return sftp_fail(-EEXIST);
}

/* the bytes of uri are those of file */
static SftpWhy same_bytes(const char *uri, const char *file)
{
    char back[PATH_MAX];
    if (tmp_make_path("vfs_same", "", back, PATH_MAX) < 0) return sftp_fail(-ENOSPC);
    uint64_t done = g_fs_progress->done_bytes;
    SftpWhy why = vfs_read(uri, back);
    if (!why) why = of(fs_verify_same(AT_FDCWD, file, AT_FDCWD, back));
    g_fs_progress->done_bytes = done;                                  /* no progress of the copy */
    (void)os_unlinkat(AT_FDCWD, back, 0);
    return why;
}

/* t->src into a new file t->tmp, next to where it goes or, on the way to another provider, in our own folder; flushed */
static SftpWhy fetch(VfsTree *t, const VfsEntry *e)
{
    FileStat st;
    intptr_t fd = t->to ? tmp_open_unique("vfs_way", "", t->tmp, PATH_MAX) : fo_overwrite_open(AT_FDCWD, t->last, 0600, t->tmp);
    if (fd < 0) {
        t->tmp[0] = 0;
        return sftp_fail(t->to ? -ENOSPC : fd);
    }
    intptr_t c = os_close((int)fd);
    SftpWhy why = c < 0 ? sftp_fail(c) : vfs_read(t->src, t->tmp);
    if (why) return why;
    fd = os_openat(AT_FDCWD, t->tmp, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0);      /* anew: a provider may have put its own file there */
    if (fd < 0) return sftp_fail(fd);
    why = of(os_fstat((int)fd, &st));
    if (!why && (st.mode & S_IFMT) != S_IFREG) why = SFTP_CHANGED;
    if (!why && e->size && (uint64_t)st.size != e->size) why = SFTP_CHANGED;
    if (!why) {
        const int64_t ts[4] = {e->mtime, 0, e->mtime, 0};
        if ((os_fchmod((int)fd, e->mode & 0777) < 0 || (e->mtime && os_utimensat((int)fd, nullptr, ts, 0) < 0)) && !g_copy_meta_err) g_copy_meta_err = EPERM;
        intptr_t r;
        while ((r = os_fsync((int)fd)) == -EINTR) {}
        if (r != -EINVAL) why = of(r);
    }
    (void)os_close((int)fd);                                           /* fault-checked: read-only and flushed */
    return why;
}

static SftpWhy send(VfsTree *t, const char *file, bool replace)
{
    FileStat was, now;
    SftpWhy why = of(os_statat(AT_FDCWD, file, &was, 0));
    if (why) return why;
    if ((was.mode & S_IFMT) != S_IFREG) return sftp_fail(-EOPNOTSUPP);
    uint64_t done = g_fs_progress->done_bytes;
    why = vfs_call("WRITE", t->last, file, replace ? "replace" : "new");
    if (why) return why;
    if (!t->from) g_fs_progress->done_bytes = done + (uint64_t)was.size;
    why = of(os_statat(AT_FDCWD, file, &now, 0));
    if (why) return why;
    return now.ino != was.ino || now.size != was.size || now.mtime != was.mtime || now.mtime_nsec != was.mtime_nsec ? SFTP_CHANGED : SFTP_OK;
}

/* the file next to the target shows up in the folder of the source: both are one, and replacing one of them would leave none */
static SftpWhy not_itself(VfsTree *t)
{
    static char up[PATH_MAX];
    VfsNames l;
    VfsEntry e;
    char name[256];
    const char *mine = path_basename(t->tmp);
    (void)pkg_vfs_parent_uri(t->src, up, PATH_MAX);
    SftpWhy why = vfs_list(up, &l);
    if (why) return why;
    if (!sftp_name_encode((const uint8_t *)mine, str_len(mine), name, sizeof name)) name[0] = 0;
    bool same = l.less || vfs_find(&l, name, &e);
    mem_free(l.p);
    return same ? sftp_fail(-FS_ERR_SAME) : SFTP_OK;
}

static SftpWhy transfer(VfsTree *t, const VfsEntry *e, bool replace)
{
    FileStat was, now;
    SftpWhy why = t->from ? fetch(t, e) : of(os_statat(AT_FDCWD, t->src, &was, 0));
    if (!why && t->to) {
        const char *file = t->from ? t->tmp : t->src;
        why = send(t, file, replace);
        if (!why && t->verify) why = same_bytes(t->last, file);
    } else if (!why) {
        if (t->verify) why = same_bytes(t->src, t->tmp);
        if (!why && t->move && replace) why = not_itself(t);
        if (!why && fs_progress_cancelled()) why = SFTP_CANCELLED;
        if (!why) why = side_commit(nullptr, t->tmp, t->last, replace);
        if (!why) t->tmp[0] = 0;
        if (!why && t->move) {                                         /* the name has to be on the disk as well */
            path_dirname(t->last, t->tmp, PATH_MAX);
            intptr_t fd = os_openat(AT_FDCWD, t->tmp, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0), r = fd < 0 ? fd : os_fsync((int)fd);
            if (fd >= 0) (void)os_close((int)fd);
            t->tmp[0] = 0;
            if (r != -EINVAL && r != -EACCES) why = of(r);
        }
    }
    if (why || !t->move) return why;
    if (t->from) return vfs_call("REMOVE", t->src, nullptr, nullptr);
    why = of(os_statat(AT_FDCWD, t->src, &now, 0));
    if (why) return why;
    if (now.ino != was.ino || now.size != was.size || now.mtime != was.mtime || now.mtime_nsec != was.mtime_nsec) return SFTP_CHANGED;
    return side_remove(nullptr, t->src, false);
}

SftpWhy vfs_copy_file(VfsTree *t, const VfsEntry *e, const VfsNames *there)
{
    bool skip, replace;
    t->tmp[0] = 0;
    fs_progress_begin(t->src);
    SftpWhy why = settle(t, e->size, there, &skip, &replace);
    if (!why && !skip) why = transfer(t, e, replace);
    if (t->tmp[0]) (void)os_unlinkat(AT_FDCWD, t->tmp, 0);
    t->tmp[0] = 0;
    if (!why) fs_progress_item();
    return why;
}

SftpWhy vfs_save_file(const char *uri, const char *edited, const char *original)
{
    static VfsTree t;
    VfsEntry e;
    t = (VfsTree){.to = true};
    fs_progress_begin(uri);
    (void)str_copy(t.last, uri, PATH_MAX);
    SftpWhy why = vfs_stat(uri, &e);
    if (side_absent(why)) return original ? SFTP_OTHER : send(&t, edited, false);
    if (why) return why;
    if ((e.mode & S_IFMT) != S_IFREG) return SFTP_NOT_FILE;
    if (original) why = same_bytes(uri, original);
    if (why) return why == SFTP_ERRNO && g_sftp_errno == EBADMSG ? SFTP_OTHER : why;
    if (os_fchmodat(AT_FDCWD, edited, e.mode & 0777) < 0 && !g_copy_meta_err) g_copy_meta_err = EPERM;
    why = send(&t, edited, true);
    if (!why) why = same_bytes(uri, edited);
    if (!why) fs_progress_item();
    return why;
}
