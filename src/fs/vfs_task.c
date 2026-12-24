/* src/fs/vfs_task.c - copying, moving, deleting and the small changes when a provider package has one side or both (freestanding C23; src/fs/vfs_tree.h).
 *
 * The same rules as with a server (sftp_tree.c): a folder takes a folder in, a link is never followed into another folder, a move takes a source file
 * away as soon as its copy is there and the folder last, when it is empty. What a provider did not list in full is never deleted by a move. */
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "vfs_tree.h"

enum { DEPTH_MAX = 256 };

static VfsTree g_t;
static bool g_into;                        /* the last item went into the folder that dst is */

/* ---- the entries of the folder t->src, wherever it is ---- */

typedef struct Folder { VfsNames far; SideNames near; size_t at; } Folder;

static SftpWhy open_folder(VfsTree *t, Folder *f)
{
    *f = (Folder){};
    if (!t->from) return side_list(nullptr, t->src, &f->near);
    SftpWhy why = vfs_list(t->src, &f->far);
    t->left += !why && f->far.less;
    return why;
}

static void close_folder(Folder *f)
{
    mem_free(f->far.p);
    mem_free(f->near.p);
}

/* false at the end; e->name[0] 0: one that cannot be taken */
static bool next(const VfsTree *t, Folder *f, VfsEntry *e)
{
    if (t->from) return vfs_next(&f->far, &f->at, e);
    SftpAttrs a;
    const char *name = side_next(&f->near, &f->at, &a);
    *e = (VfsEntry){};
    if (name) (void)str_copy(e->name, name, sizeof e->name);
    return name != nullptr;
}

/* a name of the source as the target writes it */
static bool rename_for(const VfsTree *t, const char *name, char *out, size_t cap)
{
    if (t->from && !t->to) return vfs_decode(name, out, cap);
    if (!t->from && t->to) return sftp_name_encode((const uint8_t *)name, str_len(name), out, cap) != 0;
    return str_copy(out, name, cap) == str_len(name) && name[0];
}

static SftpWhy look_here(const char *path, VfsEntry *e)
{
    SftpAttrs a;
    SftpWhy why = side_stat(nullptr, path, false, &a);
    if (why) return why;
    e->size = a.size;
    e->mtime = a.mtime;
    e->mode = a.mode;
    return SFTP_OK;
}

/* ---- counting and copying ---- */

static SftpWhy scan(VfsTree *t, const VfsEntry *e, int depth)
{
    TaskShared *s = g_fs_progress;
    Folder f;
    VfsEntry in;
    if (depth >= DEPTH_MAX) return sftp_fail(-ENAMETOOLONG);
    s->total_files++;
    if ((e->mode & S_IFMT) == S_IFREG) s->total_bytes += e->size;
    if ((e->mode & S_IFMT) != S_IFDIR || e->link) return SFTP_OK;
    fs_progress_begin(t->src);
    uint32_t left = t->left;
    SftpWhy why = open_folder(t, &f);
    t->left = left;                                                    /* counted by the copy */
    while (!why && next(t, &f, &in)) {
        if (!in.name[0]) continue;
        size_t cut = side_down(t->src, in.name);
        if (!cut) why = sftp_fail(-ENAMETOOLONG);
        else if (!t->from) why = look_here(t->src, &in);
        if (!why) why = fs_progress_cancelled() ? SFTP_CANCELLED : scan(t, &in, depth + 1);
        if (cut) t->src[cut] = 0;
    }
    close_folder(&f);
    return why;
}

static SftpWhy copy(VfsTree *t, const VfsEntry *e, const VfsNames *there, int depth);

