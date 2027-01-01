/* include/duop_stack.h - the Drop Stack: files and folders collected from any folder, to copy, move, delete or pack together.
 * The list (src/fs/drop_stack.c) lives as long as the session; a pane shows it as DirModel.virtual_mode DM_STACK (drop_stack_pane.c): the
 * model keeps the path of its real folder and every entry is named by its absolute path. */
#pragma once
#include "duop_fs.h"
#include "duop_string.h"

#define DM_SEARCH 1                                            /* DirModel.virtual_mode: the pane lists search hits (dir_search.c) */
#define DM_STACK 4                                             /* DirModel.virtual_mode: the pane lists the Drop Stack */
#define DROP_STACK_MAX 1024

int drop_stack_add(const char *path);                          /* 1 added, 0 already there, -ENOSPC full, -ENOMEM, -EINVAL not an absolute path */
bool drop_stack_remove(const char *path);
bool drop_stack_has(const char *path);
uint32_t drop_stack_count(void);
const char *drop_stack_get(uint32_t i);                        /* in the order they were added, NULL past the end */
void drop_stack_clear(void);
void drop_stack_rename(const char *from, const char *to);      /* the entry follows its file (nothing when it is not in the stack) */
void drop_stack_leaving(const char *path);                     /* a move or a delete of this entry starts: once its file is gone the entry goes too */
void drop_stack_settle(void);                                  /* drops the leaving entries whose files are gone */

/* dir_search_list.c: the hits of a search after something changed */
void dir_search_refresh(DirModel *m);                          /* every hit is looked at again: one whose file is gone is not shown until it is back */
void dir_search_renamed(DirModel *m, const char *from, const char *to);      /* a hit, or what lies below it, has another name now (refresh follows) */
const char *dir_search_rel(const DirModel *m, const char *path);             /* path as the list names it, NULL outside of the folder searched */
void dm_local_dir(const DirModel *m, char out[PATH_MAX]);      /* the real folder behind a pane, whatever it lists */

int drop_stack_populate(DirModel *m);                          /* m lists the stack, entries whose files are gone with mode 0: 0 or -ENOMEM (what fits is listed) */

/* a listing of entries from several folders over the real folder m->path: any load of a folder ends it */
static inline bool dm_is_list(const DirModel *m) { return m->virtual_mode == DM_SEARCH || m->virtual_mode == DM_STACK; }

/* the full path of an entry into out (PATH_MAX): its length, or -ENAMETOOLONG */
static inline int64_t entry_full_path(char *out, const DirModel *m, const FileEntry *e)
{
    const char *name = DirModel_entry_name(m, e);
    return path_join(out, m->virtual_mode == DM_STACK && name[0] == '/' ? "/" : m->path, name, PATH_MAX);
}
