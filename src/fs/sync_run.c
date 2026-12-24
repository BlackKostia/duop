/* src/fs/sync_run.c - does what the rows of a synchronisation say (freestanding C23; include/duop_sync.h).
 *
 * Between the comparison and now somebody else may have worked: right before a row both sides are looked at again, and what is not as it was when the user
 * decided stays as it is and is counted. Copies come before deletions. A failure of one row does not stop the others, a lost connection or a full disk does.
 * What goes from this computer goes to the trash; a server has none. */
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sync.h"
#include "duop_sys.h"
#include "sftp_tree.h"

static struct { SftpConn *c[2]; char root[2][PATH_MAX]; } g;

static SftpWhy of(intptr_t r) { return r >= 0 ? SFTP_OK : r == -ECANCELED ? SFTP_CANCELLED : sftp_fail(r); }

/* this side is as the comparison saw it; whole: a folder with all that it holds, too */
static SftpWhy as_seen(SftpConn *c, const char *path, const SyncSide *was, bool whole)
{
    SftpAttrs a;
    SyncSide now;
    SftpWhy why = side_stat(c, path, false, &a);
    if (side_absent(why)) return was->mode ? SFTP_CHANGED : SFTP_OK;
    if (why) return why;
    uint32_t type = a.mode & S_IFMT;
    if (!was->mode || type != (was->mode & S_IFMT)) return SFTP_CHANGED;
    if (type != S_IFDIR) return (type == S_IFREG && a.size != was->size) || a.mtime != was->mtime ? SFTP_CHANGED : SFTP_OK;
    if (!whole) return SFTP_OK;
    TaskShared s = *g_fs_progress;
    why = sync_measure(c, path, a, &now);
    g_fs_progress->total_files = s.total_files;                        /* counted before */
    g_fs_progress->total_bytes = s.total_bytes;
    return why ? why : now.files != was->files || now.size != was->size ? SFTP_CHANGED : SFTP_OK;
}

static SftpWhy copy(SftpTree *t, const SyncSide *from, bool replace)
{
    uint32_t type = from->mode & S_IFMT, kept = t->kept;
    fs_task_preset_conflict(replace ? CONFLICT_ACT_OVERWRITE : CONFLICT_ACT_SKIP);     /* SKIP: it came a moment ago */
    g_copy_had_skip = 0;
    SftpWhy why;
    if (type == S_IFLNK) why = sftp_copy_link(t, false);
    else if (t->from || t->to) why = sftp_copy_tree(t, (SftpAttrs){.size = from->size, .mode = from->mode, .mtime = from->mtime});
    else why = of(fs_copy_recursive(t->src, t->dst));
    return why ? why : t->kept != kept || g_copy_had_skip ? SFTP_CHANGED : SFTP_OK;
}

static SftpWhy erase(SftpTree *t, const SyncSide *s)
{
    static char trash[PATH_MAX], info[PATH_MAX];
    if (t->from) return sftp_delete_tree(t, (SftpAttrs){.mode = s->mode});
    return of(trash_move_file(t->src, (const char *const *)(void *)g_envp, trash, info));
}

static SftpWhy row(SftpTree *t, const SyncRow *r)
{
    int from = r->act == SYNC_DELETE ? r->kind == SYNC_RIGHT : r->act == SYNC_TO_LEFT;
    const SyncSide *s = &r->side[from], *d = &r->side[!from];
    t->from = g.c[from];
    t->to = g.c[!from];
    if (path_join(t->src, g.root[from], r->name, PATH_MAX) < 0 || path_join(t->dst, g.root[!from], r->name, PATH_MAX) < 0) return sftp_fail(-ENAMETOOLONG);
    fs_progress_begin(t->src);
    SftpWhy why = as_seen(t->from, t->src, s, r->act == SYNC_DELETE);
    if (!why) why = as_seen(t->to, t->dst, d, false);
    if (why) return why;
    return r->act == SYNC_DELETE ? erase(t, s) : copy(t, s, d->mode != 0);
}

