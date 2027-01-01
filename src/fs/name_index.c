/* src/fs/name_index.c - a listing looked up by name at once: two big folders compared (dir_diff.c), and the marks of a list of entries from
 * several folders, where a folder and what lies in it can both be marked (freestanding C23). */
#include "duop_fs.h"
#include "duop_stack.h"
#include "duop_string.h"

static uint64_t step(uint64_t h, char c) { return (h ^ (uint8_t)c) * 0x100000001B3ull; }
static uint64_t spread(uint64_t h) { return h ^ h >> 32; }

static const char *name_of(const DirModel *m, const FileEntry *e) { return m->name_pool + e->name_off; }

static bool is(const char *name, const char *s, size_t n)
{
    size_t i = 0;
    while (i < n && name[i] == s[i]) i++;
    return i == n && !name[n];
}

void name_index_open(NameIndex *t, const DirModel *m)
{
    uint64_t n = 16;
    while (n < m->raw_count * 2) n *= 2;
    uint32_t *slot = mem_alloc(n * sizeof *slot);
    *t = (NameIndex){.m = m, .slot = slot, .mask = n - 1};
    if (!slot) return;
    mem_zero(slot, n * sizeof *slot);
    for (uint64_t i = 0; i < m->raw_count; i++) {
        uint64_t h = NAME_HASH;
        for (const char *s = name_of(m, &m->entries[i]); *s; s++) h = step(h, *s);
        uint64_t at = spread(h) & t->mask;
        while (slot[at]) at = (at + 1) & t->mask;
        slot[at] = (uint32_t)i + 1;
    }
}

void name_index_close(NameIndex *t)
{
    mem_free(t->slot);
    t->slot = nullptr;
}

/* the first entry named s[0 .. n), whose hash is h */
static FileEntry *find(const NameIndex *t, const char *s, size_t n, uint64_t h)
{
    const DirModel *m = t->m;
    for (uint64_t i = 0; !t->slot && i < m->raw_count; i++)
        if (is(name_of(m, &m->entries[i]), s, n)) return &m->entries[i];
    if (!t->slot) return nullptr;
    for (uint64_t at = spread(h) & t->mask; t->slot[at]; at = (at + 1) & t->mask) {
        FileEntry *e = &m->entries[t->slot[at] - 1];
        if (is(name_of(m, e), s, n)) return e;
    }
    return nullptr;
}

const FileEntry *name_index_find(const NameIndex *t, const char *name)
{
    uint64_t h = NAME_HASH;
    size_t n = 0;
    for (; name[n]; n++) h = step(h, name[n]);
    return find(t, name, n, h);
}

/* name lies in a marked folder that the pane shows: what the filter hides is not worked on */
static bool in_marked(const NameIndex *t, const char *name)
{
    uint64_t h = NAME_HASH;
    for (size_t n = 0; name[n]; n++) {
        const FileEntry *e = n && name[n] == '/' ? find(t, name, n, h) : nullptr;
        if (e && (e->flags & (FE_SELECTED | FE_SHOWN)) == (FE_SELECTED | FE_SHOWN)) return true;
        h = step(h, name[n]);
    }
    return false;
}

void dm_unmark_nested(DirModel *m)
{
    if (!dm_is_list(m)) return;
    NameIndex t;
    name_index_open(&t, m);
    for (uint64_t i = 0; i < m->count; i++) m->entries[m->order[i]].flags |= FE_SHOWN;
    for (uint64_t i = 0; i < m->raw_count; i++) {
        FileEntry *e = &m->entries[i];
        if (e->flags & FE_SELECTED && in_marked(&t, name_of(m, e))) e->flags |= FE_NESTED;
    }
    for (uint64_t i = 0; i < m->raw_count; i++) {
        uint32_t f = m->entries[i].flags;
        m->entries[i].flags = f & ~(uint32_t)(FE_SHOWN | FE_NESTED | (f & FE_NESTED ? FE_SELECTED : 0));
    }
    name_index_close(&t);
}
