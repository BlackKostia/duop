/* src/fs/sftp_task.c - a job of the background worker with a server on one side or on both (freestanding C23; include/duop_sftp.h).
 *
 * The worker is a process of its own that only this job runs in. It says more than a number when it fails: a line for sftp_say on a page that it shares
 * with the interface. What it needs from there (the page, the environment of ssh) is made before, by sftp_task_prepare. */
#include "duop_fs.h"
#include "duop_lane.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "sftp_tree.h"
#include "vfs_tree.h"

static SftpReport *g_reports[TASK_LANES];  /* a page for each worker that may run at once */
#define g_report g_reports[task_lane()]
static char **g_env;
static SftpConn g_conns[2];
static SftpUri g_from, g_to;
static SftpTree g_tree;
static bool g_into;                        /* the last item went into the folder that dst is */

const SftpReport *sftp_task_prepare(char **envp)
{
    if (!g_report) {
        intptr_t m = os_mmap(nullptr, sizeof *g_report, PROT_RW, MAP_SHARED_ANON, -1, 0);
        if (m < 0 && m >= -4095) return nullptr;
        g_report = (SftpReport *)m;
    }
    g_env = sftp_env(envp);
    (void)tmp_ensure_dir(nullptr, 0);                                  /* before the fork: a worker with a folder of its own would leave it behind */
    g_task_remote_hook = sftp_task_run;
    return g_report;
}

static bool cancelled(void) { return fs_progress_cancelled(); }

static bool same_place(const SftpUri *a, const SftpUri *b) { return !str_cmp(a->user, b->user) && !str_cmp(a->host, b->host) && !str_cmp(a->port, b->port); }

/* the side of an address: *conn stays NULL for a path of this computer */
static SftpWhy enter(const char *address, SftpUri *uri, int side, SftpConn **conn)
{
    *conn = nullptr;
    if (!str_starts_with(address, "sftp://")) {
        (void)str_copy(uri->path, address, PATH_MAX);
        return SFTP_OK;
    }
    if (!sftp_uri_parse(address, uri) || !uri->host[0]) return SFTP_ADDRESS;
    if (side && g_tree.from && same_place(&g_from, uri)) {
        *conn = g_tree.from;
        return SFTP_OK;
    }
    SftpConn *c = &g_conns[side];
    c->stop = cancelled;
    g_report->side = (uint32_t)side;
    SftpWhy why = sftp_connect(c, uri, g_env);
    if (!why) *conn = c;
    return why;
}

/* folder/name, where the name of an address is written as one: a % may stand for a byte. On this computer name may be a path below folder (search
 * results). `raw` gives the name as it is */
static SftpWhy at(char *out, const char *folder, const char *name, bool encoded, char *raw)
{
    static SftpUri u;
    char *text = g_tree.last;
    if (encoded) {
        (void)str_copy(text, "sftp://x/", PATH_MAX);
        if (str_cat(text, name, PATH_MAX) >= PATH_MAX - 1 || !sftp_uri_parse(text, &u)) return sftp_fail(-ENAMETOOLONG);
        name = u.path + 1;
    }
    const char *last = path_basename(name);
    if (!last[0] || !str_cmp(last, ".") || !str_cmp(last, "..") || (encoded && last != name)) return sftp_fail(-EINVAL);
    if (raw && str_copy(raw, last, 256) != str_len(last)) return sftp_fail(-ENAMETOOLONG);
    return path_join(out, folder, name, PATH_MAX) < 0 ? sftp_fail(-ENAMETOOLONG) : SFTP_OK;
}

/* src and dst on one server are the same thing, or dst lies in src */
static SftpWhy not_into_itself(SftpTree *t)
{
    static char a[PATH_MAX], b[PATH_MAX];
    char *folder = t->last;
    const char *name[2] = {path_basename(t->src), path_basename(t->dst)};
    path_dirname(t->src, folder, PATH_MAX);
    SftpWhy why = sftp_name_of(t->from, SSH_FXP_REALPATH, folder, a, sizeof a);
    if (why) return why;
    path_dirname(t->dst, folder, PATH_MAX);
    why = sftp_name_of(t->from, SSH_FXP_REALPATH, folder, b, sizeof b);
    if (why) return why;
    if (path_join(a, a, name[0], PATH_MAX) < 0 || path_join(b, b, name[1], PATH_MAX) < 0) return sftp_fail(-ENAMETOOLONG);
    return path_is_same_or_descendant(a, b) ? sftp_fail(-FS_ERR_SAME) : SFTP_OK;
}

