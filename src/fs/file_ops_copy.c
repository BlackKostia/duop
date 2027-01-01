/* src/fs/file_ops_copy.c - the recursive copy engine (freestanding C23; replaces file_ops_copy.s + file_ops_copy_at.s, kept as
 * tests/harness/file_ops_copy_reference.s and file_ops_copy_at_reference.s).
 *
 * fd-relative traversal (children are reached with openat / mkdirat / unlinkat on the parent's fd: no PATH_MAX joins, no repeated
 * resolution from the root), d_type driven (an entry is stat'ed only when the kernel reports DT_UNKNOWN), depth bounded by
 * MAX_DIR_DEPTH, never descending into the destination root. An existing target goes through the conflict policy
 * (fo_resolve_eexist_open: skip, crash-safe overwrite through a temp file, ...); a new target is written to a hidden temp sibling and
 * gets its name only once it is complete and flushed (renameat2 RENAME_NOREPLACE), so a crash, a full disk or a cancel never leaves a
 * partial file under the real name; a failed or canceled copy removes what it created.
 *
 * Permissions, times and attributes follow the data before the fsync (copy_meta.c); a directory gets them after its entries, and only when
 * this copy created it. Further names of a file already copied become hard links (copy_links.c). */
#include "duop_task.h"
#include "duop_fs.h"
#include "duop_pal.h"
#include "duop_seu.h"
#include "duop_string.h"

#define MAX_DIR_DEPTH 512
#define DENTS_CAP 32752            /* 32 KiB slab block minus its 16-byte header */
#define FO_SAME_FILE (-9999)
#define FO_SKIP (-2)


static uint64_t g_copy_root_dev, g_copy_root_ino;   /* the destination root of the running copy */
intptr_t (*g_copy_verify)(int sdir, const char *sname, int ddir, const char *dname);   /* verify_copy: fs_verify_same, else NULL */
const CopyNotes *g_copy_notes;                                          /* who hears of every new entry, else NULL */
int g_copy_no_fifo;                                                    /* 1: refuse a FIFO even in the worker (a move to the trash) */

/* a FIFO is streamed only by the background worker, and not while it moves something to the trash */
static bool fifo_streamed(void) { return g_fs_progress && !g_copy_no_fifo; }

/* true when fd still is the new file under that name and holds all of a regular source: a bit flipped in the number (7 -> 15, the terminal)
 * sends the data elsewhere and leaves the file empty, with no error from any call (SEU). Shorter than st said is fine where the source
 * ends there too: it was cut meanwhile, or is a file of /sys */
static bool cra_whole(int sfd, int fd, const FileStat *st, int ddir, const char *name)
{
    FileStat f, n;
    char next;
    if (os_fstat(fd, &f) < 0 || os_statat(ddir, name, &n, 0) < 0 || f.dev != n.dev || f.ino != n.ino) return false;
    return (st->mode & S_IFMT) != S_IFREG || f.size >= st->size || os_lseek(sfd, f.size, 0) /* SEEK_SET */ < 0 || os_read(sfd, &next, 1) <= 0;
}

/* data, metadata of a regular source, fsync (EINVAL: not syncable, fine) and close of a fresh destination, the file created ("": one that
 * was there, opened in place); the first error wins */
static intptr_t cra_fill(int sfd, int dfd, const char *sname, const FileStat *st, int ddir, const char *created)
{
    bool reg = (st->mode & S_IFMT) == S_IFREG;
    fs_progress_begin(sname);
    intptr_t rc = copy_data(sfd, dfd, reg);
    if (rc >= 0 && reg) copy_meta_fd(sfd, dfd, st);
    if (rc >= 0) {
        intptr_t s;
        while ((s = os_fsync(dfd)) == -EINTR) {}
        if (s < 0 && s != -EINVAL) rc = s;
    }
    if (rc >= 0 && created[0] && !cra_whole(sfd, dfd, st, ddir, created)) rc = -EIO;
    intptr_t c = os_close(dfd);
    if (c < 0 && rc >= 0) rc = c;
    (void)os_close(sfd);                                               /* fault-checked: source fd read-only cleanup */
    return rc;
}

