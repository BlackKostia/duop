/* src/fs/sync_compare.c - what differs between two folders and everything below them (freestanding C23; include/duop_sync.h).
 *
 * A file is alike when size and time are (two seconds apart is no difference: some disks do not count finer), or with SFTP_OP_COMPARE's join_dst when its
 * bytes are. A folder that cannot be read is a row of its own: what is in it must never look as if it were gone. Nothing is changed here. */
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sync.h"
#include "duop_sys.h"
#include "sftp_tree.h"

enum { DEPTH_MAX = 512, SAME_TIME = 2 };

typedef struct Names { SideNames l; const char **v; size_t n; } Names;

static struct {
    SftpTree *t;                           /* from and src are left, to and dst are right */
    char *rows;
    size_t len, cap;
    SyncHead head;
    char name[PATH_MAX];                   /* the path below both folders */
} g;

bool sync_fatal(SftpWhy why)
{
    switch (why) {
    case SFTP_OK: case SFTP_REFUSED: case SFTP_CHANGED: case SFTP_NO_REPLACE: case SFTP_NOT_FILE: case SFTP_TOO_BIG: return false;
    case SFTP_ERRNO: return g_sftp_errno == ENOMEM || g_sftp_errno == ENOSPC || g_sftp_errno == EDQUOT || g_sftp_errno == EROFS;
    default: return true;
    }
}

bool sync_unfinished(const char *name) { return str_starts_with(name, ".duop-ovw.") || str_starts_with(name, ".duop-part."); }

