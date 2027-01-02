/* include/duop_fs.h - C view of the filesystem layer (the .c files under src/fs): the compact directory entry and the DirModel class.
 * Layouts mirror include/types.inc and classes.inc exactly; tests/test_abi_layouts.py compares every offset. */
#pragma once
#include "duop_config.h"
#include "duop_oop.h"

#define FILTER_MAX 64
#define DIRENTS_BUF_SIZE 1048576   /* 1 MiB getdents64 read buffer for DirModel streaming */
#define HUGE_DIR_THRESHOLD 50000   /* switch to ls -f unsorted mode above this threshold */

#define FE_IS_DIR 1
#define FE_IS_LINK 2
#define FE_IS_EXEC 4
#define FE_IS_HIDDEN 8
#define FE_SELECTED 16
#define FE_IS_PARENT 32
#define FE_LINK_DIR 64
#define FE_STAT_READY 128
#define FE_DT_UNKNOWN 256
#define FE_SHOWN 1024                                         /* and this one: it passes the filter */
#define FE_NESTED 512                                         /* only inside dm_unmark_nested */

/* 32 bytes: compact metadata; the name lives in DirModel.name_pool at name_off */
typedef struct FileEntry {
    int64_t size;
    int64_t mtime;
    uint32_t mode, flags, name_off;
    uint16_t name_len;
    uint8_t disp_width;            /* terminal columns of the name (clamped 0..255) */
    uint8_t ext_offset;            /* offset of '.' after index 0, or 0 */
} FileEntry;
_Static_assert(sizeof(FileEntry) == 32, "FileEntry is shared with assembly");

/* the assembler packs fields at 4 bytes: du_total .. path sit at offsets that are not multiples of 8 */
#pragma pack(push, 4)
typedef struct DirModel {
    Object base;
    FileEntry *entries;            /* compact array (raw_cap entries) */
    uint32_t *order;               /* visible / sorted indices into entries[] */
    char *name_pool;               /* contiguous NUL-terminated UTF-8 file names */
    uint64_t count;                /* visible (filtered) entries, i.e. elements of order[] */
    uint64_t raw_count;            /* loaded entries, i.e. elements of entries[] */
    uint64_t raw_cap, name_used, name_cap, total_bytes;
    char *load_buf;
    uint64_t load_pos, load_bytes;
    int32_t load_dirfd, is_loading, load_aborted, huge_mode, is_unsorted, stats_complete;
    int32_t dir_count, file_count, sort_mode, sort_desc, show_hidden, has_dotdot;
    uint64_t dir_dev, dir_ino;     /* identity + mtime of the listed directory at load (validates dir-cache snapshots) */
    int64_t dir_mtime;
    int32_t dir_mtime_ns, du_back;     /* du_back: the order before Disk Usage (sort_mode * 2 + sort_desc) */
    uint64_t flt_raw;              /* raw_count when order[] was last filtered */
    int32_t flt_lc_len, flt_valid, flt_hidden, virtual_mode, du_mode;
    uint64_t du_total;
    void *arc_ctx, *git_ctx;
    char path[PATH_MAX];
    char filter[FILTER_MAX];
    char flt_lc[FILTER_MAX];       /* ASCII-lowercased filter (SIMD needle) */
    char flt_applied[FILTER_MAX];  /* filter that produced the current order[] */
} DirModel;
#pragma pack(pop)
/* the assembler's class size has no tail padding: this is what Object_alloc is given (sizeof would add 4 unused bytes) */
#define DIRMODEL_SIZE (offsetof(DirModel, flt_applied) + FILTER_MAX)

/* ---- a listing by name (name_index.c) ---- */
#define NAME_HASH 0xCBF29CE484222325ull
typedef struct NameIndex {
    const DirModel *m;
    uint32_t *slot;                                            /* entry + 1, 0 free; NULL without memory: every look goes through all */
    uint64_t mask;
} NameIndex;
void name_index_open(NameIndex *t, const DirModel *m);
const FileEntry *name_index_find(const NameIndex *t, const char *name);   /* the first raw entry of that name, or NULL */
void name_index_close(NameIndex *t);
void dm_unmark_nested(DirModel *m);                            /* search results, the stack: what lies in a marked folder on show goes with it and loses its own mark */

int dir_diff_mark(DirModel *active, DirModel *other);   /* marks entries missing in / differing from `other`; their count */

