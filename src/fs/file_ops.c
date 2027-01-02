/* src/fs/file_ops.c - the small file operations and the data path of the copy engine (freestanding C23; replaces file_ops.s, kept
 * as tests/harness/file_ops_reference.s).
 *
 * copy_data moves the bytes of one file: FICLONE reflink (O(1) copy-on-write on Btrfs / XFS / bcachefs), else copy_file_range in
 * 4 MiB steps, else read / write through ONE shared 256 KiB buffer (no allocation per file). Of a file with holes only the data between
 * them is moved (SEEK_DATA / SEEK_HOLE). It reports progress and honours a
 * cancel request through the fs_progress_* hooks (task.s), which do nothing outside a background worker. */
#include "duop_fs.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_task.h"
#include "duop_tui.h"
#include "i18n_slots.h"

#define CFR_CHUNK 4194304
#define COPY_BUF_SIZE 262144
#define SEEK_SET 0
#define SEEK_DATA 3
#define SEEK_HOLE 4

static uint8_t *g_copy_buf;       /* lazily allocated, reused for every file */

/* the localised message of a -errno result of the file operations (generic text for anything unexpected) */
const char *fs_errno_message(int neg_errno)
{
    const LangStrings *l = i18n_get();
    switch (-neg_errno) {
    case EACCES: return l->s[LS_err_perm];
    case EEXIST: return l->s[LS_err_exists];
    case ENOENT: return l->s[LS_err_noent];
    case ENOTEMPTY: return l->s[LS_err_notempty];
    case EISDIR: return l->s[LS_err_isdir];
    case ENOTDIR: return l->s[LS_err_notdir];
    case FS_ERR_SAME: return l->s[LS_err_same];
    case FS_ERR_LEFT: return l->s[LS_err_left];
    case ECANCELED: return l->s[LS_err_canceled];
    case EBUSY: case ETXTBSY: return l->s[LS_err_in_use];
    case EOPNOTSUPP: return l->s[LS_err_special];
    case ENOKEY: return l->s[LS_err_locked];
    case EKEYREJECTED: return l->s[LS_err_key];
    case EBADMSG: return l->s[LS_err_verify];
    default: return l->s[LS_err_generic];
    }
}

intptr_t fs_mkdir(const char *path) { return os_mkdirat(AT_FDCWD, path, 0755); }

