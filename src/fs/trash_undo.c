/* src/fs/trash_undo.c - move to the XDG trash and the 16-deep undo stack (freestanding C23; replaces trash_undo.s and
 * trash_undo_ops.s). A trashed item is written as Trash/files/<name>[.N] + Trash/info/<name>[.N].trashinfo; renames never
 * replace an existing item (fs_rename_noreplace), and across filesystems the item is copied onto a free name and the
 * original removed - by trash_move_file right away, or (trash_begin + trash_copy_move) in the background worker. Undo moves the item
 * back the same way and drops the .trashinfo of a restored trash entry. */
#include "duop_fs.h"
#include "duop_task.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"

typedef struct {
    int32_t kind, fd;                                       /* fd: of UNDO_GROUP */
    uint32_t op, count;
    uint64_t dev, ino, born;                                /* which entry cur was; ino 0: not known */
    char orig[PATH_MAX], cur[PATH_MAX], info[PATH_MAX];
} UndoSlot;

static UndoSlot g_undo_slots[UNDO_MAX];
static int32_t g_undo_top;

typedef struct { int rc; int src_left; } CopyMove;    /* src_left: dst is complete but removing the source failed */

/* cross-filesystem move onto a name that must still be free; a failed copy drops the partial copy and leaves the original
 * untouched (special files such as FIFOs are refused by the copy engine) */
static CopyMove tmf_copy_move(const char *src, const char *dst)
{
    FileStat st;
    if (os_statat(AT_FDCWD, dst, &st, 0) >= 0) return (CopyMove){-EEXIST, 0};
    int r = (int)copied_begin(src, dst);
    if (r < 0) return (CopyMove){r, 0};
    TaskShared *progress = g_fs_progress;
    g_copy_keep_owner = 1;
    r = fs_copy_recursive(src, dst);
    g_copy_keep_owner = 0;
    if (r < 0) {
        copied_end();
        g_fs_progress = nullptr;                            /* also after a cancel: half a copy would be in the way of the next try */
        (void)fs_delete_recursive(dst);
        g_fs_progress = progress;
        return (CopyMove){r, 0};
    }
    g_fs_progress = nullptr;                                /* the copy is there: a cancel must not leave half of the original */
    r = copied_remove(src);                                 /* not what came or changed meanwhile */
    g_fs_progress = progress;
    copied_end();
    return (CopyMove){r, 1};
}

/* The cheap half of a move to the trash: a free trash name, its .trashinfo, and the rename when the trash is on the same filesystem.
 * 0 when the item is in the trash; -EXDEV when it must be copied (the .trashinfo stays for the copy: trash_copy_move); another -errno
 * when nothing was done (the .trashinfo is removed again). */
int trash_begin(const char *src_path, const char *const *envp, char *out_trash_path, char *out_info_path)
{
    char home[PATH_MAX];
    tu_get_data_home(envp, home, PATH_MAX);
    tu_mkdir_p_base(home);
    int r = tu_pick_unique(home, path_basename(src_path), out_trash_path, out_info_path);
    if (r < 0) return r;                                    /* no free trash name: nothing was touched */
    r = tu_write_info(out_info_path, src_path);
    if (r < 0) return r;
    intptr_t rn = fs_rename_noreplace(src_path, out_trash_path);   /* never replaces an item that is already in the trash */
    if (rn >= 0 || (int)rn == -EXDEV) return (int)rn;
    (void)os_unlinkat(AT_FDCWD, out_info_path, 0);
    return (int)rn;
}

/* The other filesystem: the item copied into the trash name, then the original removed. A failed copy leaves no partial copy; a
 * complete copy whose original could not be removed stays (the result is still the error). A special file is refused, as it always
 * was in the UI (the worker would otherwise read a FIFO as data). */
int trash_copy_move(const char *src_path, const char *trash_path)
{
    FileStat st;
    intptr_t s = os_statat(AT_FDCWD, src_path, &st, 0);
    if (s < 0) return (int)s;
    uint32_t t = st.mode & S_IFMT;
    if (t != S_IFREG && t != S_IFDIR && t != S_IFLNK) return -EOPNOTSUPP;
    g_copy_no_fifo = 1;                                     /* a FIFO inside a tree: refused (and never blocks), not read as data */
    int r = tmf_copy_move(src_path, trash_path).rc;
    g_copy_no_fifo = 0;
    return r;
}

/* one of several entries, in the worker: both halves, and a note for Ctrl+Z */
int trash_one(const char *src_path, const char *const *envp, char *out_trash_path)
{
    static char info[PATH_MAX];
    FileStat st;
    int r = trash_begin(src_path, envp, out_trash_path, info);
    const CopyNotes *notes = g_copy_notes;
    if (r == -EXDEV) {
        g_copy_notes = nullptr;                             /* the entry as a whole is noted below */
        r = trash_copy_move(src_path, out_trash_path);
        g_copy_notes = notes;
        if (r < 0 && os_statat(AT_FDCWD, out_trash_path, &st, 0) < 0) (void)os_unlinkat(AT_FDCWD, info, 0);      /* fault-checked: no trash copy left */
    }
    if (r >= 0 && notes) notes->trashed(src_path, out_trash_path);
    return r;
}

