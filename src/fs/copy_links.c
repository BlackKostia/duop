/* src/fs/copy_links.c - names of one file stay names of one file in the copy (freestanding C23).
 *
 * A copied file with several names (nlink > 1) is remembered by device and inode with the path of its copy; its next name becomes a hard
 * link to that copy. The copy is looked at again first: only a regular file with the size and time of the source is linked to, so one
 * changed or replaced meanwhile, or a reused inode number, costs a separate copy and never wrong contents. The table lives as long as the
 * worker process of a batch; in the UI process each copy starts empty. Past LINKS_MAX bytes, or without memory, further names are copied
 * as files of their own. */
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"

#define LINK_BUCKETS 16384u            /* power of two */
#define LINKS_MAX (256u << 20)         /* bytes of remembered paths */

typedef struct LinkRec { uint64_t dev, ino; uint32_t next, len; } LinkRec;   /* then the path, NUL ended, padded to 8 */

static uint32_t *g_lk_head;            /* offset of the first record + 1, 0 = empty */
static uint8_t *g_lk_mem;
static size_t g_lk_len, g_lk_cap;

static uint32_t bucket(const FileStat *st)
{
    return (uint32_t)(((st->ino ^ st->dev << 40) * 0x9E3779B97F4A7C15ull) >> 40) & (LINK_BUCKETS - 1);
}

void copy_links_reset(void)
{
    mem_free(g_lk_head);
    mem_free(g_lk_mem);
    g_lk_head = nullptr;
    g_lk_mem = nullptr;
    g_lk_len = g_lk_cap = 0;
}

/* the path of dname in ddir: 0, or -errno */
static intptr_t full_path(int ddir, const char *dname, char *out)
{
    if (ddir == AT_FDCWD) return str_copy(out, dname, PATH_MAX) >= PATH_MAX - 1 ? -ENAMETOOLONG : 0;
    char link[40] = "/proc/self/fd/";
    link[14 + u64_to_dec((uint64_t)ddir, link + 14)] = 0;
    intptr_t n = os_readlinkat(AT_FDCWD, link, out, PATH_MAX - 1);
    if (n < 0) return n;
    out[n] = 0;
    return path_join(out, out, dname, PATH_MAX);
}

/* remembers that the file st was copied to dname in ddir (best effort) */
void copy_links_add(const FileStat *st, int ddir, const char *dname)
{
    char path[PATH_MAX];
    if (full_path(ddir, dname, path) < 0) return;
    if (!g_lk_head) {
        g_lk_head = mem_alloc(LINK_BUCKETS * sizeof *g_lk_head);
        if (!g_lk_head) return;
        mem_zero(g_lk_head, LINK_BUCKETS * sizeof *g_lk_head);
    }
    size_t len = str_len(path) + 1, need = (sizeof(LinkRec) + len + 7) & ~(size_t)7;
    if (g_lk_len + need > g_lk_cap) {
        size_t cap = g_lk_cap ? g_lk_cap * 2 : 65536;
        if (cap > LINKS_MAX) return;
        uint8_t *m = mem_realloc(g_lk_mem, cap);
        if (!m) return;
        g_lk_mem = m;
        g_lk_cap = cap;
    }
    uint32_t *head = &g_lk_head[bucket(st)];
    LinkRec *rec = (LinkRec *)(g_lk_mem + g_lk_len);
    *rec = (LinkRec){st->dev, st->ino, *head, (uint32_t)len};
    __builtin_memcpy(rec + 1, path, len);
    *head = (uint32_t)g_lk_len + 1;                                    /* the newest copy of a file is found first */
    g_lk_len += need;
}

/* makes dname in ddir a hard link to the copy of st made before: 0, or -errno (-ENOENT: none that can be used) */
intptr_t copy_links_try(const FileStat *st, int ddir, const char *dname)
{
    if (!g_lk_head) return -ENOENT;
    for (uint32_t at = g_lk_head[bucket(st)]; at;) {
        const LinkRec *rec = (const LinkRec *)(g_lk_mem + at - 1);
        at = rec->next;
        if (rec->dev != st->dev || rec->ino != st->ino) continue;
        const char *path = (const char *)(rec + 1);
        FileStat d;
        if (os_statat(AT_FDCWD, path, &d, 0) < 0 || (d.mode & S_IFMT) != S_IFREG) return -ENOENT;
        if (d.size != st->size || d.mtime != st->mtime || d.mtime_nsec != st->mtime_nsec) return -ENOENT;
        return os_linkat(AT_FDCWD, path, ddir, dname, 0);
    }
    return -ENOENT;
}