/* on the same server a move is a new name, when nothing is in the way and the server can do it */
static bool renamed(SftpTree *t)
{
    SftpAttrs a;
    if (!t->move || t->from != t->to || !side_absent(side_stat(t->to, t->dst, false, &a))) return false;
    if (sftp_do(t->from, SSH_FXP_RENAME, t->src, t->dst) != SFTP_OK) return false;
    fs_progress_item();
    return true;
}

static SftpWhy item(const TaskJob *job, uint32_t op, const char *name)
{
    SftpTree *t = &g_tree;
    char raw[256];
    SftpAttrs a;
    SftpWhy why = at(t->src, g_from.path, name, t->from != nullptr, raw);
    if (why) return why;
    if (op != TASK_OP_DELETE) {
        bool into = job->join_dst;
        if (!into) {                                                   /* one entry: into the folder that dst is, or under the name dst */
            why = side_stat(t->to, g_to.path, true, &a);
            if (why && !side_absent(why)) return why;
            into = !why && (a.mode & S_IFMT) == S_IFDIR;
        }
        g_into = into;
        if (into) why = at(t->dst, g_to.path, raw, false, nullptr);
        else why = SFTP_OK, (void)str_copy(t->dst, g_to.path, PATH_MAX);
        if (!why && t->from == t->to) why = not_into_itself(t);
        if (why) return why;
        if (renamed(t)) return SFTP_OK;
    }
    why = side_stat(t->from, t->src, false, &a);
    if (why) return why;
    g_fs_progress->phase = TASK_PHASE_SCAN;
    why = sftp_scan_tree(t, a);
    g_fs_progress->phase = TASK_PHASE_RUN;
    if (why) return why;
    return op == TASK_OP_DELETE ? sftp_delete_tree(t, a) : sftp_copy_tree(t, a);
}

/* the journal has the addresses as the panes show them */
static void note(const TaskJob *job, uint32_t op, const char *name, intptr_t result, uint64_t bytes)
{
    static char src[PATH_MAX], dst[PATH_MAX];
    if (path_join(src, job->src_dir, name, PATH_MAX) < 0) (void)str_copy(src, job->src_dir, PATH_MAX);
    if (!g_into || path_join(dst, job->dst, name, PATH_MAX) < 0) (void)str_copy(dst, job->dst, PATH_MAX);
    (void)ops_log_item(op, result, bytes, src, op == TASK_OP_DELETE ? nullptr : dst);   /* best effort */
}

static intptr_t result_of(SftpWhy why) { return !why ? 0 : why == SFTP_CANCELLED ? -ECANCELED : why == SFTP_ERRNO ? -g_sftp_errno : -EREMOTEIO; }

static SftpWhy items(const TaskJob *job, uint32_t op, TaskShared *shm)
{
    SftpTree *t = &g_tree;
    SftpWhy why = enter(job->src_dir, &g_from, 0, &t->from);
    if (!why && op != TASK_OP_DELETE) why = enter(job->dst, &g_to, 1, &t->to);
    if (why) return why;
    t->move = op == TASK_OP_MOVE;
    t->verify = t->move || g_copy_verify;
    g_measure_bytes = op != TASK_OP_DELETE;
    const char *name = job->names;
    for (uint32_t i = 0; i < job->count && !why; i++, name += str_len(name) + 1) {
        uint64_t before = shm->done_bytes;
        g_copy_meta_err = 0;
        why = fs_progress_cancelled() ? SFTP_CANCELLED : item(job, op, name);
        note(job, op, name, why ? result_of(why) : g_copy_meta_err, shm->done_bytes - before);
    }
    shm->skipped = t->left;
    return why ? why : t->to && !t->to->can_flush ? SFTP_NO_FLUSH : SFTP_OK;
}