/* creates an empty file; an existing one is an error (-EEXIST) */
intptr_t fs_touch(const char *path)
{
    intptr_t fd = os_openat(AT_FDCWD, path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (fd < 0) return fd;
    (void)os_close((int)fd);
    return 0;
}

intptr_t fs_rename(const char *old_path, const char *new_path)
{
    return os_renameat2(AT_FDCWD, old_path, AT_FDCWD, new_path, 0);   /* safe-overwrite: callers checked the target */
}

/* 0, or -errno (-EEXIST: the target exists). Without RENAME_NOREPLACE in the kernel or the file system the target is looked at
 * first (no-follow: a dangling symlink there counts as existing). */
intptr_t fs_rename_noreplace(const char *old_path, const char *new_path)
{
    intptr_t r = os_renameat2(AT_FDCWD, old_path, AT_FDCWD, new_path, RENAME_NOREPLACE);
    if (r != -EINVAL && r != -ENOSYS) return r;
    FileStat st;
    int s = os_statat(AT_FDCWD, new_path, &st, 0);
    if (s >= 0) return -EEXIST;
    if (s != -ENOENT) return s;
    return os_renameat2(AT_FDCWD, old_path, AT_FDCWD, new_path, 0);   /* safe-overwrite: the target was just verified absent */
}

/* 1 when dst is src (trailing '/' ignored) or lies strictly inside it */
int path_is_same_or_descendant(const char *src, const char *dst)
{
    size_t n = str_len(src);
    while (n > 1 && src[n - 1] == '/') n--;
    if (!n) return 0;
    for (size_t i = 0; i < n; i++)
        if (src[i] != dst[i]) return 0;
    if (n == 1 && src[0] == '/') return 1;
    return dst[n] == 0 || dst[n] == '/';
}

/* at most left bytes from the positions of both files */
static intptr_t copy_rw(int sfd, int dfd, uint64_t left)
{
    if (!g_copy_buf) g_copy_buf = mem_alloc(COPY_BUF_SIZE);
    if (!g_copy_buf) return -ENOMEM;
    while (left) {
        intptr_t r = os_read(sfd, g_copy_buf, left < COPY_BUF_SIZE ? (size_t)left : COPY_BUF_SIZE);
        if (r == -EINTR) {                                             /* SIGTERM of a cancel request breaks blocking reads */
            if (fs_progress_cancelled()) return -ECANCELED;
            continue;
        }
        if (r <= 0) return r;
        if (g_fs_progress && g_fs_progress->paused && fs_progress_cancelled()) return -ECANCELED;      /* what a source gave during a pause waits for its end */
        intptr_t w = sys_write_all(dfd, g_copy_buf, (size_t)r);
        if (w < 0) return w;
        fs_progress_bytes((uint64_t)w);
        if (fs_progress_cancelled()) return -ECANCELED;
        left -= (uint64_t)r;
    }
    return 0;
}

/* the same inside the kernel, read / write where that is not possible */
static intptr_t copy_span(int sfd, int dfd, uint64_t left)
{
    bool moved = false;
    while (left) {
        intptr_t r = os_copy_file_range(sfd, dfd, left < CFR_CHUNK ? (size_t)left : CFR_CHUNK);
        if (r == 0) return 0;
        if (r > 0) {
            moved = true;
            left -= (uint64_t)r;
            fs_progress_bytes((uint64_t)r);
            if (fs_progress_cancelled()) return -ECANCELED;
            continue;
        }
        if (r == -EINTR) {
            if (fs_progress_cancelled()) return -ECANCELED;
            continue;
        }
        if (moved) return r;                                           /* failure after progress: a genuine I/O error */
        if (r == -EXDEV || r == -EOPNOTSUPP || r == -EINVAL || r == -ENOSYS || r == -EBADF) return copy_rw(sfd, dfd, left);
        return r;
    }
    return 0;
}

/* the size of a regular sfd with a hole before its end, when dfd is an empty regular file; else 0 with sfd at its start */
static int64_t sparse_size(int sfd, int dfd)
{
    FileStat s, d;
    if (os_fstat(sfd, &s) < 0 || s.size <= 0) return 0;
    intptr_t hole = os_lseek(sfd, 0, SEEK_HOLE);
    if (hole < 0) return 0;                                            /* unknown to this file system: the position did not move */
    if (hole < s.size && os_fstat(dfd, &d) >= 0 && (d.mode & S_IFMT) == S_IFREG && !d.size) return s.size;
    return os_lseek(sfd, 0, SEEK_SET) < 0 ? -1 : 0;
}

/* the data between the holes; a hole counts as moved bytes. A source truncated meanwhile gives a shorter copy, as without holes */
static intptr_t copy_sparse(int sfd, int dfd, int64_t size)
{
    for (int64_t pos = 0; pos < size;) {
        int64_t data = os_lseek(sfd, pos, SEEK_DATA);
        if (data == -ENXIO || data > size) data = size;                /* nothing but a hole up to the end */
        if (data < 0) return data;
        fs_progress_bytes((uint64_t)(data - pos));
        if (data == size) break;
        int64_t end = os_lseek(sfd, data, SEEK_HOLE);
        if (end == -ENXIO || end > size) end = size;
        if (end < 0) return end;
        intptr_t r = os_lseek(sfd, data, SEEK_SET);
        if (r >= 0) r = os_lseek(dfd, data, SEEK_SET);
        if (r >= 0) r = copy_span(sfd, dfd, (uint64_t)(end - data));
        if (r < 0) return r;
        pos = end;
    }
    FileStat st;
    intptr_t r = os_fstat(sfd, &st);
    return r < 0 ? r : os_ftruncate(dfd, st.size < size ? st.size : size);
}

/* the data of sfd into dfd: 0, -errno or -ECANCELED */
intptr_t copy_data(int sfd, int dfd, int is_regular)
{
    if (!is_regular) return copy_rw(sfd, dfd, UINT64_MAX);
    if (os_clone_file(sfd, dfd) == 0) {                                /* reflinked: account the whole size at once */
        FileStat st;
        if (os_fstat(sfd, &st) >= 0) fs_progress_bytes((uint64_t)st.size);
        return 0;
    }
    int64_t sparse = sparse_size(sfd, dfd);
    if (sparse < 0) return -EIO;
    return sparse ? copy_sparse(sfd, dfd, sparse) : copy_span(sfd, dfd, UINT64_MAX);
}
