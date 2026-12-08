/* src/fs/arc_pack_sel.c - what a pack run leaves out (exclude patterns) and what a tar stores once (hard links) (freestanding C23).
 *
 * Patterns follow the habit of tar --exclude: a pattern without '/' is matched against the last part of the archive path, so it applies at any
 * depth; one with '/' is matched against the end of the path starting at a part boundary ("deep/a" matches "src/deep/a", not "src/deep/b/a");
 * a leading '/' anchors it to the whole path; a trailing '/' makes it match folders only. '*' and '?' never match '/', and case counts.
 * Hard links are remembered by device and inode in an open-addressing table with the archive name of the first occurrence; the table is
 * bounded (PACK_LINKS_MAX), and when it cannot grow the further names simply hold the data again. */
#include "duop_arcpack_int.h"
#include "duop_oop.h"
#include "duop_string.h"

/* s[0, sn) against p[0, pn): '*' any run within a part, '?' one byte but '/', the rest as it is */
static bool glob(const char *s, size_t sn, const char *p, size_t pn)
{
    size_t si = 0, pi = 0, star = SIZE_MAX, mark = 0;
    while (si < sn) {
        if (pi < pn && p[pi] == '*') {
            star = pi++;
            mark = si;
        } else if (pi < pn && (p[pi] == '?' ? s[si] != '/' : p[pi] == s[si])) {
            si++;
            pi++;
        } else if (star != SIZE_MAX && s[mark] != '/') {          /* the last '*' takes one more byte */
            si = ++mark;
            pi = star + 1;
        } else {
            return false;
        }
    }
    while (pi < pn && p[pi] == '*') pi++;
    return pi == pn;
}

static bool match_one(const char *p, size_t pn, const char *path, size_t n, bool dir)
{
    if (pn && p[pn - 1] == '/') {
        if (!dir) return false;
        pn--;
    }
    if (pn && p[0] == '/') return glob(path, n, p + 1, pn - 1);
    bool slash = false;
    for (size_t i = 0; i < pn; i++) slash |= p[i] == '/';
    for (size_t i = n; i-- > 0;) {                                     /* every start of a part, from the last */
        if (i && path[i - 1] != '/') continue;
        if (glob(path + i, n - i, p, pn)) return true;
        if (!slash) return false;                                      /* no '/': the last part only */
    }
    return false;
}

bool pack_excluded(const char *list, const char *path, size_t n, bool dir)
{
    for (const char *p = list; p && *p; p += str_len(p) + 1)
        if (match_one(p, str_len(p), path, n, dir)) return true;
    return false;
}

static uint32_t slot_of(uint64_t dev, uint64_t ino, uint32_t cap) { return (uint32_t)(((ino ^ dev << 40) * 0x9E3779B97F4A7C15ull) >> 32) & (cap - 1); }

const char *pack_link_find(const PackLinks *t, uint64_t dev, uint64_t ino)
{
    if (!t->cap) return nullptr;
    for (uint32_t i = slot_of(dev, ino, t->cap);; i = (i + 1) & (t->cap - 1)) {
        const PackLink *s = &t->slot[i];
        if (!s->used) return nullptr;
        if (s->dev == dev && s->ino == ino) return t->arena + s->off;
    }
}

/* the table at twice its size (or 1024 slots): false when out of memory */
static bool grow(PackLinks *t)
{
    uint32_t cap = t->cap ? t->cap * 2 : 1024;
    PackLink *s = mem_alloc((size_t)cap * sizeof *s);
    if (!s) return false;
    mem_zero(s, (size_t)cap * sizeof *s);
    for (uint32_t k = 0; k < t->cap; k++) {
        if (!t->slot[k].used) continue;
        uint32_t i = slot_of(t->slot[k].dev, t->slot[k].ino, cap);
        while (s[i].used) i = (i + 1) & (cap - 1);
        s[i] = t->slot[k];
    }
    mem_free(t->slot);
    t->slot = s;
    t->cap = cap;
    return true;
}

void pack_link_add(PackLinks *t, uint64_t dev, uint64_t ino, const char *name)
{
    size_t k = str_len(name) + 1;
    if (t->alen + k > UINT32_MAX || t->n >= PACK_LINKS_MAX || ((t->n + 1) * 2 > t->cap && !grow(t))) return;
    if (t->alen + k > t->acap) {
        size_t cap = t->acap ? t->acap * 2 : 16384;
        while (cap < t->alen + k) cap *= 2;
        char *a = mem_realloc(t->arena, cap);
        if (!a) return;
        t->arena = a;
        t->acap = cap;
    }
    __builtin_memcpy(t->arena + t->alen, name, k);
    uint32_t i = slot_of(dev, ino, t->cap);
    while (t->slot[i].used) i = (i + 1) & (t->cap - 1);
    t->slot[i] = (PackLink){dev, ino, (uint32_t)t->alen, 1};
    t->alen += k;
    t->n++;
}

void pack_links_free(PackLinks *t)
{
    mem_free(t->slot);
    mem_free(t->arena);
    mem_zero(t, sizeof *t);
}