/* makes the folder t->dst, or finds it; inside: what it has, when a provider has it */
static SftpWhy enter(VfsTree *t, const VfsEntry *e, const VfsNames *there, VfsNames *inside, bool *made)
{
    VfsEntry old;
    SftpAttrs a;
    *inside = (VfsNames){};
    *made = false;
    if (t->to) {
        bool is = there && vfs_find(there, path_basename(t->dst), &old);
        if (is && (old.mode & S_IFMT) != S_IFDIR) return sftp_fail(-EEXIST);
        *made = !is;
        if (is) return vfs_list(t->dst, inside);
        return t->can & VFS_CAN_MKDIR ? vfs_call("MKDIR", t->dst, nullptr, nullptr) : sftp_fail(-EOPNOTSUPP);
    }
    SftpWhy why = side_mkdir(nullptr, t->dst, (e->mode & 0777) | 0700);
    *made = !why;
    if (!why || g_sftp_errno != EEXIST) return why;
    why = side_stat(nullptr, t->dst, false, &a);
    return why ? why : (a.mode & S_IFMT) == S_IFDIR ? SFTP_OK : sftp_fail(-EEXIST);
}

static SftpWhy copy_inside(VfsTree *t, const VfsNames *inside, int depth)
{
    Folder f;
    VfsEntry in;
    char name[256];
    SftpWhy why = open_folder(t, &f);
    while (!why && next(t, &f, &in)) {
        if (!in.name[0] || !rename_for(t, in.name, name, sizeof name)) {
            t->left++;
            continue;
        }
        size_t src = side_down(t->src, in.name), dst = side_down(t->dst, name);
        if (!src || !dst) why = sftp_fail(-ENAMETOOLONG);
        else if (!t->from) why = look_here(t->src, &in);
        if (!why) why = fs_progress_cancelled() ? SFTP_CANCELLED : copy(t, &in, inside, depth + 1);
        if (src) t->src[src] = 0;
        if (dst) t->dst[dst] = 0;
    }
    t->left += f.near.odd;
    close_folder(&f);
    return why;
}

/* uri is not there any more; the folders above it may have gone as well, and only the first that is left can tell */
static bool gone(const char *uri)
{
    static char p[PATH_MAX], up[PATH_MAX];
    VfsEntry e;
    (void)str_copy(p, uri, PATH_MAX);
    for (;;) {
        SftpWhy why = vfs_stat(p, &e);
        if (side_absent(why)) return true;
        if (why != SFTP_REFUSED || !pkg_vfs_parent_uri(p, up, PATH_MAX)) return false;
        (void)str_copy(p, up, PATH_MAX);
    }
}

static SftpWhy copy_folder(VfsTree *t, const VfsEntry *e, const VfsNames *there, int depth)
{
    VfsNames inside;
    bool made;
    uint32_t stay = t->left + t->kept;
    if (depth >= DEPTH_MAX) return sftp_fail(-ENAMETOOLONG);
    fs_progress_begin(t->src);
    SftpWhy why = enter(t, e, there, &inside, &made);
    bool unseen = !why && made && t->to && vfs_words()[0];             /* a storage without empty folders: this one comes with its first file */
    uint64_t files = g_fs_progress->done_files;
    if (!why) why = copy_inside(t, made ? nullptr : &inside, depth);
    mem_free(inside.p);
    if (why) return why;
    if (unseen && files == g_fs_progress->done_files && t->left + t->kept == stay) t->left++;
    if (made && !t->to && side_dress(nullptr, t->dst, (SftpAttrs){.mode = e->mode, .mtime = e->mtime}) != SFTP_OK && !g_copy_meta_err) g_copy_meta_err = EPERM;
    if (t->move && t->left + t->kept == stay) {
        why = t->from ? vfs_call("REMOVE", t->src, nullptr, nullptr) : side_remove(nullptr, t->src, true);
        if (why == SFTP_REFUSED || why == SFTP_ERRNO) {                /* something came into it meanwhile, or it went with its last file */
            if (!t->from || !gone(t->src)) t->left++;
            why = SFTP_OK;
        }
    }
    if (!why) fs_progress_item();
    return why;
}

static SftpWhy copy(VfsTree *t, const VfsEntry *e, const VfsNames *there, int depth)
{
    uint32_t kind = e->mode & S_IFMT;
    if (kind == S_IFREG) return vfs_copy_file(t, e, there);
    if (kind == S_IFDIR && !e->link) return copy_folder(t, e, there, depth);
    t->left++;                                                         /* a link to a folder, a link here, a device: no contents of their own */
    return SFTP_OK;
}

/* ---- one item of a job ---- */

