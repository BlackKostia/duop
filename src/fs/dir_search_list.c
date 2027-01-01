/* src/fs/dir_search_list.c - the list of a search after something changed (freestanding C23).
 *
 * A pane that shows search hits keeps them: every hit is looked at again. One whose file is gone keeps its record with mode 0, which the filter never
 * shows, so it is back in the list when Ctrl+Z brings the file back. A renamed hit gets a second record with its new name. */
#include "duop_arcvfs.h"
#include "duop_pal.h"
#include "duop_stack.h"

void dir_search_refresh(DirModel *m)
{
    static char full[PATH_MAX];
    DirModel_cancel_load(m);
    m->total_bytes = 0;
    for (uint64_t i = (uint32_t)m->has_dotdot; i < m->raw_count; i++) {
        FileEntry *e = &m->entries[i];
        FileStat st = {}, to;
        if (path_join(full, m->path, m->name_pool + e->name_off, PATH_MAX) < 0 || os_statat(AT_FDCWD, full, &st, 0) < 0) st = (FileStat){};
        e->mode = st.mode;
        e->size = st.size;
        e->mtime = st.mtime;
        e->flags = FE_STAT_READY;
        uint32_t kind = st.mode & S_IFMT;
        if (kind == S_IFDIR) {
            e->flags |= FE_IS_DIR;
            continue;
        }
        m->total_bytes += (uint64_t)st.size;
        if (kind == S_IFLNK) {
            e->flags |= FE_IS_LINK;
            if (os_statat(AT_FDCWD, full, &to, 1) >= 0 && (to.mode & S_IFMT) == S_IFDIR) mark_link_dir(m, e);
        } else if (st.mode & 0111) {
            e->flags |= FE_IS_EXEC;
        }
    }
    m->flt_valid = 0;
    DirModel_apply_filter(m);                                          /* counts and sorts too */
}

const char *dir_search_rel(const DirModel *m, const char *path)
{
    size_t n = str_len(m->path);
    if (n == 1) n = 0;                                                 /* the root */
    return str_starts_with(path, m->path) && path[n] == '/' ? path + n + 1 : nullptr;
}

static bool listed(const DirModel *m, const char *name)
{
    for (uint64_t i = 0; i < m->raw_count; i++)
        if (!str_cmp(m->name_pool + m->entries[i].name_off, name)) return true;
    return false;
}

void dir_search_renamed(DirModel *m, const char *from, const char *to)
{
    static char name[PATH_MAX];
    const char *was = dir_search_rel(m, from), *now = dir_search_rel(m, to);
    if (m->virtual_mode != DM_SEARCH || !was || !now) return;
    size_t n = str_len(was);
    const FileStat later = {.mode = S_IFREG};                          /* the next refresh looks */
    for (uint64_t i = (uint32_t)m->has_dotdot, all = m->raw_count; i < all; i++) {
        const char *old = m->name_pool + m->entries[i].name_off;
        if (!m->entries[i].mode || !str_starts_with(old, was) || (old[n] && old[n] != '/')) continue;
        size_t at = str_copy(name, now, sizeof name);
        if (at + str_len(old + n) >= sizeof name) continue;
        (void)str_copy(name + at, old + n, sizeof name - at);          /* the folder of a hit was renamed */
        if (!listed(m, name) && ds_append_entry(m, name, &later) < 0) return;
    }
}

/* the folder of this computer a pane belongs to: of an archive the one it lies in, of a server the one the pane was in before */
void dm_local_dir(const DirModel *m, char out[PATH_MAX])
{
    FileStat st;
    const char *at = m->path;
    bool nested;
    if (m->virtual_mode == 2) at = arc_vfs_file(m, &nested);
    else if (m->virtual_mode == 3 && m->arc_ctx) at = m->arc_ctx;
    (void)str_copy(out, at, PATH_MAX);
    while (out[0] == '/' && out[1] && (os_statat(AT_FDCWD, out, &st, 1) < 0 || (st.mode & S_IFMT) != S_IFDIR)) {
        char up[PATH_MAX];
        path_dirname(out, up, PATH_MAX);
        (void)str_copy(out, up, PATH_MAX);
    }
}
