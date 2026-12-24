/* src/fs/sftp_save.c - an edited file goes back to the place on the server that it came from (freestanding C23; src/fs/sftp_tree.h).
 *
 * The server's file is read once more and compared with the copy that was given to the editor: what somebody else wrote meanwhile is never replaced
 * without a question. A link stays, the file that it leads to is the one that changes; rights and, where the server lets us, the owner stay too. */
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "sftp_tree.h"

/* the file is still what `original` has */
static SftpWhy untouched(SftpTree *t, const char *original, SftpAttrs there)
{
    FileStat st;
    intptr_t fd = os_openat(AT_FDCWD, original, O_RDONLY | O_NOFOLLOW | O_CLOEXEC, 0);
    if (fd < 0) return sftp_fail(fd);
    intptr_t r = os_fstat((int)fd, &st);
    SftpWhy why = r < 0 ? sftp_fail(r) : (uint64_t)st.size != there.size ? SFTP_OTHER : sftp_get(t->to, t->last, (int)fd, SFTP_COMPARE, nullptr, there.size, UINT64_MAX);
    (void)os_close((int)fd);
    return why == SFTP_ERRNO && g_sftp_errno == EBADMSG ? SFTP_OTHER : why;
}

/* owner and rights of the old file for the new one. A replaced file belongs to who wrote it: only root can give it back, others at most the group */
static bool dress(SftpTree *t, SftpAttrs old)
{
    SftpAttrs now;
    if (!(old.mode & S_IFMT)) return true;                             /* there was none */
    if (sftp_stat(t->to, t->tmp, false, &now) != SFTP_OK) return false;
    bool same = !old.ids || !now.ids || (old.uid == now.uid && old.gid == now.gid);
    if (!same) {
        same = sftp_set(t->to, t->tmp, SFTP_HAS_IDS, old.uid, old.gid, 0) == SFTP_OK;
        if (!same && old.gid != now.gid && sftp_set(t->to, t->tmp, SFTP_HAS_IDS, now.uid, old.gid, 0) == SFTP_OK) now.gid = old.gid;
    }
    uint32_t mode = old.mode & (same ? 07777 : 0777);                  /* no special bits for another owner, no group rights for another group */
    if (!same && old.gid != now.gid) mode &= ~(uint32_t)070 | (old.mode & 7) << 3;
    return sftp_set(t->to, t->tmp, SFTP_HAS_MODE, mode, 0, 0) == SFTP_OK && same;
}

SftpWhy sftp_save_file(SftpTree *t, const char *original)
{
    SftpAttrs there = {}, now, a = {};
    t->verify = true;
    t->tmp[0] = 0;
    fs_progress_begin(t->src);
    SftpWhy why = sftp_name_of(t->to, SSH_FXP_REALPATH, t->dst, t->last, PATH_MAX);
    if (side_absent(why)) why = SFTP_OK, (void)str_copy(t->last, t->dst, PATH_MAX);
    if (!why) why = sftp_stat(t->to, t->last, false, &there);
    bool gone = side_absent(why);
    if (gone) why = original ? SFTP_OTHER : SFTP_OK;
    if (why) return why;
    if (!gone && (there.mode & S_IFMT) != S_IFREG) return SFTP_NOT_FILE;
    if (!gone && !t->to->can_replace) return SFTP_NO_REPLACE;
    if (original && (why = untouched(t, original, there)) != SFTP_OK) return why;
    why = sftp_send(t, &a);
    bool same = why || dress(t, there);
    if (!why && !gone) {                                               /* once more: the way here took its time */
        why = sftp_stat(t->to, t->last, false, &now);
        if (side_absent(why) || (!why && (now.size != there.size || now.mtime != there.mtime))) why = SFTP_OTHER;
    }
    if (!why && fs_progress_cancelled()) why = SFTP_CANCELLED;
    if (!why) why = side_commit(t->to, t->tmp, t->last, !gone);
    if (why) {
        sftp_drop(t);
        return why;
    }
    fs_progress_item();
    return !same ? SFTP_OWNER : t->to->can_flush ? SFTP_OK : SFTP_NO_FLUSH;
}
