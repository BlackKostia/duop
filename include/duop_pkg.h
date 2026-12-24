/* include/duop_pkg.h - C view of the package-manager part of the filesystem layer (src/fs/pkg_*.c). */
#pragma once
#include "duop_fs.h"

#define PKG_FETCH_TIMEOUT_MS 60000   /* a download helper still running after this is killed */
#define PKG_FETCH_POLL_MS 50         /* wake-up interval while waiting for the helper */

/* Downloads url to dest_path with curl (falling back to wget), environment envp; at most PKG_FETCH_TIMEOUT_MS.
 * Returns 0 when the helper exited with status 0, -1 otherwise (fork/wait failure, non-zero exit, signal, timeout).
 * Asm callers test eax: the result is an int, not -errno. */
int pkg_fetch_url(char **envp, const char *url, const char *dest_path);

/* ---- file hashes of installed packages (pkg_verify.c) ---- */
/* the size limit of files.list and hashes.sha256 of a package (about 100000 files); an install that would exceed it fails */
#define PKG_LIST_CAP ((uint64_t)16 << 20)
void pkg_hashes_append(const char *file_path, char *buf, uint64_t *len_ptr);   /* "<sha256> <path>\n" while it fits PKG_LIST_CAP */
int pkg_hashes_write(const char *pkg_dir, const char *buf, uint64_t len);       /* <pkg_dir>/hashes.sha256: 0 / -1 */
int pkg_verify(char **envp, const char *name);                 /* every recorded file unchanged, manifest included: 0, else -1 */

/* ---- the registry (pkg_registry.c): <root>/registry.tsv, one tab-separated package per line ---- */
typedef struct PkgRegEntry { char name[64], version[32], kind[16], sha256[80], url[192], desc[128]; } PkgRegEntry;
_Static_assert(sizeof(PkgRegEntry) == 512, "PKGR_SIZE of the assembler");
/* DUOP_PKG_REGISTRY (URL or file) -> registry.tsv, its signature and serial checked first (pkg_regsync.c): 0, -1 or PKG_REG_*; on any error the old
 * registry stays. allow_unsigned: taken without a look at the signature */
int pkg_registry_update(char **envp, bool allow_unsigned);
enum { PKG_REG_UNSIGNED = -2, PKG_REG_BAD_SIG = -3, PKG_REG_NO_KEY = -4, PKG_REG_NO_SERIAL = -5, PKG_REG_OLD = -6, PKG_REG_BIG = -7 };
const char *pkg_registry_error(int r);                         /* what a result of pkg_registry_update means, for the user */
int pkg_registry_list(char **envp, PkgRegEntry *out, int max); /* entries read */
int pkg_registry_find(char **envp, const char *name, PkgRegEntry *out);   /* 0 / -1 (among the first 64) */
int pkg_registry_upgrade(char **envp);                         /* installed packages with a newer version reinstalled: 0 / -1 */
int pkg_semver_cmp(const char *a, const char *b);              /* -1 / 0 / 1 over major.minor.patch */

/* ---- installing (pkg_manager.c, pkg_archive.c; the archive: pkg_unpack.c, duop_pkgarc.h) ---- */
typedef struct PkgEntry { char name[64], version[32], kind[16], desc[112], rest[72]; } PkgEntry;   /* an installed package */
_Static_assert(sizeof(PkgEntry) == 296, "PKG_ENTRY_SZ of the assembler");
int pkg_list(char **envp, PkgEntry *out, int max);             /* installed packages */
int pkg_install_archive(char **envp, const char *path_or_url, const char *expected_sha256);   /* 0, else < 0 */
void pkg_mkdir_p(const char *path);
void pkg_get_root(char **envp, char *out, int cap);
int pkm_safe_name(const char *s);                              /* 1: a plain package name */
const char *pkm_safe_relpath(const char *p);                  /* p without leading "./", or NULL: empty, absolute, ".." */
int pkg_remove(char **envp, const char *name);                 /* activated files and <root>/<name> deleted: 0 / -1 */
int pkg_cli_dispatch(int argc, char **argv, char **envp);       /* `duop pkg ...`: the exit code (0 / 1) */
int pkg_vfs_list_stdout(char **envp, const char *uri);          /* the entries of a VFS package's URI on stdout: 0 / -1 */
int pkg_write_file(const char *path, const void *buf, uint64_t len);   /* 0 / -1 */
int pkg_ensure_exec(const char *path);                         /* a regular file (not a symlink), made 0755 if no x bit: 0 / -1 */
void pkg_parse_manifest(const char *buf, int len, PkgEntry *out);   /* name / version / kind / description of "key = value" lines */