/* both addresses belong to one host, container ...: the same up to the first / of the path */
static bool same_place(const char *a, const char *b)
{
    int slashes = 0;
    for (; *a && *a == *b; a++, b++)
        if (*a == '/' && ++slashes == 3) return true;
    return (!*a || *a == '/') && (!*b || *b == '/') && slashes == 2 + (*a == '/' && *b == '/');
}

/* where it goes: into the folder that job->dst is, or under that name; l: what is there */
static SftpWhy target(VfsTree *t, const TaskJob *job, const char *name, VfsNames *l)
{
    static char up[PATH_MAX];
    char plain[256];
    VfsEntry e;
    const char *last = path_basename(name);
    if (!rename_for(t, last, plain, sizeof plain)) return sftp_fail(-EINVAL);
    (void)str_copy(t->dst, job->dst, PATH_MAX);
    for (size_t n = str_len(t->dst); t->to && n > 1 && t->dst[n - 1] == '/' && t->dst[n - 2] != '/';) t->dst[--n] = 0;
    g_into = job->join_dst;
    if (!g_into) {
        SftpWhy why = t->to ? vfs_stat(t->dst, &e) : SFTP_OK;
        SftpAttrs a;
        if (!t->to && !(why = side_stat(nullptr, t->dst, true, &a))) e.mode = a.mode;
        if (why && !side_absent(why)) return why;
        g_into = !why && (e.mode & S_IFMT) == S_IFDIR;
    }
    if (g_into && !side_down(t->dst, plain)) return sftp_fail(-ENAMETOOLONG);
    if (!t->to) return SFTP_OK;
    (void)pkg_vfs_parent_uri(t->dst, up, PATH_MAX);
    return vfs_list(up, l);
}

static SftpWhy transfer(VfsTree *t, const TaskJob *job, const char *name, const VfsEntry *e)
{
    VfsNames there = {};
    VfsEntry old;
    SftpWhy why = target(t, job, name, &there);
    if (!why && t->from && t->to && path_is_same_or_descendant(t->src, t->dst)) why = sftp_fail(-FS_ERR_SAME);
    if (!why && t->move && t->from && t->to && t->can & VFS_CAN_RENAME && same_place(t->src, t->dst) && !vfs_find(&there, path_basename(t->dst), &old)) {
        fs_progress_begin(t->src);
        g_fs_progress->total_files++;
        why = vfs_call("RENAME", t->src, t->dst, nullptr);
        if (!why) fs_progress_item();
    } else if (!why) {
        g_fs_progress->phase = TASK_PHASE_SCAN;
        why = scan(t, e, 0);
        g_fs_progress->phase = TASK_PHASE_RUN;
        if (!why) why = copy(t, e, &there, 0);
    }
    mem_free(there.p);
    return why;
}

static SftpWhy item(VfsTree *t, const TaskJob *job, uint32_t op, const char *name)
{
    VfsEntry e;
    if (path_join(t->src, job->src_dir, name, PATH_MAX) < 0) return sftp_fail(-ENAMETOOLONG);
    if (op == TASK_OP_DELETE) {
        fs_progress_begin(t->src);
        SftpWhy why = vfs_call("REMOVE", t->src, "all", nullptr);
        if (!why) fs_progress_item();
        return why;
    }
    if (!t->from) {
        SftpWhy why = look_here(t->src, &e);
        e.link = false;
        return why ? why : transfer(t, job, name, &e);
    }
    static VfsNames src;                                               /* the folder of the pane: asked for once, all items are in it */
    static bool have;
    if (!have) {
        SftpWhy why = vfs_list(job->src_dir, &src);
        if (why) return why;
        have = true;
    }
    for (size_t at = 0; vfs_next(&src, &at, &e);)
        if (e.name[0] && !str_cmp(e.name, name)) return transfer(t, job, name, &e);
    /* results of a search have paths for names, no names of entries: what the listing says is all there is to know */
    for (const char *p = src.p, *end = p + src.len; p < end;) {
        const char *eol = p, *n = name;
        while (eol < end && *eol != '\n') eol++;
        const char *q = p;
        while (*n && q < eol && *q == *n) q++, n++;
        if (!*n && q < eol && *q == '\t') {
            const VfsNames one = {(char *)(uintptr_t)(q - 1), (size_t)(eol - q) + 1, false};      /* a name of one byte, and the rest of the line */
            size_t at = 0;
            if (vfs_next(&one, &at, &e)) return transfer(t, job, name, &e);
        }
        p = eol + 1;
    }
    return sftp_fail(-ENOENT);
}

