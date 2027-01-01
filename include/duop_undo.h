/* include/duop_undo.h - what a job did, so that Ctrl+Z can take it back (src/fs/undo_log.c, undo_run.c, src/app/app_undo.c).
 *
 * The UI opens an unnamed temporary file before it starts a copy or a move; the worker writes a record of every entry that is new at the target.
 * When the job has ended, however it ended, the file becomes one entry of the undo stack. Undoing runs in the worker too, from the last record to the
 * first, and cuts each record off the file once it is done: what is left when it is canceled can be undone later.
 *
 * Nothing is deleted: a copy goes to the trash, and only while it is what the copy left (device, inode, sizes and times of the whole tree).
 * What was moved comes back only while it is the same entry (device, inode, time of creation), whatever was written into it since. */
#pragma once
#include "duop_task.h"

#define TASK_OP_UNDO 10                 /* TaskJob: count = the descriptor of the file, names = what the window shows */

/* records; the strings orig and cur (both NUL ended) come before the fixed part, so the file is read from its end */
#define UR_RENAMED 1                    /* orig is cur now; dev and ino of it */
#define UR_MADE 2                       /* cur is a copy of orig: dev and ino, sum of the tree; mode 1: for a move, its UR_MARK says what became of orig */
#define UR_DIR 3                        /* the folder orig, with rights mode, went into one that was there: made again before what comes back into it */
#define UR_MARK 4                       /* the end of an entry that was moved by copying: mode UM_* */
#define UR_OVER 5                       /* a file was overwritten: this cannot be undone */
#define UR_TRASHED 6                    /* orig lies in the trash as cur: like UR_RENAMED, and its .trashinfo goes once it is back */
#define UM_KEPT 1                       /* orig is whole */
#define UM_MOVED 2                      /* orig is gone */

typedef struct UndoRec {
    uint64_t dev, ino, sum;
    uint64_t born;                      /* when cur was created (sys_birth): ext4 gives the inode of a deleted file to the next new one */
    uint32_t kind, mode;
    uint32_t orig_n, cur_n;             /* bytes with the NUL */
    uint32_t magic, pad;
} UndoRec;
_Static_assert(sizeof(UndoRec) == 56, "UndoRec has no padding");

intptr_t undo_log_open(void);                                  /* the empty unnamed file: its descriptor or -errno */
void undo_log_use(int fd, bool move);                          /* the copy engine reports into it from now on; -1: nowhere */
void undo_log_renamed(const char *orig, const char *cur);      /* one entry got a new name or place */
bool undo_log_put(int fd, const UndoRec *rec, const char *orig, const char *cur);   /* at the end of the file */
int64_t undo_log_last(int fd, int64_t end, UndoRec *rec, char *orig, char *cur);     /* the record that ends there: where it begins; 0 at the beginning, -EBADMSG */
uint64_t undo_mark_of(const FileStat *st, const char *name);   /* what is added to the sum of a tree for one entry */

/* worker: 0, or -errno when nothing was undone (-ESTALE: changed or gone since); shm->skipped counts what stays as it is */
intptr_t undo_task_run(const TaskJob *job, TaskShared *shm);