/* a new target created in place (no room for a temp name behind a very long directory prefix): the name is created right away */
static intptr_t cra_open_direct(int ddir, const char *dname, uint32_t mode, char *created)
{
    (void)str_copy(created, dname, PATH_MAX);
    return os_openat(ddir, dname, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode);
}

/* a new target: -EEXIST when the name is taken (no-follow: a dangling symlink counts), else a hidden temp sibling (its name in tmp) */
static intptr_t cra_open_new(int ddir, const char *dname, uint32_t mode, char *tmp)
{
    FileStat st;
    intptr_t s = os_statat(ddir, dname, &st, 0);
    if (s >= 0) return -EEXIST;
    if (s != -ENOENT) return s;
    tmp[0] = 0;
    return fo_overwrite_open(ddir, dname, mode, tmp);
}

/* gives the finished temp file its name without replacing anything that appeared there meanwhile (-EEXIST). Without
 * RENAME_NOREPLACE: a hard link (also never replaces) and the temp name dropped; without hard links either: look, then rename. */
static intptr_t cra_commit_new(int ddir, const char *tmp, const char *dname)
{
    intptr_t r = os_renameat2(ddir, tmp, ddir, dname, RENAME_NOREPLACE);
    if (r != -EINVAL && r != -ENOSYS) return r;
    r = os_linkat(ddir, tmp, ddir, dname, 0);
    if (r >= 0) (void)os_unlinkat(ddir, tmp, 0);                       /* fault-checked: the name is in place, the temp link is spare */
    if (r >= 0 || r == -EEXIST) return r;
    FileStat st;
    intptr_t s = os_statat(ddir, dname, &st, 0);
    if (s >= 0) return -EEXIST;
    if (s != -ENOENT) return s;
    return os_renameat2(ddir, tmp, ddir, dname, 0);                    /* safe-overwrite: the name was just verified free */
}

/* the finished copy gets its name; made: see copy_reg_at. The notes hear of it as it was finished, before anybody else can have it open */
static intptr_t cra_finish(int made, int sdir, const char *sname, int ddir, const char *dname, const char *created)
{
    FileStat now;
    intptr_t r = 0;
    bool known = g_copy_notes && (made == 1 || made == 3) && os_statat(ddir, created, &now, 0) >= 0;
    if (made == 2) copy_meta_owner(ddir, created, dname);
    if (made == 2) r = fo_overwrite_commit(ddir, created, dname);      /* swap the finished copy in atomically */
    if (made == 3) r = cra_commit_new(ddir, created, dname);
    if (r < 0) return r;
    if (known) g_copy_notes->file(&now, sdir, sname, ddir, made == 1 ? created : dname);
    else if (g_copy_notes) g_copy_notes->over();
    return r;
}

/* a further name of a file this batch copied already: true when it is now a hard link to that copy */
static bool cra_linked(const FileStat *st, int sdir, const char *sname, int ddir, const char *dname)
{
    FileStat now;
    if (copy_links_try(st, ddir, dname) < 0) return false;
    if (g_copy_notes && os_statat(ddir, dname, &now, 0) >= 0) g_copy_notes->file(&now, sdir, sname, ddir, dname);
    fs_progress_begin(sname);
    fs_progress_bytes((uint64_t)st->size);
    fs_progress_item();
    return true;
}

/* Copies one entry that is neither a directory nor a symlink. A destination that is the source itself (hard link / symlink to it)
 * is rejected with -9999 instead of being truncated; a FIFO is streamed only by the background worker; a canceled or failed copy
 * unlinks what it created. 0, or -errno. */
