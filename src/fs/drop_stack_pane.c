/* src/fs/drop_stack_pane.c - the Drop Stack as the listing of a pane (freestanding C23).
 *
 * DirModel.path keeps the real folder (leaving the stack returns there, F7 and the shell use it); the entries are named by absolute paths,
 * which the lazy stat, a sort and entry_full_path understand. An entry whose file is gone has mode 0. */
#include "duop_pal.h"
#include "duop_stack.h"

int drop_stack_populate(DirModel *m)
{
    DirModel_cancel_load(m);
    close_stream_resources(m);
    m->count = m->raw_count = m->name_used = m->total_bytes = 0;
    m->dir_count = m->file_count = m->has_dotdot = 0;
    if (m->du_mode) {                                                  /* no sizes of folders here: the order from before them */
        m->sort_mode = m->du_back >> 1;
        m->sort_desc = m->du_back & 1;
    }
    m->flt_valid = m->is_loading = m->load_aborted = m->huge_mode = m->is_unsorted = m->du_mode = 0;
    m->stats_complete = 1;
    m->virtual_mode = DM_STACK;
    m->dir_ino = 0;                                                    /* no stamp: the dir cache never keeps this listing as the folder's */
    int r = ds_append_parent(m) < 0 ? -ENOMEM : 0;
    for (uint32_t i = 0; !r && i < drop_stack_count(); i++) {
        const char *path = drop_stack_get(i);
        FileStat st, to;
        if (os_statat(AT_FDCWD, path, &st, 0) < 0) st = (FileStat){};
        if (ds_append_entry(m, path, &st) < 0) {
            r = -ENOMEM;
            break;
        }
        FileEntry *e = &m->entries[m->raw_count - 1];
        if ((st.mode & S_IFMT) == S_IFLNK) {
            e->flags = (e->flags & ~(uint32_t)FE_IS_EXEC) | FE_IS_LINK;
            if (os_statat(AT_FDCWD, path, &to, 1) >= 0 && (to.mode & S_IFMT) == S_IFDIR) mark_link_dir(m, e);
        }
        if (e->disp_width < 255) e->disp_width++;                      /* drawn as "name  folder" (file_pane_rows.c) */
    }
    DirModel_apply_filter(m);                                          /* sorts too */
    return r;
}
