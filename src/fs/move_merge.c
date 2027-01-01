/* src/fs/move_merge.c - a folder moved onto a folder of the same name on the same file system (freestanding C23).
 *
 * rename(2) replaces only an empty folder. Here every entry goes into the other folder by a rename of its own: folders that are in both are
 * merged in the same way, and anything else that is there already is asked about, as in a copy. A folder left empty is removed; one that keeps
 * what the user skipped stays. Each step is noted for Ctrl+Z. */
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_task.h"
#include "duop_undo.h"

#define MAX_DIR_DEPTH 512
#define DENTS_CAP 32752

static char g_src[PATH_MAX], g_dst[PATH_MAX];                          /* the two folders in work; a name is put behind them and taken off again */
static bool g_skipped;

static intptr_t merge(const FileStat *st, int depth);

static bool is_dir(const FileStat *st) { return (st->mode & S_IFMT) == S_IFDIR; }

static intptr_t merge_entry(const char *name, int depth)
{
    size_t sn = str_len(g_src), dn = str_len(g_dst);
    FileStat s, d;
    intptr_t r = path_join(g_src, g_src, name, PATH_MAX);
    if (r >= 0) r = path_join(g_dst, g_dst, name, PATH_MAX);
    if (r >= 0) r = os_statat(AT_FDCWD, g_src, &s, 0);
    if (r >= 0) {
        bool both = is_dir(&s) && os_statat(AT_FDCWD, g_dst, &d, 0) >= 0 && is_dir(&d) && s.dev == d.dev && s.ino != d.ino;
        r = both ? merge(&s, depth + 1) : fs_move_recursive(g_src, g_dst);
        if (r >= 0 && !both && os_statat(AT_FDCWD, g_src, &s, 0) >= 0) g_skipped = true;
    } else if (r == -ENOENT) {
        r = 0;                                                         /* somebody else took it away */
    }
    g_src[sn] = g_dst[dn] = 0;
    return r;
}

static intptr_t merge(const FileStat *st, int depth)
{
    if (depth >= MAX_DIR_DEPTH) return -ENAMETOOLONG;
    intptr_t fd = os_openat(AT_FDCWD, g_src, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0);
    if (fd < 0) return fd;
    char *buf = mem_alloc(DENTS_CAP);
    intptr_t r = buf ? 0 : -ENOMEM, n = 0;
    while (r >= 0 && (n = os_dir_read((int)fd, buf, DENTS_CAP)) > 0) {
        size_t pos = 0;
        uint8_t type;
        const char *name;
        while (r >= 0 && (name = os_dir_next_ex(buf, (size_t)n, &pos, &type))) {
            if (name[0] == '.' && (!name[1] || (name[1] == '.' && !name[2]))) continue;
            r = fs_progress_cancelled() ? -ECANCELED : merge_entry(name, depth);
        }
    }
    mem_free(buf);
    (void)os_close((int)fd);
    if (r < 0 || n < 0) return r < 0 ? r : n;
    r = os_unlinkat(AT_FDCWD, g_src, AT_REMOVEDIR);
    if (r == -ENOTEMPTY || r == -EEXIST) return g_skipped ? 0 : -FS_ERR_LEFT;
    if (r >= 0 && g_copy_notes) {
        g_copy_notes->leave(false, st, AT_FDCWD, g_src, AT_FDCWD, g_dst);
        g_copy_notes->moved(UM_MOVED);
    }
    return r;
}

intptr_t fs_move_merge(const char *src, const char *dst, intptr_t why)
{
    FileStat s, d;
    if (os_statat(AT_FDCWD, src, &s, 0) < 0 || os_statat(AT_FDCWD, dst, &d, 0) < 0 || !is_dir(&s) || !is_dir(&d)) return why;
    if (fs_lies_inside(src, &d)) return why;                           /* a folder over the one it is in: entries of both would mix while it runs */
    (void)str_copy(g_src, src, PATH_MAX);
    (void)str_copy(g_dst, dst, PATH_MAX);
    g_skipped = false;
    return merge(&s, 0);
}
