/* src/fs/dir_fuzzy_walk.c - bounded tree collector of the fuzzy finder (freestanding C23; replaces dir_fuzzy_walk.s and the walker of
 * dir_fuzzy.s). Names relative to the root are packed into the caller's pool and listed in FuzzyItem records, folder by folder from the root
 * down: when there are too many, the near ones are there. The list itself is the queue of folders still to read. ".", ".." and ".git" are
 * skipped, symlinks are listed but never entered. */
#include "duop_fs.h"
#include "duop_pal.h"
#include "duop_string.h"

#define FUZZY_DENTS 32768

bool g_fuzzy_cut;

typedef struct {
    char dents[FUZZY_DENTS];
    char abs[PATH_MAX];            /* the folder being read */
    char rel[PATH_MAX];            /* an entry of it, relative to the collected root */
} FuzzyBuf;

typedef struct {
    char *pool;
    uint32_t used, cap;
    FuzzyItem *items;
    int32_t count, max;
    FuzzyBuf *b;
} FuzzyCtx;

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
static bool fz_push(FuzzyCtx *cx, const char *rel, uint8_t type)
{
    uint32_t len = (uint32_t)str_len(rel) + 1;
    if (cx->count >= cx->max || len > cx->cap - cx->used) return false;
    char *p = cx->pool + cx->used;
    cx->used += len;
    str_copy(p, rel, len);
    cx->items[cx->count++] = (FuzzyItem){.path = p, .is_dir = type == PAL_DT_DIR};
    return true;
}

/* the entries of cx->b->abs, which is rel_pfx from the root: false when there is no room for all */
static bool fz_dir(FuzzyCtx *cx, const char *rel_pfx)
{
    FuzzyBuf *b = cx->b;
    intptr_t fd = os_openat(AT_FDCWD, b->abs, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0), n;
    if (fd < 0) return true;
    bool room = true;
    while (room && (n = os_dir_read((int)fd, b->dents, FUZZY_DENTS)) > 0) {
        size_t pos = 0;
        uint8_t type;
        for (const char *name; room && (name = os_dir_next_ex(b->dents, (size_t)n, &pos, &type));) {
            if (fz_skip(name) || fz_join(b->rel, rel_pfx, name) < 0) continue;
            FileStat st;
            if (type == PAL_DT_UNKNOWN && os_statat((int)fd, name, &st, 0) >= 0 && (st.mode & S_IFMT) == S_IFDIR) type = PAL_DT_DIR;
            room = fz_push(cx, b->rel, type);
        }
    }
    os_close((int)fd);
    return room;
}

int dir_fuzzy_collect(const char *root, char *pool, int pool_cap, FuzzyItem *items, int max_items)
{
    FuzzyCtx cx = {.pool = pool, .cap = (uint32_t)pool_cap, .items = items, .max = max_items};
    FuzzyBuf *buf = mem_alloc(sizeof *buf);
    g_fuzzy_cut = true;
    if (!buf) return 0;
    cx.b = buf;
    int64_t end = os_clock_ms() + FUZZY_MAX_MS;
    bool room = fz_join(buf->abs, "", root) < 0 || fz_dir(&cx, "");
    for (int32_t i = 0; room && i < cx.count; i++) {
        if (!items[i].is_dir || fz_join(buf->abs, root, items[i].path) < 0) continue;
        room = os_clock_ms() < end && fz_dir(&cx, items[i].path);
    }
    g_fuzzy_cut = !room;
    mem_free(buf);
    return cx.count;
}