/* ---- recursive search into a virtual panel (dir_search*.c) ---- */
int dir_search_run(DirModel *m, const char *root_path, const char *mask, const char *grep);   /* hits, or -errno when root cannot be opened */
int ds_match_mask(const char *name, const char *mask, int has_glob);   /* empty mask matches; has_glob: '*' '?' pattern, else case-insensitive substring */
int ds_glob_ci(const char *str, const char *pat);
int ds_grep_file(int dirfd, const char *name, const char *pat, size_t pat_len, char *buf);   /* 1 when pat occurs in the file, in any case */
#define SEARCH_MAX_HITS 50000
extern int (*g_search_poll)(int hits);                         /* asked about every 100 ms of a search: 1 stops it. NULL: nobody is there */
extern enum SearchEnd { SEARCH_WHOLE, SEARCH_FULL, SEARCH_PARTLY, SEARCH_STOPPED } g_search_end;      /* of the last one: all seen; SEARCH_MAX_HITS; a folder could not be read or lies too deep; the user */
bool ds_poll(int hits);                                        /* true: stop */
int ds_ensure_model_cap(DirModel *m, size_t add_name_bytes);    /* room for one more entry and add_name_bytes of names: 0 / -1 */
int ds_append_entry(DirModel *m, const char *rel_name, const FileStat *st);   /* 0, or -1 when the model cannot grow */
int ds_append_child(DirModel *m, const char *name, const FileStat *st);       /* the same for a name of the folder on show: one with a dot is hidden */
int ds_append_parent(DirModel *m);                              /* ".." as the newest entry (FE_IS_PARENT); 0 or < 0 */
void ds_join_rel(char *dst, const char *prefix, const char *name);    /* the caller has made sure that it fits PATH_MAX */

/* ---- fuzzy finder backend (dir_fuzzy*.c, fs_write.c) ---- */
typedef struct FuzzyItem {
    const char *path;              /* NUL-terminated, relative to the collected root; lives in the caller's pool */
    int32_t is_dir, pad;
} FuzzyItem;
int fuzzy_score(const char *query, const char *cand, uint64_t *out_mask);   /* <0 no match, else score >= 1 (0: empty query); out_mask = matched candidate positions < 64 */
/* the collector of the finder: fuzzy_walk_step reads for about ms (at least one piece of a folder) and says whether there is more */
typedef struct FuzzyWalk {
    const char *root;              /* the caller's, like pool and items: they stay until fuzzy_walk_free */
    char *pool;
    FuzzyItem *items;
    uint32_t used, cap;            /* bytes of the pool */
    int32_t count, max;            /* items */
    int32_t cur;                   /* the next item to look at for a folder; -1: the root itself */
    int fd;                        /* the open folder, -1: none */
    const char *pfx;               /* its name from the root */
    size_t pos, got;               /* in dents */
    bool busy, cut;                /* there is more to read; it ended because there was no room for more */
    char dents[32768];
    char abs[PATH_MAX], rel[PATH_MAX];
} FuzzyWalk;
FuzzyWalk *fuzzy_walk_new(const char *root, char *pool, int pool_cap, FuzzyItem *items, int max_items);      /* nullptr: no memory; reads nothing yet */
bool fuzzy_walk_step(FuzzyWalk *w, int ms);
void fuzzy_walk_free(FuzzyWalk *w);
int fs_write_file(const char *path, const void *buf, uint64_t len);        /* atomic write (tmp + fsync + rename) keeping the mode of a regular target: 0 / -1 */

/* ---- loading and streaming (dir_model_load.c, dir_model_stream.c) ---- */
int ensure_capacity(DirModel *m, size_t need_name_bytes);      /* room for one entry + the name bytes: 0 or -ENOMEM */
void finish_load_internal(DirModel *m, int canceled);          /* stream closed; sorted unless canceled / huge */
int DirModel_reload(DirModel *m);                              /* reset, open, "..", first batch: 0 or -errno */
intptr_t DirModel_step_load(DirModel *m, size_t max_entries);  /* 1 more may follow, 0 done, -errno (the listing is then aborted) */
void DirModel_cancel_load(DirModel *m);                        /* Esc: the rows so far stay */