[[gnu::noinline]] intptr_t copy_reg_at(int sdir, const char *sname, int ddir, const char *dname)
{
    char created[PATH_MAX];                                            /* the name to remove on failure ("" = none) */
    uint64_t dname_fp = seu_fingerprint(dname);                        /* the destination name we were handed, digested before any I/O */
    FileStat st;
    int oflags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | (fifo_streamed() ? 0 : O_NONBLOCK);   /* UI: a FIFO / device must never block */
    intptr_t sfd = os_openat(sdir, sname, oflags, 0);
    if (sfd < 0) return sfd;
    intptr_t r = os_fstat((int)sfd, &st);
    uint32_t type = st.mode & S_IFMT;
    if (r >= 0 && type != S_IFREG && !(type == S_IFIFO && fifo_streamed())) r = -EOPNOTSUPP;   /* devices, sockets: never read */
    if (r < 0) {
        (void)os_close((int)sfd);
        return r;
    }
    bool names = type == S_IFREG && st.nlink > 1;
    if (names && cra_linked(&st, sdir, sname, ddir, dname)) {
        (void)os_close((int)sfd);
        return 0;
    }
    int made = 3;                                                      /* 1: created in place, 2: temp over the target, 3: temp for a new name */
    intptr_t dfd = cra_open_new(ddir, dname, (st.mode & 0777) | 0600, created);
    if (dfd == -ENAMETOOLONG) {
        made = 1;
        dfd = cra_open_direct(ddir, dname, (st.mode & 0777) | 0600, created);
    }
    if (dfd == -EEXIST) {
        made = 0;
        created[0] = 0;
        FoOpenResult o = fo_resolve_eexist_open(ddir, dname, &st, created);
        dfd = o.fd;
        if (dfd >= 0 && created[0]) made = (uint32_t)o.used == 1 ? 2 : 1;
        if (dfd == FO_SKIP) {
            fs_progress_item();
            (void)os_close((int)sfd);
            return 0;
        }
    }
    if (dfd < 0) {
        (void)os_close((int)sfd);
        return dfd;
    }
    r = cra_fill((int)sfd, (int)dfd, sname, &st, ddir, created);
    if (r >= 0 && g_copy_verify && type == S_IFREG) r = g_copy_verify(sdir, sname, ddir, made ? created : dname);
    if (r >= 0 && seu_fingerprint(dname) != dname_fp) r = -EIO;        /* the dest name must still be the one digested at entry: a bit
                                                                          flipped in the path buffer between open and the rename would
                                                                          otherwise commit the data under a corrupted name (SEU) */
    if (r >= 0) r = cra_finish(made, sdir, sname, ddir, dname, created);
    if (r >= 0 && made) {                                              /* the committed name must be reachable: a flipped `made` or a
                                                                          lost rename can leave the data under the temp name, so a copy
                                                                          never reports success while its destination is absent (SEU) */
        FileStat chk;
        if (os_statat(ddir, dname, &chk, 1) < 0) r = -EIO;
    }
    if (r < 0) {
        if (made) (void)os_unlinkat(ddir, created, 0);                 /* fault-checked: the partial target / temp file */
        return r;
    }
    if (names && made) copy_links_add(&st, ddir, dname);
    fs_progress_item();
    return 0;
}

/* dname is there already: what the user wants is done, CONFLICT_ACT_* or -errno; RENAME: the link has the free name `other` */
[[gnu::noinline]] static intptr_t link_conflict(int sdir, const char *sname, int ddir, const char *dname, char *other)
{
    char target[PATH_MAX];
    FileStat s, d;
    intptr_t n = os_readlinkat(sdir, sname, target, PATH_MAX - 1);
    if (n < 0) return n;
    target[n] = 0;
    intptr_t r = os_statat(sdir, sname, &s, 0);
    if (r >= 0) r = os_statat(ddir, dname, &d, 0);
    if (r < 0) return r;
    if (s.dev == d.dev && s.ino == d.ino) return FO_SAME_FILE;
    intptr_t act = fs_task_resolve_conflict(ddir, dname, (uint64_t)s.size, (uint64_t)d.size, other);
    if (act < 0) return act;
    if (act == CONFLICT_ACT_SKIP) g_copy_had_skip = 1;
    else if (act == CONFLICT_ACT_RENAME) r = os_symlinkat(target, ddir, other);
    else r = (d.mode & S_IFMT) == S_IFDIR ? -EISDIR : fo_overwrite_link(ddir, dname, target);
    if (r < 0) return r;
    fs_progress_item();
    return act;
}

