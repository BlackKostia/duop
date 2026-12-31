/* src/fs/move_copied.c - what a copy has copied, so that a move across file systems removes that and nothing else (freestanding C23).
 *
 * The copy of a large folder takes minutes, and the source stays in use. While it runs, every entry is noted as it was just before it was
 * copied: where it is in the tree, its type and, for a file or a link, its size and time. The removal walks the source and takes away only
 * the entries that are noted and still look the same. One that came in or was written to meanwhile stays, with the folders above it, and the
 * result is FS_ERR_LEFT. Inode numbers are not compared: FAT and many FUSE file systems give a file another one once it has left the cache.
 * The notes are 8 bytes for each entry; without memory for them nothing is removed. */
#include "duop_fs.h"
#include "duop_pal.h"
#include "duop_seu.h"
#include "duop_string.h"
#include "duop_task.h"

#define MAX_DIR_DEPTH 512
#define DENTS_CAP 32752
#define FIRST_SLOTS 4096u              /* power of two */

static struct {
    uint64_t *slot;                    /* open addressing; 0 = free */
    size_t cap, used;
    uint64_t at;                       /* the folder the copy is in */
    bool on, lost;                     /* lost: a note found no memory */
} g;

static uint64_t mix(uint64_t h, uint64_t v)
{
    h = (h ^ v) * 0x9E3779B97F4A7C15ull;
    return h ^ h >> 29;
}

static uint64_t below(uint64_t at, const char *name) { return mix(at, seu_fingerprint(name)); }

static uint64_t mark(uint64_t at, const char *name, const FileStat *st)
{
    uint32_t type = st->mode & S_IFMT;
    uint64_t h = mix(below(at, name), type);
    if (type == S_IFREG || type == S_IFLNK) h = mix(mix(mix(h, (uint64_t)st->size), (uint64_t)st->mtime), st->mtime_nsec);
    return h ? h : 1;
}

static uint64_t *find(uint64_t *slot, size_t cap, uint64_t h)
{
    size_t i = (size_t)(h >> 7) & (cap - 1);
    while (slot[i] && slot[i] != h) i = (i + 1) & (cap - 1);
    return &slot[i];
}

static bool grow(void)
{
    size_t cap = g.cap ? g.cap * 2 : FIRST_SLOTS;
    uint64_t *slot = mem_alloc(cap * sizeof *slot);
    if (!slot) return false;
    mem_zero(slot, cap * sizeof *slot);
    for (size_t i = 0; i < g.cap; i++)
        if (g.slot[i]) *find(slot, cap, g.slot[i]) = g.slot[i];
    mem_free(g.slot);
    g.slot = slot;
    g.cap = cap;
    return true;
}

static void add(uint64_t h)
{
    if (g.used * 2 >= g.cap && !grow()) {
        g.lost = true;
        return;
    }
    uint64_t *s = find(g.slot, g.cap, h);
    if (!*s) g.used++;
    *s = h;
}

/* dst, or the folder it is to be made in, lies in the folder sst: seen from below, so neither a symlink nor a mount hides it */
static bool lies_inside(const char *dst, const FileStat *sst)
{
    char up[PATH_MAX];
    FileStat st, last = {.dev = UINT64_MAX};
    intptr_t fd = os_openat(AT_FDCWD, dst, O_PATH | O_DIRECTORY | O_CLOEXEC, 0);
    if (fd < 0) {
        path_dirname(dst, up, sizeof up);
        fd = os_openat(AT_FDCWD, up, O_PATH | O_DIRECTORY | O_CLOEXEC, 0);
    }
    bool in = false;
    while (fd >= 0 && !in && os_fstat((int)fd, &st) >= 0 && (st.dev != last.dev || st.ino != last.ino)) {
        in = st.dev == sst->dev && st.ino == sst->ino;
        last = st;
        intptr_t next = os_openat((int)fd, "..", O_PATH | O_DIRECTORY | O_CLOEXEC, 0);
        (void)os_close((int)fd);
        fd = next;
    }
    if (fd >= 0) (void)os_close((int)fd);
    return in;
}

