/* src/fs/dir_diff.c - Dir Diff helper (freestanding C23; replaces dir_diff.s): marks entries of the active DirModel
 * that are missing in, or differ in size from, the opposite DirModel (".." is ignored, directories only need to exist). */
#include "duop_fs.h"

/* A folder may still be loading, and only the rows that were on screen have their sizes: both are brought to their end first */
static void complete(DirModel *m)
{
    while (m->is_loading && DirModel_step_load(m, 4096) > 0) {}
    DirModel_ensure_all_stats(m);
}

int dir_diff_mark(DirModel *active, DirModel *other)
{
    int diffs = 0;
    if (!active || !other) return 0;
    complete(active);
    complete(other);
    NameIndex names;
    name_index_open(&names, other);
    for (uint64_t i = 0; i < active->raw_count; i++) active->entries[i].flags &= ~(uint32_t)FE_SELECTED;
    for (uint64_t i = 0; i < active->count; i++) {                                   /* what the pane does not show is not marked */
        FileEntry *e = &active->entries[active->order[i]];
        const char *name = active->name_pool + e->name_off;
        if (name[0] == '.' && name[1] == '.' && !name[2]) continue;                  /* skip ".." */
        const FileEntry *o = name_index_find(&names, name);
        uint32_t dir = e->flags & FE_IS_DIR;
        if (o && dir == (o->flags & FE_IS_DIR) && (dir || e->size == o->size)) continue;     /* both directories: equal */
        e->flags |= FE_SELECTED;
        diffs++;
    }
    name_index_close(&names);
    return diffs;
}