/* ---- the DirModel class (dir_model.c) ---- */
extern const ObjectVtbl DirModel_vtbl;
extern uint64_t g_huge_threshold;                              /* DUOP_HUGE_THRESHOLD (default HUGE_DIR_THRESHOLD) */
extern uint64_t g_stream_batch;                                /* DUOP_STREAM_BATCH: entries per load step */
void DirModel_init_env(char **envp);
DirModel *DirModel_new(const char *initial_path);              /* NULL path: the cwd; loaded; NULL on OOM */
void DirModel_dtor(DirModel *m);
int alloc_initial_arrays(DirModel *m);                         /* 0 or -ENOMEM (all three arrays released) */
void DirModel_invalidate_stats(DirModel *m);                   /* stats dropped, selections kept */
void reset_entry_stats(DirModel *m);                           /* stats and selections dropped */
void close_stream_resources(DirModel *m);                      /* streaming fd and buffer released */
const char *DirModel_entry_name(const DirModel *m, const FileEntry *e);   /* NULL for NULL arguments */

/* ---- live filter and lexical chdir (dir_model_filter.c) ---- */
void prepare_filter(DirModel *m);                              /* filter -> flt_lc / flt_lc_len (ASCII lower case) */
int entry_passes_filter(const DirModel *m, uintptr_t unused, uint32_t flags, const char *name);   /* asm ABI: flags in edx, name in rcx */
void DirModel_apply_filter(DirModel *m);                       /* order[] and the counts for the current filter (narrowing in place) */
intptr_t DirModel_chdir(DirModel *m, const char *target);      /* 0 or -errno; the listing comes from the dir cache or a reload */

/* ---- lazy stat, selection and lookup (dir_model_stat.c, dir_model_select.c) ---- */
FileEntry *DirModel_get_entry(DirModel *m, intptr_t idx);      /* visible index -> entry through order[], or NULL */
void mark_link_dir(DirModel *m, FileEntry *e);                 /* symlink to a directory: counted as a dir once, FE_LINK_DIR */
void apply_stat_to_entry(DirModel *m, FileEntry *e, const FileStat *st, int dirfd);   /* dirfd -2: link targets left to the caller */
void DirModel_ensure_entry_stat(DirModel *m, FileEntry *e);
void DirModel_stat_range(DirModel *m, size_t view_start, size_t view_len);            /* the visible rows not stat'ed yet */
void DirModel_ensure_all_stats(DirModel *m);                   /* batched stat of every pending entry (sort by size / time) */
void DirModel_toggle_select(DirModel *m, intptr_t idx);
void DirModel_select_all_toggle(DirModel *m);                  /* select all visible, or clear when anything is selected */
size_t DirModel_count_selected(DirModel *m, int64_t *out_bytes);
intptr_t DirModel_find_by_name(DirModel *m, const char *name); /* view index or -1 */

/* ---- sorting of index slices (dir_sort.c, dir_sort_radix.c): dirs first, equal primary keys by name ascending ---- */
void DirModel_sort(DirModel *m);                               /* order[has_dotdot ..] -> [dirs][files], each sorted; is_unsorted = 0 */
int cmp_indices(uint32_t a, uint32_t b, const FileEntry *entries, const char *pool, uint32_t mode, uint32_t desc);
uint8_t sort_byte(const uint8_t *s, size_t i);                 /* byte i of a name as it is sorted: no case, Cyrillic in the order of the alphabet */
uint64_t extract_radix_key(uint32_t idx, const FileEntry *entries, uint32_t mode, uint32_t desc);
uint64_t make_prefix_key(uint32_t idx, const FileEntry *entries, const char *pool, uint32_t mode, uint32_t desc);
void insertion_sort_u32(uint32_t *arr, size_t len, const FileEntry *entries, const char *pool, uint32_t mode, uint32_t desc);
void heapsort_u32(uint32_t *arr, size_t len, const FileEntry *entries, const char *pool, uint32_t mode, uint32_t desc);
void introsort_u32(uint32_t *arr, size_t len, const FileEntry *entries, const char *pool, uint32_t mode, uint32_t desc);
void radix_sort_u32(uint32_t *arr, size_t len, const FileEntry *entries, const char *pool, uint32_t mode, uint32_t desc);