/* a declarative action of a package manifest (layout of the assembler's PKGA_*: 576 bytes) */
typedef struct PkgAction {
    char name[64], exec[64], menu[64], args[128], scope[16], mode[16], dir[160], ext[64];
} PkgAction;
_Static_assert(sizeof(PkgAction) == 576 && offsetof(PkgAction, args) == 192 && offsetof(PkgAction, dir) == 352 &&
               offsetof(PkgAction, ext) == 512, "PkgAction layout of the assembler");
void pkg_action_parse(const char *buf, int len, PkgAction *out);
int pkg_action_find(char **envp, const char *name, PkgAction *out);   /* the action of an installed package: 0 / -1 */
int pkg_actions_scan(char **envp, PkgAction *out, int max);    /* installed packages with an exec: count */
int pkg_action_build_argv(PkgAction *act, const char **ctx, char *str_buf, int buf_cap, char **argv_out, int max_args);   /* argc / -1 */
int pkg_menu_refresh(char **envp);                             /* the cached menu-enabled actions (at most 16): count */
int pkg_menu_count(void);
PkgAction *pkg_menu_get(int idx);                              /* NULL outside 0 .. count - 1 */
/* a VFS provider package as a pane (virtual_mode 3) - src/fs/pkg_vfs_pane.c */
int pkg_vfs_find_by_uri(char **envp, const char *uri, char *exe_out);   /* exe_out: PATH_MAX bytes; 0 / -1 */
int pkg_vfs_fill(DirModel *model, const char *uri, const char *list, size_t len);   /* a LIST output as the model: 0, -1 without memory */
int pkg_vfs_parent_uri(const char *uri, char *out, int cap);              /* 1: out is the parent; 0: leave the VFS */

/* one call of a provider (src/fs/pkg_vfs_job.c): nothing here waits. Zeroed at first; one job may be started again and again */
enum { VFS_IDLE = 0, VFS_RUNNING = 1, VFS_DONE = 2, VFS_FAILED = 3 };
typedef struct VfsJob {
    int32_t state, fd, pid, err_fd;       /* fd: readable when there is something for vfs_job_poll; -1 when the output has ended */
    int64_t heard;                     /* when the provider last said something */
    char *buf;                         /* LIST: the output, len bytes */
    size_t len, cap;
    char tmp[PATH_MAX];                /* READ: the file; whoever takes it empties this, or vfs_job_stop deletes it */
    char why[256];                     /* the last line of its stderr, without control characters; "" when it said nothing */
    uint32_t why_n;
    bool why_all;                      /* that line is complete */
    int32_t code;                      /* its exit status after a failure, -1 when it was stopped */
    uint64_t counted, number;          /* the last number on a line of its own that WRITE or READ printed: bytes so far */
} VfsJob;
bool vfs_job_known(char **envp, const char *uri);                        /* something answers for its scheme */
int vfs_job_start(VfsJob *j, char **envp, const char *uri, bool read);   /* LIST or READ, instead of what ran before: 0 or -errno (-ENOENT: no such package) */
int vfs_job_call(VfsJob *j, char **envp, const char *cmd, const char *uri, const char *a, const char *b);   /* any command of the package of uri; its output is kept for LIST */
enum { VFS_CAN_READ = 1, VFS_CAN_WRITE = 2, VFS_CAN_MKDIR = 4, VFS_CAN_REMOVE = 8, VFS_CAN_RENAME = 16 };
uint32_t vfs_caps(char **envp, const char *uri);                         /* what the package of uri can do; 0: none is there. sftp:// is no package */
bool vfs_job_poll(VfsJob *j);          /* true: it has just ended (VFS_DONE, VFS_FAILED) */
int vfs_job_timeout(const VfsJob *j);  /* the longest time until the next vfs_job_poll, -1 when none is due */
void vfs_job_stop(VfsJob *j);          /* ends the provider and what it started, drops the results */
/* the package actions of the popup menu (at most 8) and the {marked_file} list - src/fs/pkg_popup.c */
int pkg_popup_refresh(char **envp, int is_dir, const char *entry_name);   /* the matching menu actions: count */
int pkg_popup_count(void);
const char *pkg_popup_label(int idx);                          /* its menu text, or NULL */
PkgAction *pkg_popup_get(int idx);                             /* NULL outside 0 .. count - 1 */
int pkg_action_has_marked(PkgAction *act);                     /* 1 when args uses {marked_file} */
int pkg_write_marked_list(DirModel *model, const char *fallback_path, char *out_tmp_path, int cap);   /* 0 / -1 */
