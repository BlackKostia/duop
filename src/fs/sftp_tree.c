/* src/fs/sftp_tree.c - folders with everything in them: counted, copied or moved, deleted (freestanding C23; src/fs/sftp_tree.h).
 *
 * A link is always a link here, never what it leads to: a server cannot lead us out of the folder by it. A move takes away a source file as soon as its
 * copy is there, so it can stop anywhere and every file is whole in one of the two places; its folder goes last, when nothing is left in it. */
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "sftp_tree.h"

enum { DEPTH_MAX = 512 };

/* path/name in place: the length to cut it back to, 0 when it gets too long */
size_t side_down(char *path, const char *name)
{
    size_t n = str_len(path), len = str_len(name);
    bool slash = n && path[n - 1] != '/';
    if (n + slash + len + 1 > PATH_MAX) return 0;
    if (slash) path[n] = '/';
    (void)str_copy(path + n + slash, name, len + 1);
    return n;
}

typedef SftpWhy (*Visit)(SftpTree *t, SftpAttrs a, int depth, bool fresh);

/* visit for every entry of the folder t->src; both paths follow when with_dst */
static SftpWhy each(SftpTree *t, Visit visit, int depth, bool fresh, bool with_dst)
{
    SideNames l;
    if (depth >= DEPTH_MAX) return sftp_fail(-ENAMETOOLONG);
    SftpWhy why = side_list(t->from, t->src, &l);
    size_t at = 0;
    SftpAttrs a;
    for (const char *name; !why && (name = side_next(&l, &at, &a));) {
        if (fs_progress_cancelled()) {
            why = SFTP_CANCELLED;
            break;
        }
        size_t src = side_down(t->src, name), dst = with_dst ? side_down(t->dst, name) : 1;
        if (!src || !dst) why = sftp_fail(-ENAMETOOLONG);
        else if (!(a.mode & S_IFMT)) why = side_stat(t->from, t->src, false, &a);
        if (!why) why = visit(t, a, depth + 1, fresh);
        if (src) t->src[src] = 0;
        if (with_dst && dst) t->dst[dst] = 0;
    }
    t->left += with_dst ? l.odd : 0;
    mem_free(l.p);
    return why;
}

static SftpWhy scan(SftpTree *t, SftpAttrs a, int depth, bool fresh)
{
    TaskShared *s = g_fs_progress;
    uint32_t kind = a.mode & S_IFMT;
    if (s) {
        s->total_files++;
        if (kind == S_IFREG && g_measure_bytes) s->total_bytes += a.size;
    }
    if (kind != S_IFDIR) return SFTP_OK;
    fs_progress_begin(t->src);
    return each(t, scan, depth, fresh, false);
}

static SftpWhy copy(SftpTree *t, SftpAttrs a, int depth, bool fresh);

static SftpWhy copy_folder(SftpTree *t, SftpAttrs a, int depth, bool fresh)
{
    SftpAttrs there;
    uint32_t stay = t->left + t->kept;
    fs_progress_begin(t->src);
    SftpWhy why = side_mkdir(t->to, t->dst, (a.mode & 0777) | 0700);
    bool made = !why;
    if (!made) {                                                       /* a folder that is there takes ours in, anything else does not */
        int err = g_sftp_errno;
        SftpWhy look = side_stat(t->to, t->dst, false, &there);
        if (look == SFTP_OK) {
            if ((there.mode & S_IFMT) != S_IFDIR) return sftp_fail(-EEXIST);
        } else {
            g_sftp_errno = err;
            return side_absent(look) ? why : look;
        }
    }
    why = each(t, copy, depth, made || fresh, true);
    if (why) return why;
    if (made && side_dress(t->to, t->dst, a) != SFTP_OK && !g_copy_meta_err) g_copy_meta_err = EPERM;
    if (t->move && t->left + t->kept == stay) {
        why = side_remove(t->from, t->src, true);
        if (why == SFTP_REFUSED || why == SFTP_ERRNO) {                /* something came into it meanwhile */
            t->left++;
            why = SFTP_OK;
        }
    }
    if (!why) fs_progress_item();
    return why;
}

static SftpWhy copy(SftpTree *t, SftpAttrs a, int depth, bool fresh)
{
    switch (a.mode & S_IFMT) {
    case S_IFDIR: return copy_folder(t, a, depth, fresh);
    case S_IFLNK: return sftp_copy_link(t, fresh);
    case S_IFREG: return sftp_copy_file(t, a, fresh);
    default: t->left++; return SFTP_OK;                                /* devices, pipes and sockets are no files */
    }
}

static SftpWhy erase(SftpTree *t, SftpAttrs a, int depth, bool fresh)
{
    bool dir = (a.mode & S_IFMT) == S_IFDIR;
    fs_progress_begin(t->src);
    SftpWhy why = dir ? each(t, erase, depth, fresh, false) : SFTP_OK;
    if (!why) why = side_remove(t->from, t->src, dir);
    if (!why) fs_progress_item();
    return why;
}

SftpWhy sftp_scan_tree(SftpTree *t, SftpAttrs a) { return scan(t, a, 0, false); }
SftpWhy sftp_copy_tree(SftpTree *t, SftpAttrs a) { return copy(t, a, 0, false); }
SftpWhy sftp_delete_tree(SftpTree *t, SftpAttrs a) { return erase(t, a, 0, false); }