/* folder/name as the panes and the journal write it: on a server with %XX */
static void address(char *out, const char *folder, const char *name)
{
    (void)str_copy(out, folder, PATH_MAX);
    if (!str_starts_with(folder, "sftp://")) {
        (void)path_join(out, folder, name, PATH_MAX);
        return;
    }
    static char part[1024];
    while (*name) {
        size_t n = 0;
        while (name[n] && name[n] != '/') n++;
        part[sftp_name_encode((const uint8_t *)name, n, part, sizeof part)] = 0;
        (void)path_join(out, out, part, PATH_MAX);
        name += n + (name[n] == '/');
    }
}

static void note(const TaskJob *job, const SyncRow *r, SftpWhy why, uint64_t bytes)
{
    static char l[PATH_MAX], rt[PATH_MAX];
    address(l, job->src_dir, r->name);
    address(rt, job->dst, r->name);
    int from = r->act == SYNC_DELETE ? r->kind == SYNC_RIGHT : r->act == SYNC_TO_LEFT;
    uint32_t op = r->act != SYNC_DELETE ? TASK_OP_COPY : g.c[from] ? TASK_OP_DELETE : TASK_OP_TRASH;
    intptr_t res = !why ? g_copy_meta_err : why == SFTP_CANCELLED ? -ECANCELED : why == SFTP_ERRNO ? -g_sftp_errno : why == SFTP_CHANGED ? -ESTALE : -EREMOTEIO;
    (void)ops_log_item(op, res, bytes, from ? rt : l, op == TASK_OP_COPY ? from ? l : rt : nullptr);   /* best effort */
}

SftpWhy sync_run(const TaskJob *job, SftpTree *t, SftpReport *rep)
{
    SyncPlan p;
    TaskShared *s = g_fs_progress;
    SftpWhy why = of(sync_plan_load((int)job->count, &p));
    if (why) return why;
    SyncCount sum = sync_count(&p);
    s->total_files = (uint64_t)sum.copy + sum.del;
    s->total_bytes = sum.bytes;
    s->phase = TASK_PHASE_RUN;
    g_measure_bytes = 1;
    g.c[0] = t->from;
    g.c[1] = t->to;
    (void)str_copy(g.root[0], t->src, PATH_MAX);
    (void)str_copy(g.root[1], t->dst, PATH_MAX);
    t->verify = g_copy_verify != nullptr;
    uint64_t files = 0, bytes = 0;
    bool flushed = true;
    for (uint32_t i = 0; i < 2 * p.head->rows && !why; i++) {
        const SyncRow *r = p.row[i % p.head->rows];
        if (r->act == SYNC_SKIP || (r->act == SYNC_DELETE) != (i >= p.head->rows)) continue;
        const SyncSide *from = &r->side[r->act == SYNC_DELETE ? r->kind == SYNC_RIGHT : r->act == SYNC_TO_LEFT];
        g_copy_meta_err = 0;
        uint32_t left = t->left;
        SftpWhy how = fs_progress_cancelled() ? SFTP_CANCELLED : row(t, r);
        note(job, r, how, how || r->act == SYNC_DELETE ? 0 : from->size);
        files += from->files;                                          /* exact again after every row */
        bytes += r->act == SYNC_DELETE ? 0 : from->size;
        s->done_files = files;
        s->done_bytes = bytes;
        if (sync_fatal(how)) why = how;
        else if (how == SFTP_CHANGED) rep->changed++;
        else if (how || t->left != left) rep->failed++;
        else if (r->act == SYNC_DELETE) rep->deleted += (uint32_t)from->files;
        else rep->copied += (uint32_t)from->files;
        if (how && !why && how != SFTP_CHANGED && !rep->line[0]) sftp_line(rep->line, sizeof rep->line, how, how == SFTP_ERRNO ? (uint64_t)g_sftp_errno : 0);
        if (!how && r->act != SYNC_DELETE && t->to && !t->to->can_flush) flushed = false;
    }
    sync_plan_free(&p);
    return why ? why : !flushed && !rep->line[0] ? SFTP_NO_FLUSH : SFTP_OK;
}
