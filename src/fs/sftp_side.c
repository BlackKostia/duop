/* src/fs/sftp_side.c - the same few steps on a server and on this computer (freestanding C23; src/fs/sftp_tree.h). A connection of NULL is this computer.
 *
 * Nothing here follows a link that somebody else put in the way: paths are looked at without following their last name, files get their name by a
 * rename. Names come from a server or a folder and are only taken when they can be the name of an entry. */
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "sftp_tree.h"

static SftpWhy local(intptr_t r) { return r < 0 ? sftp_fail(r) : SFTP_OK; }

SftpWhy side_stat(SftpConn *c, const char *path, bool follow, SftpAttrs *a)
{
    if (c) return sftp_stat(c, path, follow, a);
    FileStat st;
    intptr_t r = os_statat(AT_FDCWD, path, &st, follow);
    if (r < 0) return sftp_fail(r);
    *a = (SftpAttrs){.size = (uint64_t)st.size, .mode = st.mode, .mtime = st.mtime < 0 ? 0 : st.mtime > UINT32_MAX ? UINT32_MAX : (uint32_t)st.mtime};
    return SFTP_OK;
}

bool side_absent(SftpWhy why) { return why == SFTP_ERRNO && g_sftp_errno == ENOENT; }

SftpWhy side_mkdir(SftpConn *c, const char *path, uint32_t mode)
{
    return c ? sftp_mkdir(c, path, mode) : local(os_mkdirat(AT_FDCWD, path, mode));
}

SftpWhy side_remove(SftpConn *c, const char *path, bool dir)
{
    if (c) return sftp_do(c, dir ? SSH_FXP_RMDIR : SSH_FXP_REMOVE, path, nullptr);
    return local(os_unlinkat(AT_FDCWD, path, dir ? AT_REMOVEDIR : 0));
}

SftpWhy side_commit(SftpConn *c, const char *tmp, const char *to, bool replace)
{
    if (!c) return local(replace ? fo_overwrite_commit(AT_FDCWD, tmp, to) : fs_rename_noreplace(tmp, to));
    if (replace) return sftp_do(c, SSH_FXP_EXTENDED, tmp, to);
    SftpWhy why = sftp_do(c, SSH_FXP_RENAME, tmp, to);
    if (why != SFTP_REFUSED) return why;
    char said[sizeof c->said];                                         /* a server only says "Failure" when the name is taken */
    (void)str_copy(said, c->said, sizeof said);
    SftpAttrs a;
    if (sftp_stat(c, to, false, &a) == SFTP_OK) return sftp_fail(-EEXIST);
    (void)str_copy(c->said, said, sizeof c->said);
    return SFTP_REFUSED;
}

SftpWhy side_dress(SftpConn *c, const char *path, SftpAttrs a)
{
    if (c) return sftp_set(c, path, SFTP_HAS_MODE | SFTP_HAS_TIMES, a.mode & 0777, a.mtime, a.mtime);
    const int64_t ts[4] = {a.mtime, 0, a.mtime, 0};
    intptr_t r = os_fchmodat(AT_FDCWD, path, a.mode & 0777), t = os_utimensat(AT_FDCWD, path, ts, 0);
    return local(r < 0 ? r : t);
}

SftpWhy side_readlink(SftpConn *c, const char *path, char *out, size_t cap)
{
    if (c) return sftp_name_of(c, SSH_FXP_READLINK, path, out, cap);
    intptr_t n = os_readlinkat(AT_FDCWD, path, out, cap - 1);
    if (n < 0) return sftp_fail(n);
    out[n] = 0;
    return SFTP_OK;
}

SftpWhy side_symlink(SftpConn *c, const char *target, const char *path)
{
    return c ? sftp_do(c, SSH_FXP_SYMLINK, target, path) : local(os_symlinkat(target, AT_FDCWD, path));     /* the target first, as OpenSSH has it */
}

/* ---- the entries of a folder ---- */

static bool room(SideNames *l, size_t need)
{
    if (l->len + need <= l->cap) return true;
    size_t cap = l->cap ? l->cap * 2 : 16384;
    if (cap > SIDE_LIST_MAX) return false;
    char *more = mem_realloc(l->p, cap);
    if (!more) return false;
    l->p = more;
    l->cap = cap;
    return true;
}

static SftpWhy keep(void *ctx, SftpStr name, SftpStr text, SftpAttrs a)
{
    SideNames *l = ctx;
    (void)text;
    if (name.n && name.n < 3 && name.p[0] == '.' && name.p[name.n - 1] == '.') return SFTP_OK;
    bool ok = name.n && name.n < 256;
    for (size_t i = 0; ok && i < name.n; i++) ok = name.p[i] && name.p[i] != '/';
    if (!ok) {
        return ++l->odd > 1000000 ? SFTP_PROTO : SFTP_OK;              /* a folder without an end */
    }
    size_t need = sizeof a + name.n + 1;
    if (!room(l, need)) return sftp_fail(-ENOMEM);
    mem_copy(l->p + l->len, &a, sizeof a);
    mem_copy(l->p + l->len + sizeof a, name.p, name.n);
    l->p[l->len + need - 1] = 0;
    l->len += need;
    return SFTP_OK;
}

SftpWhy side_list(SftpConn *c, const char *path, SideNames *l)
{
    *l = (SideNames){};
    if (c) return sftp_each(c, path, keep, l);
    intptr_t fd = os_openat(AT_FDCWD, path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0);
    if (fd < 0) return sftp_fail(fd);
    char *buf = mem_alloc(32752);
    intptr_t n = buf ? 0 : -ENOMEM;
    SftpWhy why = SFTP_OK;
    while (buf && !why && (n = os_dir_read((int)fd, buf, 32752)) > 0) {
        size_t pos = 0;
        for (const char *name; !why && (name = os_dir_next(buf, (size_t)n, &pos));)
            why = keep(l, (SftpStr){(const uint8_t *)name, str_len(name)}, (SftpStr){}, (SftpAttrs){});
    }
    mem_free(buf);
    (void)os_close((int)fd);
    return why ? why : local(n);
}

const char *side_next(const SideNames *l, size_t *at, SftpAttrs *a)
{
    if (*at >= l->len) return nullptr;
    mem_copy(a, l->p + *at, sizeof *a);
    const char *name = l->p + *at + sizeof *a;
    *at += sizeof *a + str_len(name) + 1;
    return name;
}