static intptr_t result_of(SftpWhy why) { return !why ? g_copy_meta_err : why == SFTP_CANCELLED ? -ECANCELED : why == SFTP_ERRNO ? -g_sftp_errno : -EREMOTEIO; }

static void note(const TaskJob *job, uint32_t op, const char *name, intptr_t result, uint64_t bytes)
{
    static char src[PATH_MAX], dst[PATH_MAX];
    if (path_join(src, job->src_dir, name, PATH_MAX) < 0) (void)str_copy(src, job->src_dir, PATH_MAX);
    if (!g_into || path_join(dst, job->dst, path_basename(name), PATH_MAX) < 0) (void)str_copy(dst, job->dst, PATH_MAX);
    (void)ops_log_item(op, result, bytes, src, op == TASK_OP_DELETE ? nullptr : dst);   /* best effort */
}

static SftpWhy items(const TaskJob *job, uint32_t op, TaskShared *shm)
{
    VfsTree *t = &g_t;
    *t = (VfsTree){.from = vfs_uri(job->src_dir), .to = op != TASK_OP_DELETE && vfs_uri(job->dst), .move = op == TASK_OP_MOVE};
    if (str_starts_with(job->src_dir, "sftp://") || (op != TASK_OP_DELETE && str_starts_with(job->dst, "sftp://"))) return sftp_fail(-EOPNOTSUPP);
    t->verify = t->move || g_copy_verify;
    t->can = t->to ? vfs_caps((char **)(uintptr_t)g_envp, job->dst) : 0;
    if (op == TASK_OP_DELETE) shm->total_files = job->count;
    shm->phase = TASK_PHASE_RUN;
    SftpWhy why = SFTP_OK;
    const char *name = job->names;
    for (uint32_t i = 0; i < job->count && !why; i++, name += str_len(name) + 1) {
        uint64_t before = shm->done_bytes;
        g_copy_meta_err = 0;
        why = fs_progress_cancelled() ? SFTP_CANCELLED : item(t, job, op, name);
        note(job, op, name, result_of(why), shm->done_bytes - before);
    }
    shm->skipped = t->left;
    return why;
}

static SftpWhy new_file(const char *uri)
{
    char empty[PATH_MAX];
    if (tmp_make_path("vfs_new", "", empty, PATH_MAX) < 0) return sftp_fail(-ENOSPC);
    SftpWhy why = os_fchmodat(AT_FDCWD, empty, 0644) < 0 ? sftp_fail(-EPERM) : vfs_call("WRITE", uri, empty, "new");
    (void)os_unlinkat(AT_FDCWD, empty, 0);
    return why;
}

SftpWhy vfs_task(const TaskJob *job, uint32_t op, TaskShared *shm)
{
    vfs_begin((char **)(uintptr_t)g_envp);
    switch (op) {
    case SFTP_OP_MKDIR: {
        SftpWhy why = vfs_call("MKDIR", job->src_dir, nullptr, nullptr);
        return !why && vfs_words()[0] ? SFTP_REFUSED : why;             /* it will not be seen: say why */
    }
    case SFTP_OP_NEWFILE: return new_file(job->src_dir);
    case SFTP_OP_RENAME: return same_place(job->src_dir, job->dst) ? vfs_call("RENAME", job->src_dir, job->dst, nullptr) : sftp_fail(-EXDEV);
    case SFTP_OP_SAVE: return vfs_save_file(job->src_dir, job->dst, job->names_len && job->names[0] ? job->names : nullptr);
    case TASK_OP_COPY: case TASK_OP_MOVE: case TASK_OP_DELETE: return items(job, op, shm);
    default: return sftp_fail(-EOPNOTSUPP);
    }
}