/* a symbolic link as a link, with its time */
[[gnu::noinline]] static intptr_t copy_symlink(int sdir, const char *sname, int ddir, const char *dname)
{
    FileStat st;
    char other[PATH_MAX];
    bool over = false;
    intptr_t r = copy_link_at(sdir, sname, ddir, dname);
    if (r == -EEXIST && g_fs_progress) {                               /* the worker asks, as it does for a file */
        r = link_conflict(sdir, sname, ddir, dname, other);
        if (r < 0 || r == CONFLICT_ACT_SKIP) return r < 0 ? r : 0;
        over = r == CONFLICT_ACT_OVERWRITE;
        if (r == CONFLICT_ACT_RENAME) dname = other;
    }
    if (r >= 0 && os_statat(sdir, sname, &st, 0) >= 0) copy_meta_link(ddir, dname, &st);
    if (r >= 0 && over && g_copy_notes) g_copy_notes->over();
    else if (r >= 0 && g_copy_notes && os_statat(ddir, dname, &st, 0) >= 0) g_copy_notes->file(&st, sdir, sname, ddir, dname);
    return r < 0 ? r : 0;
}

/* one directory entry of copy_dir_fd */
static intptr_t cdf_entry(int sfd, int dfd, const char *name, uint8_t type, int depth)
{
    if (type == PAL_DT_UNKNOWN) {
        FileStat st;
        type = PAL_DT_REG;
        if (os_statat(sfd, name, &st, 0) >= 0) {
            if ((st.mode & S_IFMT) == S_IFDIR) type = PAL_DT_DIR;
            else if ((st.mode & S_IFMT) == S_IFLNK) type = PAL_DT_LNK;
        }
    }
    CopiedAt at = copied_enter(sfd, name);
    intptr_t r = type == PAL_DT_DIR ? copy_subdir(sfd, name, dfd, depth + 1)
               : type == PAL_DT_LNK ? copy_symlink(sfd, name, dfd, name) : copy_reg_at(sfd, name, dfd, name);
    copied_leave(at, r >= 0);
    return r;
}

/* every entry of sfd into dfd: 0, -errno, -ECANCELED, -ENAMETOOLONG beyond MAX_DIR_DEPTH */
intptr_t copy_dir_fd(int sfd, int dfd, int depth)
{
    if ((unsigned)depth >= MAX_DIR_DEPTH) return -ENAMETOOLONG;
    char *buf = mem_alloc(DENTS_CAP);
    if (!buf) return -ENOMEM;
    intptr_t r;
    for (;;) {
        intptr_t n = os_dir_read(sfd, buf, DENTS_CAP);
        if (n <= 0) {
            r = n;
            break;
        }
        size_t pos = 0;
        uint8_t type;
        const char *name;
        r = 0;
        while (r >= 0 && (name = os_dir_next_ex(buf, (size_t)n, &pos, &type))) {
            if (name[0] == '.' && (!name[1] || (name[1] == '.' && !name[2]))) continue;
            r = fs_progress_cancelled() ? -ECANCELED : cdf_entry(sfd, dfd, name, type, depth);
        }
        if (r < 0) break;
    }
    mem_free(buf);
    return r;
}

