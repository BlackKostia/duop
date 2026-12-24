/* src/fs/vfs_tree.h - inside of the jobs that a provider package takes part in: vfs_call.c, vfs_file.c, vfs_task.c. Freestanding C23. */
#pragma once
#include "duop_pkg.h"
#include "sftp_tree.h"

enum { VFS_STATUS_EXISTS = 17 };           /* the exit status of a provider that found something under the new name */

/* ---- vfs_call.c: one call of a provider, waited for by the worker ---- */
typedef struct VfsNames { char *p; size_t len; bool less; } VfsNames;                  /* p: mem_free it; less: the provider said that something is missing */
typedef struct VfsEntry { char name[256]; uint64_t size; uint32_t mtime, mode; bool link; } VfsEntry;      /* name: as in the listing, a %XX is a byte */
bool vfs_uri(const char *text);                                                        /* an address of a provider package */
void vfs_begin(char **envp);
SftpWhy vfs_call(const char *cmd, const char *uri, const char *a, const char *b);      /* SFTP_REFUSED: see vfs_words */
const char *vfs_words(void);                                                           /* why it failed, or what it had to add: "" nothing */
SftpWhy vfs_read(const char *uri, const char *file);                                   /* into a file that is there; counts the bytes */
SftpWhy vfs_list(const char *uri, VfsNames *l);
bool vfs_next(const VfsNames *l, size_t *at, VfsEntry *e);                             /* the entries that can be one, name[0] 0: this one cannot */
bool vfs_find(const VfsNames *l, const char *name, VfsEntry *e);
SftpWhy vfs_stat(const char *uri, VfsEntry *e);                                        /* by the listing of the folder above; -ENOENT */
bool vfs_decode(const char *name, char *out, size_t cap);                              /* a name for this computer; false: it can be none */

/* ---- one item with everything below it ---- */
typedef struct VfsTree {
    bool from, to;                         /* src, dst are addresses; else paths of this computer */
    bool move, verify;
    uint32_t can;                          /* VFS_CAN_* of dst */
    uint32_t left, kept;
    char src[PATH_MAX], dst[PATH_MAX], last[PATH_MAX], tmp[PATH_MAX];
} VfsTree;
SftpWhy vfs_copy_file(VfsTree *t, const VfsEntry *e, const VfsNames *there);           /* vfs_file.c; there: what the folder of dst has, NULL: nothing, or it is here */
SftpWhy vfs_save_file(const char *uri, const char *edited, const char *original);      /* as sftp_save_file */
SftpWhy vfs_task(const TaskJob *job, uint32_t op, TaskShared *shm);                    /* vfs_task.c */