/* ---- trash (freedesktop.org Trash 1.0) and the 16-deep undo stack (trash_info.c, trash_dirs.c, trash_undo.c) ---- */
#define UNDO_MAX 16
#define UNDO_NONE 0
#define UNDO_RENAME 1
#define UNDO_MOVE 2
#define UNDO_TRASH 3
#define UNDO_MKDIR 4                    /* cur is a new folder: removed while it is empty */
#define UNDO_NEWFILE 5                  /* cur is a new file: removed while it is empty */
#define UNDO_GROUP 6                    /* a whole job (duop_undo.h): undo_pop_and_apply only says so, the worker does it */
#define UNDO_REPLACED 7                 /* only from undo_pop_and_apply: the renamed file was replaced since; the entry stays, the next try renames it */
typedef struct UndoGroup { int fd; uint32_t op, count; char name[256]; } UndoGroup;   /* the file of the job, TASK_OP_* of its title, how many entries, the first */
void undo_push_group(const UndoGroup *g);                               /* takes over the descriptor */
UndoGroup undo_take_group(void);                                        /* the group on top, which is no longer there */
int tu_write_info(const char *info_path, const char *orig_path);        /* atomic <name>.trashinfo with the escaped original path and UTC date; 0 or -errno */
void tu_get_data_home(const char *const *envp, char *dst, size_t cap);  /* $XDG_DATA_HOME, else $HOME/.local/share, else /tmp */
void tu_mkdir_p_base(const char *data_home);                            /* creates data_home, Trash, Trash/files and Trash/info (0700), errors ignored */
int tu_pick_unique(const char *data_home, const char *base, char *out_files, char *out_info);   /* free "<base>[.N]" name in Trash/files: 0, or -EEXIST */
int trash_one(const char *src_path, const char *const *envp, char *out_trash_path);   /* worker: begin and copy, noted in g_copy_notes: 0 or -errno */
int trash_move_file(const char *src_path, const char *const *envp, char *out_trash_path, char *out_info_path);   /* 0, or -errno */
int trash_begin(const char *src_path, const char *const *envp, char *out_trash_path, char *out_info_path);   /* 0 done, -EXDEV: copy needed */
int trash_copy_move(const char *src_path, const char *trash_path);    /* the copy half of a move to the trash on another filesystem */
void undo_push(int kind, const char *orig_path, const char *cur_path, const char *info_path);   /* info_path may be NULL */
int undo_pop_and_apply(void);                                           /* 1 undone, UNDO_GROUP, UNDO_REPLACED, 0 nothing to undo, -errno (-EEXIST keeps the entry) */

/* ---- file operations still in assembly (file_ops*.s) ---- */
/* ---- small file operations and the copy data path (file_ops.c) ---- */
const char *fs_errno_message(int neg_errno);                   /* localised text of a -errno result (-9999: same file) */
intptr_t fs_mkdir(const char *path);                           /* 0755: 0 or -errno */
intptr_t fs_touch(const char *path);                           /* a new empty file (O_EXCL): 0 or -errno */
intptr_t fs_rename(const char *old_path, const char *new_path);
intptr_t fs_rename_noreplace(const char *old_path, const char *new_path);   /* 0, or -errno (-EEXIST: target exists) */
int path_is_same_or_descendant(const char *src, const char *dst);          /* 1: dst is src or inside it */
intptr_t copy_data(int sfd, int dfd, int is_regular);         /* reflink / copy_file_range / read-write: 0, -errno, -ECANCELED */
void fs_progress_bytes(uint64_t n);                            /* progress hooks of the background worker (task.s) */
int fs_progress_cancelled(void);
void fs_progress_item(void);                                                /* one more item done in the running copy / delete */

