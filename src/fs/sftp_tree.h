/* src/fs/sftp_tree.h - inside of the built-in sftp:// jobs: sftp_side.c, sftp_tree.c, sftp_file.c, sftp_task.c. Freestanding C23. */
#pragma once
#include "duop_sftp.h"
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
void sftp_drop(SftpTree *t);                                                           /* t->tmp goes, the reason of the failure stays */
SftpWhy sftp_save_file(SftpTree *t, const char *original);                             /* sftp_save.c: src over dst; original: what dst has to be, NULL: whatever */
SftpWhy sftp_copy_link(SftpTree *t, bool fresh);
SftpWhy sftp_copy_tree(SftpTree *t, SftpAttrs a);                                      /* sftp_tree.c: src to dst */
SftpWhy sftp_scan_tree(SftpTree *t, SftpAttrs a);                                      /* adds src to the totals */
SftpWhy sftp_delete_tree(SftpTree *t, SftpAttrs a);                                    /* src */