/* the folder without links, so that one inside the other is noticed */
SftpWhy sync_root(SftpConn *c, char *path)
{
    static char real[PATH_MAX];
    if (c) {
        SftpWhy why = sftp_name_of(c, SSH_FXP_REALPATH, path, real, sizeof real);
        if (!why) (void)str_copy(path, real, PATH_MAX);
        return why;
    }
    intptr_t fd = os_openat(AT_FDCWD, path, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (fd < 0) return sftp_fail(fd);
    char link[40] = "/proc/self/fd/";
    link[14 + u64_to_dec((uint64_t)fd, link + 14)] = 0;
    intptr_t n = os_readlinkat(AT_FDCWD, link, real, sizeof real - 1);
    (void)os_close((int)fd);
    if (n <= 0 || real[0] != '/') return sftp_fail(n < 0 ? n : -ENOENT);
    real[n] = 0;
    (void)str_copy(path, real, PATH_MAX);
    return SFTP_OK;
}

static SftpWhy add(uint8_t kind, SyncSide l, SyncSide r)
{
    size_t name = str_len(g.name) + 1, need = (sizeof(SyncRow) + name + 7) & ~(size_t)7;
    if (need < sizeof(SyncRow) + 8) need = sizeof(SyncRow) + 8;
    if (g.len + need > g.cap) {
        size_t cap = g.cap ? g.cap * 2 : 65536;
        char *more = cap > SIDE_LIST_MAX ? nullptr : mem_realloc(g.rows, cap);
        if (!more) return sftp_fail(-ENOMEM);
        g.rows = more;
        g.cap = cap;
    }
    mem_zero(g.rows + g.len, need);
    SyncRow *row = (SyncRow *)(void *)(g.rows + g.len);
    row->side[0] = l;
    row->side[1] = r;
    row->len = (uint32_t)need;
    row->kind = kind;
    mem_copy(row->name, g.name, name);
    g.len += need;
    g.head.rows++;
    return SFTP_OK;
}

static SyncSide side(SftpAttrs a) { return (SyncSide){(a.mode & S_IFMT) == S_IFREG ? a.size : 0, 1, a.mode, a.mtime}; }

/* what could not be looked at becomes a row, unless nothing more can be */
static SftpWhy unread(SftpWhy why) { return sync_fatal(why) ? why : add(SYNC_UNREAD, (SyncSide){}, (SyncSide){}); }

static void sift(const char **v, size_t at, size_t n)
{
    for (size_t kid; (kid = 2 * at + 1) < n; at = kid) {
        if (kid + 1 < n && str_cmp(v[kid], v[kid + 1]) < 0) kid++;
        if (str_cmp(v[at], v[kid]) >= 0) return;
        const char *x = v[at];
        v[at] = v[kid];
        v[kid] = x;
    }
}

static SftpWhy list(SftpConn *c, const char *path, Names *to)
{
    SftpAttrs a;
    size_t at = 0;
    *to = (Names){};
    SftpWhy why = side_list(c, path, &to->l);
    if (why) return why;
    while (side_next(&to->l, &at, &a)) to->n++;
    to->v = mem_alloc((to->n + 1) * sizeof *to->v);
    if (!to->v) return sftp_fail(-ENOMEM);
    at = 0;
    for (size_t i = 0; i < to->n; i++) to->v[i] = side_next(&to->l, &at, &a);
    for (size_t i = to->n / 2; i-- > 0;) sift(to->v, i, to->n);
    for (size_t n = to->n; n-- > 1;) {
        const char *x = to->v[0];
        to->v[0] = to->v[n];
        to->v[n] = x;
        sift(to->v, 0, n);
    }
    g.head.odd += to->l.odd;
    return SFTP_OK;
}

static void drop(Names *n)
{
    mem_free(n->l.p);
    mem_free(n->v);
}

/* the bytes of two files of one size */
static SftpWhy bytes_alike(SftpAttrs a, bool *alike)
{
    SftpTree *t = g.t;
    int fd = -1;
    FileStat st;
    SftpWhy why;
    if (!t->from && !t->to) {
        intptr_t r = fs_verify_same(AT_FDCWD, t->src, AT_FDCWD, t->dst);
        why = r < 0 ? sftp_fail(r) : SFTP_OK;
    } else {
        why = !t->from ? sftp_open_local(t->src, &fd, &st) : !t->to ? sftp_open_local(t->dst, &fd, &st) : sftp_rest_here(t, a, &fd);
        if (why) return why;
        why = sftp_get(t->to ? t->to : t->from, t->to ? t->dst : t->src, fd, SFTP_COMPARE, nullptr, a.size, UINT64_MAX);
        (void)os_close(fd);
    }
    *alike = !why;
    return why == SFTP_ERRNO && g_sftp_errno == EBADMSG ? SFTP_OK : why;
}

static SftpWhy links_alike(bool *alike)
{
    static char a[PATH_MAX], b[PATH_MAX];
    SftpWhy why = side_readlink(g.t->from, g.t->src, a, sizeof a);
    if (!why) why = side_readlink(g.t->to, g.t->dst, b, sizeof b);
    *alike = !why && !str_cmp(a, b);
    return why;
}

/* only on one side: a folder with all that it holds is one row */
static SftpWhy lone(SftpAttrs a, uint8_t kind)
{
    TaskShared *s = g_fs_progress;
    uint32_t type = a.mode & S_IFMT;
    if (type != S_IFREG && type != S_IFDIR && type != S_IFLNK) {
        g.head.odd++;
        return SFTP_OK;
    }
    SyncSide me = side(a);
    if (type == S_IFDIR) {
        SftpWhy why = sync_measure(kind == SYNC_LEFT ? g.t->from : g.t->to, kind == SYNC_LEFT ? g.t->src : g.t->dst, a, &me);
        if (why) return unread(why);
    } else {
        s->total_files++;
    }
    return kind == SYNC_LEFT ? add(kind, me, (SyncSide){}) : add(kind, (SyncSide){}, me);
}

SftpWhy sync_measure(SftpConn *c, const char *path, SftpAttrs a, SyncSide *out)
{
    static SftpTree t;
    TaskShared *s = g_fs_progress;
    uint64_t files = s->total_files, bytes = s->total_bytes;
    t.from = c;
    (void)str_copy(t.src, path, PATH_MAX);
    SftpWhy why = sftp_scan_tree(&t, a);
    out->files = s->total_files - files;
    out->size = s->total_bytes - bytes;
    return why;
}

static SftpWhy walk(int depth);

static SftpWhy both(SftpAttrs a, SftpAttrs b, int depth)
{
    uint32_t type = a.mode & S_IFMT;
    bool alike = false;
    SftpWhy why = SFTP_OK;
    if (type != (b.mode & S_IFMT)) return add(SYNC_KIND, side(a), side(b));
    if (type == S_IFDIR) return walk(depth + 1);
    g_fs_progress->total_files++;
    if (type == S_IFLNK) {
        why = links_alike(&alike);
    } else if (type != S_IFREG) {
        g.head.odd++;
        return SFTP_OK;
    } else if (a.size == b.size) {
        uint32_t apart = a.mtime > b.mtime ? a.mtime - b.mtime : b.mtime - a.mtime;
        if (g.head.content) why = bytes_alike(a, &alike);
        else alike = apart <= SAME_TIME;
    }
    if (why) return unread(why);
    if (alike) {
        g.head.same++;
        return SFTP_OK;
    }
    if (type == S_IFLNK || (a.mtime <= b.mtime + (uint64_t)SAME_TIME && b.mtime <= a.mtime + (uint64_t)SAME_TIME)) return add(SYNC_DIFF, side(a), side(b));
    return add(a.mtime > b.mtime ? SYNC_LEFT_NEW : SYNC_RIGHT_NEW, side(a), side(b));
}

/* one name; l and r: whether the folders have it */
static SftpWhy entry(const char *name, const char *l, const char *r, int depth)
{
    SftpTree *t = g.t;
    SftpAttrs a = {}, b = {};
    size_t at = side_down(g.name, name), src = side_down(t->src, name), dst = side_down(t->dst, name);
    SftpWhy why = (at || !depth) && src && dst ? SFTP_OK : sftp_fail(-ENAMETOOLONG);
    if (!why && l) {
        mem_copy(&a, l - sizeof a, sizeof a);
        if (!(a.mode & S_IFMT)) why = side_stat(t->from, t->src, false, &a);
        if (side_absent(why)) why = SFTP_OK, l = nullptr;              /* it went meanwhile */
    }
    if (!why && r) {
        mem_copy(&b, r - sizeof b, sizeof b);
        if (!(b.mode & S_IFMT)) why = side_stat(t->to, t->dst, false, &b);
        if (side_absent(why)) why = SFTP_OK, r = nullptr;
    }
    if (why) why = unread(why);
    else if (l && r) why = both(a, b, depth);
    else if (l || r) why = lone(l ? a : b, l ? SYNC_LEFT : SYNC_RIGHT);
    if (src) t->src[src] = 0;
    if (dst) t->dst[dst] = 0;
    g.name[at] = 0;
    return why;
}

static SftpWhy walk(int depth)
{
    Names l = {}, r = {};
    if (depth >= DEPTH_MAX) return sftp_fail(-ENAMETOOLONG);
    fs_progress_begin(g.t->src);
    SftpWhy why = list(g.t->from, g.t->src, &l);
    if (!why) why = list(g.t->to, g.t->dst, &r);
    if (why && depth) why = unread(why), l.n = r.n = 0;
    for (size_t i = 0, k = 0; !why && (i < l.n || k < r.n);) {
        int c = i == l.n ? 1 : k == r.n ? -1 : str_cmp(l.v[i], r.v[k]);
        const char *a = c <= 0 ? l.v[i] : nullptr, *b = c >= 0 ? r.v[k] : nullptr, *name = a ? a : b;
        i += a != nullptr;
        k += b != nullptr;
        if (fs_progress_cancelled()) why = SFTP_CANCELLED;
        else if (!sync_unfinished(name)) why = entry(name, a, b, depth);
    }
    drop(&l);
    drop(&r);
    return why;
}

SftpWhy sync_compare(const TaskJob *job, SftpTree *t)
{
    g.t = t;
    g.head = (SyncHead){.magic = SYNC_MAGIC, .content = job->join_dst != 0};
    g_measure_bytes = 1;
    SftpWhy why = walk(0);
    if (why) return why;
    int fd = (int)job->count;
    g.head.len = g.len;
    intptr_t r = os_lseek(fd, 0, 0);
    if (r >= 0) r = sys_write_all(fd, &g.head, sizeof g.head);
    if (r >= 0) r = sys_write_all(fd, g.rows, g.len);
    return r < 0 ? sftp_fail(r) : SFTP_OK;
}