intptr_t copied_begin(const char *src, const char *dst)
{
    FileStat st;
    copied_end();
    intptr_t r = os_statat(AT_FDCWD, src, &st, 0);
    if (r < 0) return r;
    if ((st.mode & S_IFMT) == S_IFDIR && lies_inside(dst, &st)) return -FS_ERR_SAME;
    g.on = true;
    add(mark(0, "", &st));
    return 0;
}

void copied_end(void)
{
    mem_free(g.slot);
    g.slot = nullptr;
    g.cap = g.used = 0;
    g.at = 0;
    g.on = g.lost = false;
}

CopiedAt copied_enter(int dfd, const char *name)
{
    CopiedAt c = {.up = g.at};
    FileStat st;
    if (!g.on) return c;
    if (os_statat(dfd, name, &st, 0) >= 0) c.mark = mark(g.at, name, &st);
    g.at = below(g.at, name);
    return c;
}

void copied_leave(CopiedAt c, bool copied)
{
    if (!g.on) return;
    g.at = c.up;
    if (copied && c.mark) add(c.mark);
}

typedef struct Walk { int depth; bool left; } Walk;

static intptr_t remove_entry(Walk *w, int dfd, const char *name, uint64_t at, bool top);

static intptr_t remove_below(Walk *w, int dfd, uint64_t at)
{
    if (w->depth >= MAX_DIR_DEPTH) return -ENAMETOOLONG;
    char *buf = mem_alloc(DENTS_CAP);
    if (!buf) return -ENOMEM;
    intptr_t r = 0, n = 0;
    w->depth++;
    while (r >= 0 && (n = os_dir_read(dfd, buf, DENTS_CAP)) > 0) {
        size_t pos = 0;
        uint8_t type;
        const char *name;
        while (r >= 0 && (name = os_dir_next_ex(buf, (size_t)n, &pos, &type))) {
            if (name[0] == '.' && (!name[1] || (name[1] == '.' && !name[2]))) continue;
            r = remove_entry(w, dfd, name, at, false);
        }
    }
    w->depth--;
    mem_free(buf);
    return r < 0 ? r : n;
}

/* top: the entry the move is about; name is its path then */
static intptr_t remove_entry(Walk *w, int dfd, const char *name, uint64_t at, bool top)
{
    FileStat st;
    intptr_t r = os_statat(dfd, name, &st, 0);
    if (r < 0) return r == -ENOENT && !top ? 0 : r;                     /* somebody else took it away */
    bool dir = (st.mode & S_IFMT) == S_IFDIR;
    uint64_t h = top ? mark(0, "", &st) : mark(at, name, &st);
    bool noted = g.cap && *find(g.slot, g.cap, h) == h;
    if (dir) {
        intptr_t fd = os_openat(dfd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0);
        if (fd < 0) return fd;
        r = remove_below(w, (int)fd, top ? 0 : below(at, name));
        (void)os_close((int)fd);
        if (r < 0) return r;
    }
    if (noted) {
        r = os_unlinkat(dfd, name, dir ? AT_REMOVEDIR : 0);
        if (r == -ENOTEMPTY || (dir && r == -EEXIST)) noted = false;
        else if (r < 0) return r;
    }
    if (!noted) {
        w->left = true;
        return 0;
    }
    if (!top) fs_progress_begin(name);
    fs_progress_item();
    return 0;
}

intptr_t copied_remove(const char *src)
{
    if (g.lost) return -ENOMEM;
    uint64_t fp = seu_fingerprint(src);
    Walk w = {};
    fs_progress_begin(src);
    intptr_t r = remove_entry(&w, AT_FDCWD, src, 0, true);
    if (r < 0) return r;
    if (seu_fingerprint(src) != fp) return -EIO;                        /* as in fs_delete_recursive: the answer is about the right name (SEU) */
    if (w.left) return -FS_ERR_LEFT;
    FileStat st;
    r = os_statat(AT_FDCWD, src, &st, 0);
    return r == -ENOENT ? 0 : r < 0 ? r : -EIO;
}
