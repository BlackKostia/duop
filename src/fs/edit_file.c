/* src/fs/edit_file.c - the file of the editor (freestanding C23; include/duop_edit.h).
 *
 * It is read whole into memory, never mapped: another program may shorten it meanwhile. The new text goes to a hidden file beside it, is flushed, gets the
 * rights, owner and attributes of the old one and only then its name, so whenever the power goes, one of the two versions is there whole. A symbolic link
 * stays one, what it points to is written. Where a new file cannot stand for the old one (it has more names, belongs to somebody else, the folder may not be
 * changed) the text is written into the file itself, with a whole copy lying beside it, or in Duop's private folder, until that is done. */
#include "duop_edit.h"
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"

#define BLOCK 65536u
#define LINKS_MAX 40
#define SIZELESS_MAX (16u << 20)                                       /* of a file of /proc, which says it is empty */

const char *g_edit_home;

/* path with every symbolic link at its end followed; what is not there yet is taken as it is */
static intptr_t behind_links(const char *path, char out[PATH_MAX])
{
    static char target[PATH_MAX], dir[PATH_MAX];
    FileStat st;
    if (str_copy(out, path, PATH_MAX) >= PATH_MAX - 1) return -ENAMETOOLONG;
    for (int i = 0; i < LINKS_MAX; i++) {
        if (os_statat(AT_FDCWD, out, &st, 0) < 0 || (st.mode & S_IFMT) != S_IFLNK) return 0;
        intptr_t n = os_readlinkat(AT_FDCWD, out, target, sizeof target - 1);
        if (n < 0) return n;
        if (n >= (intptr_t)sizeof target - 1) return -ENAMETOOLONG;
        target[n] = 0;
        path_dirname(out, dir, sizeof dir);
        if (target[0] == '/') (void)str_copy(out, target, PATH_MAX);
        else {
            int64_t r = path_join(out, dir, target, PATH_MAX);
            if (r < 0) return (intptr_t)r;
        }
    }
    return -ELOOP;
}

static intptr_t read_all(int fd, char *buf, size_t n)
{
    size_t got = 0;
    while (got < n) {
        intptr_t r = sys_read_retry(fd, buf + got, n - got);
        if (r < 0) return r;
        if (!r) break;
        got += (size_t)r;
    }
    return (intptr_t)got;
}

/* the whole of a file that says it has size bytes, a new block in *data: its length, or -errno */
static intptr_t read_whole(int fd, int64_t size, char **data)
{
    size_t cap = size > 0 ? (size_t)size : BLOCK, got = 0;
    char *buf = mem_alloc(cap + 1);
    if (!buf) return -ENOMEM;
    *data = buf;
    for (;;) {
        intptr_t r = read_all(fd, buf + got, cap - got);
        if (r < 0) return r;
        got += (size_t)r;
        if (size > 0 || got < cap) return (intptr_t)got;
        if (cap >= SIZELESS_MAX) return -EFBIG;
        buf = mem_realloc(buf, cap * 4 + 1);
        if (!buf) return -ENOMEM;
        *data = buf;
        cap *= 4;
    }
}

int edit_file_load(const char *path, EditFile *f, char **data, size_t *len)
{
    *data = nullptr;
    *len = 0;
    f->kept[0] = 0;
    intptr_t r = behind_links(path, f->path);
    if (r < 0) return (int)r;
    intptr_t fd = os_openat(AT_FDCWD, f->path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC, 0);
    if (fd < 0) return (int)fd;
    r = os_fstat((int)fd, &f->st);
    if (r >= 0 && (f->st.mode & S_IFMT) != S_IFREG) r = -EOPNOTSUPP;
    if (r >= 0 && f->st.size > (int64_t)EDIT_MAX) r = -EFBIG;
    if (r >= 0) r = read_whole((int)fd, f->st.size, data);
    (void)os_close((int)fd);
    if (r >= 0) {
        *len = (size_t)r;
        r = os_mem_find_byte(*data, *len, 0) < *len ? EDIT_BINARY : 0;
    }
    if (r) {
        mem_free(*data);
        *data = nullptr;
        return (int)r;
    }
    fd = os_openat(AT_FDCWD, f->path, O_WRONLY | O_NOFOLLOW | O_CLOEXEC, 0);      /* nothing is written: may it be? */
    f->readonly = fd < 0;
    if (fd >= 0) (void)os_close((int)fd);
    return 0;
}