/* ---- the recursive copy engine (file_ops_copy.c) ---- */
intptr_t fs_copy_recursive(const char *src_path, const char *dst_path);     /* file / symlink / tree: 0, or -errno (-9999: into itself) */
intptr_t fs_copy_file(const char *src_path, const char *dst_path);
intptr_t copy_reg_at(int sdir, const char *sname, int ddir, const char *dname);   /* one non-dir, non-link entry; partial targets removed */
intptr_t copy_dir_fd(int sfd, int dfd, int depth);             /* every entry of sfd into dfd (depth < MAX_DIR_DEPTH) */
intptr_t copy_subdir(int sdir, const char *name, int ddir, int depth);
intptr_t fs_delete_recursive(const char *path);               /* file / symlink (not followed) / tree: 0, or -errno */
intptr_t fs_move_recursive(const char *src_path, const char *dst_path);     /* rename, or copy + delete across file systems */
bool fs_lies_inside(const char *dst, const FileStat *sst);                  /* dst, or the folder it is to be made in, is in the folder sst */
intptr_t fs_move_merge(const char *src, const char *dst, intptr_t why);     /* two folders on one file system (move_merge.c); why: the answer when they are not */
/* what a copy has copied, for the move that removes it afterwards (move_copied.c) */
#define FS_ERR_SAME 9999                                       /* -9999: source and target are the same, or the target is inside the source */
#define FS_ERR_LEFT 9998                                       /* -9998: entries that came or changed during a move stay at the source */
typedef struct CopiedAt { uint64_t up, mark; } CopiedAt;
[[nodiscard]] intptr_t copied_begin(const char *src, const char *dst);   /* the copy of src to dst follows: 0, or -errno (-FS_ERR_SAME: it would lie in src) */
CopiedAt copied_enter(int dfd, const char *name);              /* name in dfd is about to be copied */
void copied_leave(CopiedAt c, bool copied);
intptr_t copied_remove(const char *src);                       /* 0 all is gone, -FS_ERR_LEFT, or -errno */
void copied_end(void);
/* told of what a copy or a move does (undo_log.c); NULL: nobody asks */
typedef struct CopyNotes {
    void (*file)(const FileStat *made, int sdir, const char *sname, int ddir, const char *dname);    /* a new file or link; made: as it was finished */
    void (*over)(void);                                        /* a file that was there got other contents or went */
    void (*enter)(bool made, int dfd, const char *dname);      /* the entries of a folder follow; made: by this copy */
    void (*leave)(bool made, const FileStat *sst, int sdir, const char *sname, int ddir, const char *dname);
    void (*renamed)(const char *orig, const char *cur);
    void (*moved)(uint32_t how);                               /* the end of a move by copying: UM_* (duop_undo.h) */
    void (*trashed)(const char *orig, const char *cur);
} CopyNotes;
extern const CopyNotes *g_copy_notes;
intptr_t fs_read_file_head(const char *path, void *buf, size_t max_bytes, size_t *out_read);   /* 0 or -errno of the open */

/* ---- what a copy keeps besides the bytes (copy_meta.c, copy_links.c) ---- */
extern int g_copy_meta_err;                                   /* errno of the first attribute lost since it was cleared, 0 = none */
extern int g_copy_keep_owner;                                 /* 1 while moving: the owner is kept where permitted */
extern int g_copy_new_owner;                                  /* 1: a copy made as root for a user: not the owner of the source (task_root_main.c) */
void copy_meta_owner(int dir, const char *tmp, const char *name);
void copy_meta_fd(int sfd, int dfd, const FileStat *st);      /* mode, mtime, attributes, ACLs of a file or directory (best effort) */
void copy_meta_end(void);                      /* gives its buffer back */
void copy_meta_link(int ddir, const char *dname, const FileStat *st);        /* mtime of a copied symlink */
void copy_links_reset(void);
void copy_links_add(const FileStat *st, int ddir, const char *dname);        /* the copy of a file with several names */
intptr_t copy_links_try(const FileStat *st, int ddir, const char *dname);    /* 0: linked to that copy; -ENOENT: there is none */

/* ---- navigation state: tab history, bookmarks, frecency (nav_state.c, nav_persist.c) ---- */
#define NAV_TAB_MAX 8                  /* tabs per pane */
#define NAV_HIST_MAX 32                /* remembered paths per tab */
#define NAV_BM_MAX 64
#define NAV_FRE_MAX 128

typedef struct NavTab {                /* 4448 bytes; the pane code reads cursor and hist_len directly */
    char path[PATH_MAX];
    int32_t cursor, scroll, sort_mode, sort_desc, show_hidden;
    int32_t hist_pos, hist_len;
    int32_t waits;                     /* the place the pane shows until the server of this tab has answered (file_pane_tabs.c); 0: for nothing */
    char *hist[NAV_HIST_MAX];          /* heap strings, hist_len valid */
    char filter[FILTER_MAX];
} NavTab;
#if UINTPTR_MAX == UINT64_MAX
_Static_assert(sizeof(NavTab) == 4448, "TAB_SIZE of the frozen assembly in tests/harness");
#endif

char *nav_strdup(const char *s);                               /* heap copy, NULL when out of memory */
int nav_ci_contains(const char *hay, const char *needle);      /* case-insensitive substring; an empty needle matches */
NavTab *nav_tabs_alloc(const char *init_path);                 /* NAV_TAB_MAX zeroed tabs; tab 0 starts at init_path */
void nav_tabs_free(NavTab *tabs, int tab_count);
void nav_hist_push(NavTab *tab, const char *path);             /* new place: cuts the forward history, repeats are ignored */
const char *nav_hist_back(NavTab *tab);                        /* previous path or NULL */
const char *nav_hist_fwd(NavTab *tab);
void nav_state_init(const char *const *envp);                  /* once: data directory + bookmarks + frecency */
void nav_state_cleanup(void);
int nav_bookmarks_count(void);
const char *nav_bookmarks_get(int idx);
int nav_bookmarks_add(const char *path);                       /* 1 added, 0 duplicate / full */
void nav_bookmarks_remove(int idx);
void nav_frecency_record(const char *path);
int nav_frecency_count(void);
const char *nav_frecency_get(int idx);
int nav_frecency_score(int idx);
int nav_frecency_match(const char *substr, int *out_indices, int max_out);