/* mkdir + recursive copy of the sub-directory name of sdir into ddir (an existing directory is merged into) */
intptr_t copy_subdir(int sdir, const char *name, int ddir, int depth)
{
    if ((unsigned)depth >= MAX_DIR_DEPTH) return -ENAMETOOLONG;
    intptr_t sfd = os_openat(sdir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0);
    if (sfd < 0) return sfd;
    FileStat st;
    intptr_t r = os_fstat((int)sfd, &st);
    if (r >= 0 && st.dev == g_copy_root_dev && st.ino == g_copy_root_ino) r = 0;   /* never recurse into the destination root */
    else if (r >= 0) {
        r = os_mkdirat(ddir, name, (st.mode & 0777) | 0700);
        bool made = r >= 0;
        if (made || r == -EEXIST) {
            fs_progress_begin(name);
            fs_progress_item();
            intptr_t dfd = os_openat(ddir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0);
            r = dfd;
            if (dfd >= 0) {
                if (g_copy_notes) g_copy_notes->enter(made, (int)dfd, name);
                r = copy_dir_fd((int)sfd, (int)dfd, depth);
                if (g_copy_notes) g_copy_notes->leave(made, &st, sdir, name, ddir, name);
                if (r >= 0 && made) copy_meta_fd((int)sfd, (int)dfd, &st);
                (void)os_close((int)dfd);
            }
        }
    }
    (void)os_close((int)sfd);
    return r;
}

intptr_t fs_copy_file(const char *src_path, const char *dst_path) { return copy_reg_at(AT_FDCWD, src_path, AT_FDCWD, dst_path); }

static intptr_t fcr_dir(const char *src, const char *dst, const FileStat *sst)
{
    FileStat dst_st;
    if (path_is_same_or_descendant(src, dst)) return FO_SAME_FILE;     /* a directory into itself / a descendant */
    if (os_statat(AT_FDCWD, dst, &dst_st, 1) >= 0 && dst_st.dev == sst->dev && dst_st.ino == sst->ino) return FO_SAME_FILE;
    intptr_t r = os_mkdirat(AT_FDCWD, dst, (sst->mode & 0777) | 0700);
    if (r < 0 && r != -EEXIST) return r;
    bool made = r >= 0;
    fs_progress_begin(src);
    fs_progress_item();
    intptr_t sfd = os_openat(AT_FDCWD, src, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0);
    if (sfd < 0) return sfd;
    intptr_t dfd = os_openat(AT_FDCWD, dst, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0);
    if (dfd >= 0) {
        FileStat root;
        bool ok = os_fstat((int)dfd, &root) >= 0;
        g_copy_root_dev = ok ? root.dev : UINT64_MAX;
        g_copy_root_ino = ok ? root.ino : UINT64_MAX;
        if (g_copy_notes) g_copy_notes->enter(made, (int)dfd, dst);
        r = copy_dir_fd((int)sfd, (int)dfd, 0);
        if (g_copy_notes) g_copy_notes->leave(made, sst, AT_FDCWD, src, AT_FDCWD, dst);
        if (r >= 0 && made) copy_meta_fd((int)sfd, (int)dfd, sst);
        (void)os_close((int)dfd);
    } else {
        r = dfd;
    }
    (void)os_close((int)sfd);
    return r;
}

/* Copies a file, a symlink (as a symlink) or a whole directory tree: 0, or -errno (-9999: the target is the source or inside it). */
intptr_t fs_copy_recursive(const char *src_path, const char *dst_path)
{
    if (!str_cmp(src_path, dst_path)) return FO_SAME_FILE;
    if (!g_fs_progress) copy_links_reset();                            /* the UI process outlives the batch */
    FileStat st;
    intptr_t r = os_statat(AT_FDCWD, src_path, &st, 0);
    if (r < 0) return r;
    if ((st.mode & S_IFMT) == S_IFDIR) return fcr_dir(src_path, dst_path, &st);
    if ((st.mode & S_IFMT) == S_IFLNK) return copy_symlink(AT_FDCWD, src_path, AT_FDCWD, dst_path);
    return copy_reg_at(AT_FDCWD, src_path, AT_FDCWD, dst_path);
}
