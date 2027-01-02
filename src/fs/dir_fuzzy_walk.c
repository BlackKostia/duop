/* src/fs/dir_fuzzy_walk.c - bounded tree collector of the fuzzy finder (freestanding C23; replaces dir_fuzzy_walk.s and the walker of
 * dir_fuzzy.s). It works in steps of some milliseconds, so the window is there while it reads. Names relative to the root are packed into the
 * caller's pool and listed in FuzzyItem records, folder by folder from the root down: when there are too many, the near ones are there. The list
 * itself is the queue of folders still to read. ".", ".." and ".git" are skipped, symlinks are listed but never entered. */
#include "duop_fs.h"
#include "duop_pal.h"
#include "duop_string.h"

/* dst = pfx + "/" + name (just name for an empty pfx); -1 when the result would not fit PATH_MAX */
static int fz_join(char *dst, const char *pfx, const char *name)
{
    if (!*pfx) {
        if (str_len(name) >= PATH_MAX) return -1;
        str_copy(dst, name, PATH_MAX);
        return 0;
    }
    if (str_len(pfx) >= PATH_MAX - 2) return -1;
    size_t n = str_copy(dst, pfx, PATH_MAX);
    if (!n || dst[n - 1] != '/') {
        if (n >= PATH_MAX - 2) return -1;
        dst[n++] = '/';
    }
    size_t room = PATH_MAX - 1 - n;
    if (str_len(name) > room) return -1;
    str_copy(dst + n, name, room + 1);
    return 0;
}

static bool fz_skip(const char *n)
{
    return n[0] == '.' && (!n[1] || (n[1] == '.' && !n[2]) || (n[1] == 'g' && n[2] == 'i' && n[3] == 't' && !n[4]));
}

/* false: no room, the collection ends here */
static bool fz_push(FuzzyWalk *w, uint8_t type)
{
    uint32_t len = (uint32_t)str_len(w->rel) + 1;
    if (w->count >= w->max || len > w->cap - w->used) return false;
    char *p = w->pool + w->used;
    w->used += len;
    str_copy(p, w->rel, len);
    w->items[w->count++] = (FuzzyItem){.path = p, .is_dir = type == PAL_DT_DIR};
    return true;
}

static void fz_end(FuzzyWalk *w, bool cut)
{
    if (w->fd >= 0) (void)os_close(w->fd);
    w->fd = -1;
    w->busy = false;
    w->cut = cut;
}

/* the next folder of the list, the root first; one that cannot be opened is passed over */
static void fz_open_next(FuzzyWalk *w)
{
    const char *sub = "";
    if (w->cur >= 0) {
        while (w->cur < w->count && !w->items[w->cur].is_dir) w->cur++;
        if (w->cur >= w->count) { fz_end(w, false); return; }
        sub = w->items[w->cur].path;
    }
    w->cur++;
    w->pfx = sub;
    if (fz_join(w->abs, *sub ? w->root : "", *sub ? sub : w->root) < 0) return;
    intptr_t fd = os_openat(AT_FDCWD, w->abs, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0);
    if (fd >= 0) w->fd = (int)fd;
}

/* what one call of the system gave of the open folder; an entry whose kind takes a call of its own ends the turn */
static void fz_read(FuzzyWalk *w)
{
    if (w->pos >= w->got) {
        intptr_t n = os_dir_read(w->fd, w->dents, sizeof w->dents);
        w->pos = 0;
        w->got = n > 0 ? (size_t)n : 0;
        if (n <= 0) {
            (void)os_close(w->fd);
            w->fd = -1;
            return;
        }
    }
    uint8_t type;
    for (const char *name; (name = os_dir_next_ex(w->dents, w->got, &w->pos, &type));) {
        if (fz_skip(name) || fz_join(w->rel, w->pfx, name) < 0) continue;
        FileStat st;
        bool asked = type == PAL_DT_UNKNOWN;
        if (asked && os_statat(w->fd, name, &st, 0) >= 0 && (st.mode & S_IFMT) == S_IFDIR) type = PAL_DT_DIR;
        if (!fz_push(w, type)) { fz_end(w, true); return; }
        if (asked) return;
    }
    w->pos = w->got;
}

FuzzyWalk *fuzzy_walk_new(const char *root, char *pool, int pool_cap, FuzzyItem *items, int max_items)
{
    FuzzyWalk *w = mem_alloc(sizeof *w);
    if (!w) return nullptr;
    w->root = root;
    w->pool = pool;
    w->cap = (uint32_t)pool_cap;
    w->used = 0;
    w->items = items;
    w->max = max_items;
    w->count = 0;
    w->cur = -1;
    w->fd = -1;
    w->pos = w->got = 0;
    w->busy = true;
    w->cut = false;
    return w;
}

bool fuzzy_walk_step(FuzzyWalk *w, int ms)
{
    int64_t end = os_clock_ms() + ms;
    while (w->busy) {
        if (w->fd < 0) fz_open_next(w);
        else fz_read(w);
        if (os_clock_ms() >= end) break;
    }
    return w->busy;
}

void fuzzy_walk_free(FuzzyWalk *w)
{
    if (!w) return;
    fz_end(w, true);
    mem_free(w);
}