/* ---- git status guard (git_trust.c) ---- */
int git_repo_trusted(const char *dotgit);                      /* "<worktree>/.git": 1 when `git status` may run there (plain dir, vetted local config), else 0 */

/* ---- directory change notifications (dir_watch.c) ---- */
int dirwatch_init(void);                                       /* 0, or -errno (the feature stays off) */
int dirwatch_fd(void);                                         /* pollable watch fd or -1 */
void dirwatch_set(int slot, const char *path);                 /* slot 0 / 1 = left / right pane directory */
bool dirwatch_renew(int slot);                                 /* watches what is at the path of the slot now; false: nothing is there */
bool dirwatch_lost(int slot);                                  /* the directory has gone: renew from time to time */
void dirwatch_swap(void);                                      /* the two panes have changed places: no event is lost */
uint32_t dirwatch_poll(void);                                  /* 1/2 = slot 0 structural/content, 4/8 = slot 1 */
void dirwatch_cleanup(void);

/* ---- whole-file helpers of the file operations (file_ops_read.c) ---- */
intptr_t fs_read_file_alloc(const char *path, size_t max_bytes, void **out_buf, size_t *out_len);   /* regular file -> NUL-terminated heap buffer: 0, or -errno */
intptr_t copy_link_at(int sdir, const char *sname, int ddir, const char *dname);                    /* copy a symlink as a symlink: 0, or -errno */

/* ---- crash-safe "Overwrite" (file_ops_overwrite.c): write a sibling temp file, then rename it over the target ---- */
typedef struct FoOpenResult { intptr_t fd; uint64_t used; } FoOpenResult;     /* rax:rdx: the fd or -errno; used = 1 when a temp file stands in */
DUOP_NODISCARD FoOpenResult fo_open_overwrite(int dfd, const char *name, uint32_t dst_mode, uint32_t new_mode, char *out_tmp);
DUOP_NODISCARD intptr_t fo_overwrite_open(int dfd, const char *name, uint32_t mode, char *out_tmp);            /* exclusive temp file next to `name`: fd or -errno */
DUOP_NODISCARD intptr_t fo_overwrite_commit(int dfd, const char *tmp, const char *name);                      /* renames the finished temp file over `name`: 0 or -errno */
DUOP_NODISCARD intptr_t fo_overwrite_link(int dfd, const char *name, const char *target);                                  /* a symbolic link in place of `name`: 0 or -errno */

/* ---- LRU directory cache (dir_cache.c): listings of recently left directories, handed back in O(1) on return ---- */
#define DC_SLOTS 16                                            /* snapshots kept at most (config.inc) */
#define DC_BUDGET 33554432                                     /* 32 MiB of entries / order / name pools at most (config.inc) */
extern uint64_t g_dc_bytes;                                    /* footprint of the snapshots held now */
int dircache_store(DirModel *m);                               /* 1: m's arrays donated (m left empty), 0: m keeps them */
int dircache_fetch(DirModel *m, const FileStat *dir_st);       /* 1: snapshot installed, order[] reusable; 2: installed, re-filter/sort; 0: miss/stale */
void dircache_invalidate(const char *path);                    /* drops the snapshot of path */

/* ---- git branch + `git status --porcelain=v1 -z` of a pane (git_status.c) ---- */
extern int g_git_defer;                                        /* 1 until the first frame is drawn: git_refresh does nothing */
int git_refresh(DirModel *dm);                                 /* runs git status for dm->path (trusted repositories only); returns 0 */
int git_lookup(DirModel *dm, const char *name);                /* status character of a top-level name, or 0 */
const char *git_branch(DirModel *dm);                          /* branch name, or "" */
void git_free_ctx(DirModel *dm);
int git_spawn_status(const char *top, const char *sub, char *out_buf, int buf_cap);   /* bytes of output (NUL-terminated), or -1 */
void git_parse_branch(char *branch, const char **p_cur, const char *end);   /* "## <branch>..." record -> branch[64] */
