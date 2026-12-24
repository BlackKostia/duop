/* src/fs/sftp_tree.h - inside of the built-in sftp:// jobs: sftp_side.c, sftp_tree.c, sftp_file.c, sftp_task.c. Freestanding C23. */
#pragma once
#include "duop_sftp.h"
#include "duop_sync.h"
#include "duop_task.h"

#define FS_ERR_SAME 9999                   /* fs_errno_message: the target is the source */
#define SIDE_LIST_MAX (256u << 20)         /* bytes of one folder's names */

/* ---- sftp_side.c: one step, on the server of c or (c NULL) on this computer ---- */
typedef struct SideNames { char *p; size_t len, cap; uint32_t odd; } SideNames;        /* p: mem_free it; odd: entries that can have no such name */
SftpWhy side_stat(SftpConn *c, const char *path, bool follow, SftpAttrs *a);
bool side_absent(SftpWhy why);
SftpWhy side_mkdir(SftpConn *c, const char *path, uint32_t mode);
SftpWhy side_remove(SftpConn *c, const char *path, bool dir);
SftpWhy side_commit(SftpConn *c, const char *tmp, const char *to, bool replace);       /* gives tmp its name; without replace never over something (-EEXIST) */
SftpWhy side_dress(SftpConn *c, const char *path, SftpAttrs a);                        /* rights and time */
SftpWhy side_readlink(SftpConn *c, const char *path, char *out, size_t cap);
SftpWhy side_symlink(SftpConn *c, const char *target, const char *path);
SftpWhy side_list(SftpConn *c, const char *path, SideNames *l);
const char *side_next(const SideNames *l, size_t *at, SftpAttrs *a);                   /* a.mode 0: nobody has looked yet */

size_t side_down(char *path, const char *name);                                         /* path/name in place: the length to cut it back to, 0 when too long */

/* ---- what a job works on: one item with everything below it ---- */
typedef struct SftpTree {
    SftpConn *from, *to;
    bool move, verify;
    uint32_t left;                         /* entries that stay where they are: no file, folder or link, or an odd name */
    uint32_t kept;                         /* those the user chose to skip */
    char src[PATH_MAX], dst[PATH_MAX];     /* grow and shrink on the way through the folders */
    char tmp[PATH_MAX], last[PATH_MAX];    /* the unfinished file or link; the name it gets */
} SftpTree;
SftpWhy sftp_copy_file(SftpTree *t, SftpAttrs a, bool fresh);                          /* sftp_file.c; fresh: the folder is new, nothing can be in the way */
SftpWhy sftp_send(SftpTree *t, SftpAttrs *a);                                          /* t->src into a new t->tmp next to t->last */
typedef struct SftpMark { uint64_t size, mtime, nsec, ino; } SftpMark;                 /* what the source is; 0: not known */
uint64_t sftp_part_take(SftpTree *t, const SftpMark *source, int fd);                  /* sftp_part.c: t->tmp is an unfinished copy of it that is good up to here, or 0. fd: the source, or -1 when it is on the server */
bool sftp_part_keep(SftpTree *t, const SftpMark *source, uint64_t done);               /* t->tmp stays for the next time */
void sftp_drop(SftpTree *t);                                                           /* t->tmp goes, the reason of the failure stays */
SftpWhy sftp_save_file(SftpTree *t, const char *original);                             /* sftp_save.c: src over dst; original: what dst has to be, NULL: whatever */
SftpWhy sftp_copy_link(SftpTree *t, bool fresh);
SftpWhy sftp_copy_tree(SftpTree *t, SftpAttrs a);                                      /* sftp_tree.c: src to dst */
SftpWhy sftp_scan_tree(SftpTree *t, SftpAttrs a);                                      /* adds src to the totals */
SftpWhy sftp_delete_tree(SftpTree *t, SftpAttrs a);                                    /* src */
SftpWhy sftp_open_local(const char *path, int *fd, FileStat *st);                      /* a file of this computer for reading */
SftpWhy sftp_rest_here(SftpTree *t, SftpAttrs a, int *fd);                             /* the file src of a server in a nameless one here */

/* ---- sync_compare.c, sync_run.c: t has both sides, src and dst are the two folders ---- */
SftpWhy sync_root(SftpConn *c, char *path);                                            /* path without links */
SftpWhy sync_compare(const TaskJob *job, SftpTree *t);
SftpWhy sync_run(const TaskJob *job, SftpTree *t, SftpReport *rep);
SftpWhy sync_measure(SftpConn *c, const char *path, SftpAttrs a, SyncSide *out);       /* everything in the folder: its files and size */
bool sync_fatal(SftpWhy why);                                                          /* the next entry would fail as well */
bool sync_unfinished(const char *name);                                                /* one of our own temporary names */