int trash_move_file(const char *src_path, const char *const *envp, char *out_trash_path, char *out_info_path)
{
    int r = trash_begin(src_path, envp, out_trash_path, out_info_path);
    if (r != -EXDEV) return r;
    CopyMove cm = tmf_copy_move(src_path, out_trash_path);  /* other filesystem: copy into the trash, then remove the original */
    if (cm.rc >= 0) return 0;
    if (cm.src_left) return cm.rc;                          /* trash copy is complete, original not removable: keep the info file */
    (void)os_unlinkat(AT_FDCWD, out_info_path, 0);
    return cm.rc;
}

static void remember(UndoSlot *s, const FileStat *st)
{
    s->dev = st->dev;
    s->ino = st->ino;
    s->born = sys_birth(AT_FDCWD, s->cur);
}

void undo_push(int kind, const char *orig_path, const char *cur_path, const char *info_path)
{
    uint32_t top = (uint32_t)g_undo_top;
    if (top >= UNDO_MAX) {                                  /* full: the oldest entry falls off */
        if (g_undo_slots[0].kind == UNDO_GROUP) (void)os_close(g_undo_slots[0].fd);
        __builtin_memmove(&g_undo_slots[0], &g_undo_slots[1], (UNDO_MAX - 1) * sizeof(UndoSlot));
        top = UNDO_MAX - 1;
    }
    UndoSlot *s = &g_undo_slots[top];
    g_undo_top = (int32_t)top + 1;
    s->kind = kind;
    str_copy(s->orig, orig_path, PATH_MAX);
    str_copy(s->cur, cur_path, PATH_MAX);
    s->info[0] = 0;
    if (info_path) str_copy(s->info, info_path, PATH_MAX);
    FileStat st;
    s->ino = 0;
    if ((kind == UNDO_RENAME || kind == UNDO_MKDIR || kind == UNDO_NEWFILE) && os_statat(AT_FDCWD, s->cur, &st, 0) >= 0) remember(s, &st);
}

void undo_push_group(const UndoGroup *g)
{
    undo_push(UNDO_GROUP, g->name, "", nullptr);
    UndoSlot *s = &g_undo_slots[g_undo_top - 1];
    s->fd = g->fd;
    s->op = g->op;
    s->count = g->count;
}

UndoGroup undo_take_group(void)
{
    const UndoSlot *s = &g_undo_slots[--g_undo_top];
    UndoGroup g = {.fd = s->fd, .op = s->op, .count = s->count};
    (void)str_copy(g.name, s->orig, sizeof g.name);
    return g;
}

/* st, found at cur, is the entry that was put on the stack: a deleted one can leave its inode to a new one, but not the time of creation */
static bool same_entry(const UndoSlot *s, const FileStat *st)
{
    return st->dev == s->dev && st->ino == s->ino && sys_birth(AT_FDCWD, s->cur) == s->born;
}

/* a new folder or file goes while it is the same one and nothing is in it */
static int unmake(const UndoSlot *s)
{
    FileStat st;
    int r = os_statat(AT_FDCWD, s->cur, &st, 0);
    if (r < 0) return r;
    if (!same_entry(s, &st)) return -ENOENT;
    if (s->kind == UNDO_NEWFILE && ((st.mode & S_IFMT) != S_IFREG || st.size)) return -ENOTEMPTY;
    r = (int)os_unlinkat(AT_FDCWD, s->cur, s->kind == UNDO_MKDIR ? AT_REMOVEDIR : 0);
    return r < 0 ? r : 1;
}

/* Another file has the new name now. It can be somebody else's, or the user's own: editors save into a new file. So this is said once, and the next try
 * takes that file for the right one. */
static bool replaced(UndoSlot *s)
{
    FileStat st;
    if (s->kind != UNDO_RENAME || !s->ino || os_statat(AT_FDCWD, s->cur, &st, 0) < 0 || same_entry(s, &st)) return false;
    remember(s, &st);
    return true;
}

int undo_pop_and_apply(void)
{
    if (g_undo_top <= 0) return 0;
    UndoSlot *s = &g_undo_slots[g_undo_top - 1];
    if (s->kind == UNDO_GROUP) return UNDO_GROUP;
    if (s->kind == UNDO_MKDIR || s->kind == UNDO_NEWFILE) {
        g_undo_top--;
        return unmake(s);
    }
    if (replaced(s)) return UNDO_REPLACED;
    intptr_t r = fs_rename_noreplace(s->cur, s->orig);      /* never replaces a file that appeared at the original place meanwhile */
    if (r < 0) {
        if ((int)r == -EEXIST) return -EEXIST;              /* something is in the way: keep the entry so Ctrl+Z can be retried */
        int err = (int)r;
        if (err == -EXDEV) {
            CopyMove cm = tmf_copy_move(s->cur, s->orig);   /* other filesystem: copy back onto a free name, then remove the trash copy */
            err = cm.rc;
            if (err == -EEXIST) return -EEXIST;
        }
        if (err < 0) {
            g_undo_top--;                                   /* unrecoverable failure: the entry is dropped */
            return err;
        }
    }
    g_undo_top--;
    if (s->kind == UNDO_TRASH && s->info[0]) (void)os_unlinkat(AT_FDCWD, s->info, 0);
    return 1;
}