static intptr_t flush(int fd)
{
    intptr_t r;
    while ((r = os_fsync(fd)) == -EINTR) {}
    return r == -EINVAL ? 0 : r;
}

/* the whole text into fd, flushed */
static intptr_t write_text(int fd, EditText *t)
{
    char *buf = mem_alloc(BLOCK);
    intptr_t r = buf ? 0 : -ENOMEM;
    size_t n;
    for (uint64_t at = 0; r >= 0 && (n = edit_read(t, at, buf, BLOCK)); at += n) r = sys_write_all(fd, buf, n);
    mem_free(buf);
    return r < 0 ? r : flush(fd);
}

static void flush_folder(const char *path)
{
    char dir[PATH_MAX];
    path_dirname(path, dir, sizeof dir);
    intptr_t fd = os_openat(AT_FDCWD, dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (fd < 0) return;
    (void)flush((int)fd);                                              /* fault-checked: the text is safe, only its new name may be younger */
    (void)os_close((int)fd);
}

/* the file as it is now against what was read: 0, -ESTALE, 1 when it is gone */
static intptr_t same_file(const EditFile *f)
{
    FileStat st;
    intptr_t r = os_statat(AT_FDCWD, f->path, &st, 0);
    if (r == -ENOENT) return 1;
    if (r < 0) return r;
    if ((st.mode & S_IFMT) != S_IFREG) return -EOPNOTSUPP;
    bool same = st.dev == f->st.dev && st.ino == f->st.ino && st.size == f->st.size && st.mtime == f->st.mtime && st.mtime_nsec == f->st.mtime_nsec;
    return same ? 0 : -ESTALE;
}

/* rights, owner, attributes of the old file (fd) for the new one: false when it cannot be made alike */
static bool alike(int fd, int tmp)
{
    FileStat was, now;
    int owner = g_copy_keep_owner, lost = g_copy_meta_err;
    if (os_fstat(fd, &was) < 0) return false;
    g_copy_keep_owner = 1;
    g_copy_meta_err = 0;
    copy_meta_fd(fd, tmp, &was);
    bool ok = !g_copy_meta_err && os_utimensat(tmp, nullptr, nullptr, 0) >= 0;
    g_copy_keep_owner = owner;
    g_copy_meta_err = lost;
    return ok && os_fstat(tmp, &now) >= 0 && now.uid == was.uid && now.gid == was.gid && now.mode == was.mode;
}

static intptr_t into_itself(int fd, EditText *t)
{
    intptr_t r = write_text(fd, t);
    if (r >= 0) r = os_ftruncate(fd, (int64_t)edit_len(t));
    return r < 0 ? r : flush(fd);
}

/* a whole copy of the text: beside the file, or in the private folder. Its open file, or -errno */
static intptr_t put_aside(const char *path, EditText *t, bool *beside, char tmp[PATH_MAX])
{
    intptr_t fd = fo_overwrite_open(AT_FDCWD, path, 0600, tmp);
    *beside = fd >= 0;
    if (fd == -EACCES || fd == -EPERM || fd == -EROFS || fd == -ENAMETOOLONG) {
        fd = tmp_open_unique("edit", "", tmp, PATH_MAX);
        if (fd < 0) fd = -EIO;
    }
    if (fd < 0) return fd;
    intptr_t r = write_text((int)fd, t);
    if (r >= 0) return fd;
    (void)os_close((int)fd);
    (void)os_unlinkat(AT_FDCWD, tmp, 0);
    return r;
}

/* no file of that name any more: a new one with the rights of the old */
static intptr_t made_anew(EditFile *f, EditText *t)
{
    char tmp[PATH_MAX];
    intptr_t fd = fo_overwrite_open(AT_FDCWD, f->path, 0600, tmp);
    if (fd < 0) return fd;
    intptr_t r = write_text((int)fd, t);
    if (r >= 0) r = os_fchmod((int)fd, f->st.mode & 0777);
    intptr_t c = os_close((int)fd);
    if (r >= 0) r = c;
    if (r >= 0) r = fs_rename_noreplace(tmp, f->path);
    if (r < 0) (void)os_unlinkat(AT_FDCWD, tmp, 0);
    return r;
}

/* the copy of an earlier attempt: there is something better now */
static void drop_kept(EditFile *f)
{
    if (f->kept[0]) (void)os_unlinkat(AT_FDCWD, f->kept, 0);
    f->kept[0] = 0;
}

/* fd: the file, open for writing */
static intptr_t replaced(EditFile *f, EditText *t, int fd, bool force)
{
    char tmp[PATH_MAX];
    bool beside;
    FileStat st;
    intptr_t copy = put_aside(f->path, t, &beside, tmp), r = 0;
    if (copy < 0) return copy;
    bool swap = beside && os_fstat(fd, &st) >= 0 && st.nlink == 1 && alike(fd, (int)copy);
    if (swap) r = flush((int)copy);
    intptr_t c = os_close((int)copy);
    if (swap && r >= 0) r = c;
    if (r >= 0 && !force) r = same_file(f);                            /* writing took a while */
    if (r > 0) r = -ESTALE;
    if (r >= 0 && swap) r = fo_overwrite_commit(AT_FDCWD, tmp, f->path);
    else if (r >= 0) {
        r = into_itself(fd, t);
        if (r < 0) {                                                   /* the file is neither the old nor the new one: the copy stays */
            drop_kept(f);
            (void)str_copy(f->kept, tmp, PATH_MAX);
            (void)os_fstat(fd, &f->st);                                /* fault-checked: that it changed is our doing; else it is asked about */
            return r;
        }
        (void)os_unlinkat(AT_FDCWD, tmp, 0);
    }
    if (r < 0) (void)os_unlinkat(AT_FDCWD, tmp, 0);
    return r;
}

int edit_file_save(EditFile *f, EditText *t, bool force)
{
    intptr_t r = same_file(f);
    if (r == 1) {
        r = made_anew(f, t);
    } else if (r >= 0 || (r == -ESTALE && force)) {
        intptr_t fd = os_openat(AT_FDCWD, f->path, O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0);
        if (fd == -EACCES) fd = os_openat(AT_FDCWD, f->path, O_WRONLY | O_NOFOLLOW | O_CLOEXEC, 0);
        r = fd;
        if (fd >= 0) {
            r = replaced(f, t, (int)fd, force);
            (void)os_close((int)fd);                                   /* the old file, or what is flushed already */
        }
    }
    if (r < 0) return (int)r;
    drop_kept(f);
    flush_folder(f->path);
    (void)os_statat(AT_FDCWD, f->path, &f->st, 0);                     /* fault-checked: saved it is; at worst the next time asks */
    f->readonly = false;
    edit_saved(t);
    return 0;
}

static intptr_t rescue_at(const char *base, EditText *t, char out[PATH_MAX])
{
    char num[24];
    intptr_t fd = -EEXIST;
    if (str_len(base) > PATH_MAX - 32) return -ENAMETOOLONG;
    for (uint64_t i = 0; i < 100 && fd == -EEXIST; i++) {
        (void)str_copy(out, base, PATH_MAX);
        (void)str_cat(out, ".save", PATH_MAX);
        num[u64_to_dec(i, num)] = 0;
        if (i) (void)str_cat(out, num, PATH_MAX);
        fd = os_openat(AT_FDCWD, out, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    }
    if (fd < 0) return fd;
    intptr_t r = write_text((int)fd, t), c = os_close((int)fd);
    if (r >= 0) r = c;
    if (r < 0) (void)os_unlinkat(AT_FDCWD, out, 0);
    return r;
}

int edit_file_rescue(const EditFile *f, EditText *t, char out[PATH_MAX])
{
    char home[PATH_MAX];
    intptr_t r = str_starts_with(f->path, "/tmp/duop-") ? -EXDEV : rescue_at(f->path, t, out);      /* the copy of a file of a server */
    if (r >= 0 || !g_edit_home || !*g_edit_home) return (int)r;
    if (path_join(home, g_edit_home, path_basename(f->path), PATH_MAX) < 0) return (int)r;
    return (int)rescue_at(home, t, out);
}