/* mkdir, a new empty file, an edited one, another name, rights: src_dir is the address */
static SftpWhy single(const TaskJob *job, uint32_t op)
{
    SftpConn *c;
    SftpWhy why = enter(job->src_dir, &g_from, 0, &c);
    if (why || !c) return why ? why : SFTP_ADDRESS;
    const char *path = g_from.path;
    if (op == SFTP_OP_MKDIR) {
        why = sftp_mkdir(c, path, 0755);
    } else if (op == SFTP_OP_NEWFILE) {
        SftpHandle h;
        why = sftp_open(c, SSH_FXP_OPEN, path, SFTP_NEW, &h);
        if (!why) why = sftp_set(c, path, SFTP_HAS_MODE, 0644, 0, 0);
    } else if (op == SFTP_OP_SAVE) {
        g_tree.to = c;
        (void)str_copy(g_tree.src, job->dst, PATH_MAX);
        (void)str_copy(g_tree.dst, path, PATH_MAX);
        return sftp_save_file(&g_tree, job->names_len && job->names[0] ? job->names : nullptr);
    } else if (op == SFTP_OP_RENAME) {
        if (!sftp_uri_parse(job->dst, &g_to) || !same_place(&g_from, &g_to)) return SFTP_ADDRESS;
        return side_commit(c, path, g_to.path, false);
    } else {
        SftpRights r;
        mem_copy(&r, job->dst, sizeof r);
        why = r.own ? sftp_set(c, path, SFTP_HAS_IDS, r.uid, r.gid, 0) : SFTP_OK;      /* first: a new owner takes the special bits away */
        return why ? why : sftp_set(c, path, SFTP_HAS_MODE, r.mode & 07777, 0, 0);
    }
    if (why != SFTP_REFUSED) return why;
    char said[sizeof c->said];
    (void)str_copy(said, c->said, sizeof said);
    SftpAttrs a;
    if (sftp_stat(c, path, false, &a) == SFTP_OK) return sftp_fail(-EEXIST);
    (void)str_copy(c->said, said, sizeof c->said);
    return SFTP_REFUSED;
}

/* two folders side by side */
static SftpWhy sides(const TaskJob *job, uint32_t op)
{
    SftpTree *t = &g_tree;
    SftpWhy why = enter(job->src_dir, &g_from, 0, &t->from);
    if (!why) why = enter(job->dst, &g_to, 1, &t->to);
    (void)str_copy(t->src, g_from.path, PATH_MAX);
    (void)str_copy(t->dst, g_to.path, PATH_MAX);
    if (!why) why = sync_root(t->from, t->src);
    if (!why) why = sync_root(t->to, t->dst);
    if (why) return why;
    if (t->from == t->to && (path_is_same_or_descendant(t->src, t->dst) || path_is_same_or_descendant(t->dst, t->src))) return sftp_fail(-FS_ERR_SAME);
    return op == SFTP_OP_COMPARE ? sync_compare(job, t) : sync_run(job, t, g_report);
}

intptr_t sftp_task_run(const TaskJob *job, TaskShared *shm)
{
    if (!g_report) return -ENOSYS;
    uint32_t op = job->op - TASK_OP_SFTP;
    *g_report = (SftpReport){};
    if (vfs_uri(job->src_dir) || (op <= TASK_OP_MOVE && vfs_uri(job->dst))) {      /* a provider package */
        SftpWhy why = vfs_task(job, op, shm);
        if (why == SFTP_REFUSED) {
            (void)str_copy(g_report->line, "vfs:", sizeof g_report->line);
            (void)str_cat(g_report->line, vfs_words(), sizeof g_report->line);
        } else if (why && why != SFTP_CANCELLED && why != SFTP_ERRNO) {
            sftp_line(g_report->line, sizeof g_report->line, why, 0);
        }
        return result_of(why);
    }
    SftpWhy why = op <= TASK_OP_DELETE ? items(job, op, shm) : op >= SFTP_OP_COMPARE ? sides(job, op) : single(job, op);
    if (why && why != SFTP_CANCELLED && why != SFTP_ERRNO) sftp_line(g_report->line, sizeof g_report->line, why, 0);
    return why == SFTP_NO_FLUSH || why == SFTP_OWNER ? 0 : result_of(why);
}
