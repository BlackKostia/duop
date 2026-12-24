/* src/fs/copy_meta.c - what a copy keeps of its source besides the bytes (freestanding C23): permissions with the special bits, the
 * modification time, user.* / trusted.* attributes, file capabilities and POSIX ACLs; the owner when moving, or for root.
 *
 * Best effort, like cp -p: the target file system may not know an attribute (vfat, some network mounts) and the data is worth keeping
 * without it. The first failure is left in g_copy_meta_err, which the worker writes into the journal. Set-uid / set-gid are dropped when
 * the owner / group could not be kept. The order matters: chown clears the special bits and capabilities, user.* needs a writable mode,
 * and the time comes last. SELinux labels are left to the policy of the target. */
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"

#define META_CAP 65536                 /* the kernel's limit of an attribute list and of one value */
#define UTIME_OMIT 0x3ffffffe
#define AT_EMPTY_PATH 0x1000
#define S_ISUID 04000
#define S_ISGID 02000

int g_copy_meta_err;                   /* errno of the first attribute lost since the caller cleared it, 0 = none */
int g_copy_keep_owner;                 /* 1: a move, the owner is kept where permitted (root always keeps it) */

int g_copy_new_owner;                  /* 1: a copy made as root at the wish of a user: it belongs to root, or to the owner of the file it replaces */

static char *g_meta_buf;               /* names, then one value; allocated on first use, reused */

void copy_meta_end(void)
{
    mem_free(g_meta_buf);
    g_meta_buf = nullptr;
}

static void lost(intptr_t r)
{
    if (r < 0 && !g_copy_meta_err) g_copy_meta_err = (int)-r;
}

static bool keep_owner(void) { return g_copy_keep_owner || (os_getuid() == 0 && !g_copy_new_owner); }

/* the attributes of sfd whose turn it is: ACLs (after the mode) or the others (before it) */
static void copy_xattrs(int sfd, int dfd, bool acl)
{
    if (!g_meta_buf) g_meta_buf = mem_alloc(2 * META_CAP);
    if (!g_meta_buf) {
        lost(-ENOMEM);
        return;
    }
    char *val = g_meta_buf + META_CAP;
    intptr_t n = os_flistxattr(sfd, g_meta_buf, META_CAP);
    if (n < 0 && n != -EOPNOTSUPP && n != -ENOSYS) lost(n);
    for (intptr_t i = 0; i < n;) {
        const char *name = g_meta_buf + i;
        i += (intptr_t)str_len(name) + 1;
        bool is_acl = str_starts_with(name, "system.posix_acl_");
        bool user = str_starts_with(name, "user.");
        if (is_acl != acl) continue;
        if (!is_acl && !user && g_copy_new_owner) continue;            /* the powers of a program do not go with it, as with cp */
        if (!is_acl && !user && !str_starts_with(name, "trusted.") && str_cmp(name, "security.capability")) continue;
        intptr_t len = os_fgetxattr(sfd, name, val, META_CAP);
        intptr_t r = len < 0 ? len : os_fsetxattr(dfd, name, val, (size_t)len, 0);
        if (r != -EPERM || is_acl || user) lost(r);                    /* capabilities and trusted.* are for root only */
    }
}

/* the metadata st of sfd onto the finished copy dfd (a regular file or a directory; anything else is left alone) */
void copy_meta_fd(int sfd, int dfd, const FileStat *st)
{
    FileStat d;
    if (os_fstat(dfd, &d) < 0) return;
    bool dir = (d.mode & S_IFMT) == S_IFDIR;
    if (!dir && (d.mode & S_IFMT) != S_IFREG) return;
    if (keep_owner() && (d.uid != st->uid || d.gid != st->gid)) {
        if (os_fchownat(dfd, "", st->uid, st->gid, AT_EMPTY_PATH) < 0)
            (void)os_fchownat(dfd, "", UINT32_MAX, st->gid, AT_EMPTY_PATH);   /* fault-checked: read back below */
        if (os_fstat(dfd, &d) < 0) return;
    }
    copy_xattrs(sfd, dfd, false);
    uint32_t mode = st->mode & 07777;
    if (d.uid != st->uid) mode &= ~(uint32_t)S_ISUID;
    if (d.gid != st->gid) mode &= ~(uint32_t)S_ISGID;
    if (g_copy_new_owner) mode &= ~(uint32_t)(S_ISUID | S_ISGID);
    if (dir) mode |= d.mode & S_ISGID;                                 /* inherited from a shared folder */
    if (mode != (d.mode & 07777)) lost(os_fchmod(dfd, mode));
    copy_xattrs(sfd, dfd, true);
    const int64_t ts[4] = {0, UTIME_OMIT, st->mtime, st->mtime_nsec};
    lost(os_utimensat(dfd, nullptr, ts, 0));
}

/* the finished copy tmp gets the owner of the file name that it replaces, where g_copy_new_owner asks for it */
void copy_meta_owner(int dir, const char *tmp, const char *name)
{
    FileStat st;
    if (!g_copy_new_owner || os_statat(dir, name, &st, 0) < 0) return;
    lost(os_fchownat(dir, tmp, st.uid, st.gid, AT_SYMLINK_NOFOLLOW));
}

/* the owner and the time of a copied symbolic link (it has no permissions of its own) */
void copy_meta_link(int ddir, const char *dname, const FileStat *st)
{
    if (keep_owner()) (void)os_fchownat(ddir, dname, st->uid, st->gid, AT_SYMLINK_NOFOLLOW);   /* fault-checked: best effort */
    const int64_t ts[4] = {0, UTIME_OMIT, st->mtime, st->mtime_nsec};
    lost(os_utimensat(ddir, dname, ts, AT_SYMLINK_NOFOLLOW));
}
