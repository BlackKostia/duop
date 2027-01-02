/* src/fs/archive_vfs.c - an archive shown as a virtual folder of a pane, and single members extracted to temp files (freestanding C23).
 *
 * Entering an archive maps it (arc_source.c), indexes it once (arc_tar.c / arc_zip.c into an ArcIndex, sorted) and lists one level of
 * v->sub at a time: the children of a folder are found by binary search, so a folder of a million members opens as fast as a small
 * one. ".." walks up and finally back to the real directory. Parsing and extraction run under the fault guard: a corrupt or
 * shrinking archive can never take the UI down. There is no limit on the size of the archive, of a member or on their number.
 *
 * A member whose name says "archive" (a .tar.gz in a .zip, data.tar.xz of a .deb) opens as a nested archive: it is extracted into a folder of
 * its own in the private temp folder under its own name - a real file, so the worker can open it for F5 / unpack - and shown over the outer
 * archive, whose context stays; ".." at its root returns to the outer archive on the member. ARC_NEST_MAX levels at most; the files of a
 * nested archive go with its context, and whatever is still open when the program quits goes with arc_nest_cleanup_all (App_task_shutdown).
 *
 * The index of a compressed archive is kept in the cache (arc_cache.c) after it was entered; entering it again with the cache intact maps only the packed file
 * (a lazy source) and lists at once. A member of a lazy archive that lies past arc_lazy_budget answers ARC_ENTER_NEED_DATA (nested) or -EFBIG (extraction):
 * the app then unpacks the archive in the worker (arc_materialize_begin, arc_open_bg.c). */
#include "duop_arcbox.h"
#include "duop_arccache.h"
#include "duop_arcvfs.h"
#include "duop_pal.h"
#include "duop_stack.h"
#include "duop_string.h"
#include "duop_sys.h"

enum { VFS_IFCHR = 0020000 };                                          /* a whiteout of a container layer is shown the way overlayfs stores it: a character device */
#define ARC_NEST_MAX 2                                                 /* archives inside archives inside a real file */
#define NEST_TRACK 64                                                  /* nested archives open at once (two panes, their tabs) */

static uint32_t g_nest_seq;
static ArcVfs *g_nest_open[NEST_TRACK];                                /* the nested contexts alive: their files go at quit */

static ArcVfs *vfs_of(const DirModel *m) { return (ArcVfs *)m->arc_ctx; }

const char *arc_vfs_sub(const DirModel *m) { return vfs_of(m)->sub; }

const char *arc_vfs_orig(const DirModel *m) { return vfs_of(m)->orig; }

/* the archive file the pane is in at the top of its chain (a nested archive belongs to the real file it came out of), and whether it is nested */
const char *arc_vfs_file(const DirModel *m, bool *nested)
{
    const ArcVfs *v = vfs_of(m);
    *nested = v->parent != nullptr;
    while (v->parent) v = v->parent;
    return v->file;
}

typedef struct {
    DirModel *m;
    const ArcVfs *v;
    char *name, *key;               /* PATH_MAX scratch each */
} Pop;

/* one child of the folder: a file or folder row (a folder whose name is also a file is not listed twice: the file wins) */
static int populate_cb(void *ctx, const char *comp, size_t clen, bool is_dir, const ArcItem *it)
{
    Pop *p = ctx;
    if (clen >= PATH_MAX) return 0;
    __builtin_memcpy(p->name, comp, clen);
    p->name[clen] = 0;
    if (is_dir) {
        (void)str_copy(p->key, p->v->sub, PATH_MAX);
        (void)str_cat(p->key, p->name, PATH_MAX);
        if (arc_idx_find(&p->v->idx, p->key) && is_dir) return 0;
    }
    FileStat st = {0};
    if (is_dir) {
        st.mode = S_IFDIR | 0755;
        if (it) st.mtime = it->mtime;
    } else {
        bool link = it->flags & ARC_F_SYMLINK;
        st.mode = (link ? S_IFLNK : (it->flags & ARC_F_WHITEOUT) ? VFS_IFCHR : S_IFREG) | (it->mode ? (it->mode & 0777) : 0644);
        st.size = (int64_t)it->size;
        st.mtime = it->mtime;
    }
    return ds_append_child(p->m, p->name, &st) < 0 ? -ENOMEM : 0;
}

/* the listing of v->sub; filter and sort */
void arc_populate(DirModel *m)
{
    ArcVfs *v = vfs_of(m);
    DirModel_cancel_load(m);
    m->raw_count = m->count = m->name_used = m->total_bytes = 0;
    m->dir_count = m->file_count = 0;
    m->virtual_mode = 2;
    m->stats_complete = 1;
    (void)str_copy(m->path, v->file, PATH_MAX);
    (void)ds_append_parent(m);
    char *scratch = mem_alloc(2 * PATH_MAX);
    if (scratch) {
        Pop p = {m, v, scratch, scratch + PATH_MAX};
        (void)arc_idx_list(&v->idx, v->sub, populate_cb, &p);
        mem_free(scratch);
    }
    DirModel_apply_filter(m);
    DirModel_sort(m);
}

/* the extracted file of a nested archive and its folder (path: PATH_MAX scratch for the folder) */
static void nest_unlink(const char *file, char *dir)
{
    (void)os_unlinkat(AT_FDCWD, file, 0);                               /* fault-checked: best effort, a temp file */
    path_dirname(file, dir, PATH_MAX);
    (void)os_unlinkat(AT_FDCWD, dir, AT_REMOVEDIR);                     /* fault-checked: best effort, its own folder */
}

static void nest_track(ArcVfs *v, bool add)
{
    for (int i = 0; i < NEST_TRACK; i++)
        if (g_nest_open[i] == (add ? nullptr : v)) {
            g_nest_open[i] = add ? v : nullptr;
            return;
        }
}

static void vfs_release(ArcVfs *v)
{
    arc_idx_free(&v->idx);
    arc_source_close(&v->src);
    if (v->nested) {
        nest_track(v, false);
        nest_unlink(v->file, v->sub);                                   /* sub: scratch now */
    }
    mem_free(v);
}

/* quitting: the files of every nested archive still open (a pane left inside one, or one abandoned by a jump elsewhere) */
void arc_nest_cleanup_all(void)
{
    for (int i = 0; i < NEST_TRACK; i++) {
        ArcVfs *v = g_nest_open[i];
        g_nest_open[i] = nullptr;
        if (v) nest_unlink(v->file, v->sub);
    }
}

void arc_nest_forget(void) { mem_zero(g_nest_open, sizeof g_nest_open); }

/* the archive of the pane and every archive it is nested in */
void arc_free_ctx(DirModel *m)
{
    ArcVfs *v = vfs_of(m);
    m->arc_ctx = nullptr;
    while (v) {
        ArcVfs *outer = v->parent;
        vfs_release(v);
        v = outer;
    }
}

/* ".." at the root of a nested archive: the outer archive again, the cursor on the member */
static int nest_leave(DirModel *m, ArcVfs *v)
{
    char *name = mem_alloc(PATH_MAX);
    if (!name) return 0;
    (void)str_copy(name, path_basename(v->file), PATH_MAX);
    m->arc_ctx = v->parent;
    vfs_release(v);
    arc_populate(m);
    intptr_t cur = DirModel_find_by_name(m, name);
    mem_free(name);
    return (int32_t)cur >= 0 ? (int)cur : 0;
}

/* ".." inside an archive: one folder up, or out of the archive (the cursor lands on the archive file) */
int arc_nav_up_model(DirModel *m)
{
    if (m->virtual_mode != 2) return -1;
    ArcVfs *v = vfs_of(m);
    size_t n = str_len(v->sub);
    if (n) {
        size_t i = n - 1;
        while (i && v->sub[i - 1] != '/') i--;
        v->sub[i] = 0;                                                  /* "a/b/" -> "a/", "a/" -> "" */
        arc_populate(m);
        return 0;
    }
    if (v->parent) return nest_leave(m, v);
    char *mem = mem_alloc(2 * PATH_MAX);                               /* the directory and the archive name outlive the context */
    if (!mem) return 0;
    (void)str_copy(mem, v->orig, PATH_MAX);
    (void)str_copy(mem + PATH_MAX, path_basename(v->file), PATH_MAX);
    m->virtual_mode = 0;
    arc_free_ctx(m);
    (void)DirModel_chdir(m, mem);
    intptr_t cur = DirModel_find_by_name(m, mem + PATH_MAX);
    mem_free(mem);
    return (int32_t)cur >= 0 ? (int)cur : 0;
}

/* out of the archive (and every archive it is nested in) to the real folder, the cursor on the archive file: the cursor, -1 when not in one */
int arc_leave_model(DirModel *m)
{
    if (m->virtual_mode != 2) return -1;
    while (vfs_of(m)->parent) (void)nest_leave(m, vfs_of(m));
    vfs_of(m)->sub[0] = 0;
    return arc_nav_up_model(m);
}

/* the pane shows folder sub of its archive again ("a/b/"), when the archive still has it: true when it moved */
bool arc_vfs_goto(DirModel *m, const char *sub)
{
    if (m->virtual_mode != 2 || !sub[0] || str_len(sub) >= PATH_MAX) return false;
    ArcVfs *v = vfs_of(m);
    uint32_t pos = arc_idx_lower(&v->idx, sub);
    if (pos >= v->idx.unique || !str_starts_with(arc_item_name(&v->idx, &v->idx.items[v->idx.order[pos]]), sub)) return false;
    (void)str_copy(v->sub, sub, PATH_MAX);
    arc_populate(m);
    return true;
}

/* indexes v->src (the fault guard around the parsers) and makes v the archive of m's pane: 1, 3 (damaged), or 4 / 5 with v freed */
int arc_vfs_enter(DirModel *m, ArcVfs *v, const char *path)
{
    arc_idx_init(&v->idx);
    TryFrame f;
    volatile int rc = -EIO;
    if (os_try_begin(&f) == 0) {                                       /* a fault while indexing: the archive is dropped */
        rc = arc_parse_source(&v->src, path, &v->idx, &v->info);
        os_try_end(&f);
    }
    if (rc == 0) rc = arc_idx_finish(&v->idx);
    if (rc != 0) {
        arc_idx_free(&v->idx);
        arc_source_close(&v->src);
        mem_free(v);
        return rc == -EFBIG ? 5 : 4;
    }
    (void)str_copy(v->orig, m->path, PATH_MAX);
    (void)str_copy(v->file, path, PATH_MAX);
    m->arc_ctx = v;
    if (!v->nested) (void)arc_cache_store(path, &v->src, &v->idx, &v->info);   /* best effort: the next Enter lists at once */
    arc_populate(m);
    return v->info.damaged ? 3 : 1;
}

/* the archive at path (of ARC_* type) entered from its cached index with a lazy source: 1 / 3 (damaged) entered, 0 when there is no usable cache */
int arc_vfs_enter_cached(DirModel *m, const char *path, int type)
{
    ArcVfs *v = mem_alloc(sizeof *v);
    if (!v) return 0;
    mem_zero(v, sizeof *v);
    arc_idx_init(&v->idx);
    if (arc_cache_load(path, type, &v->src, &v->idx, &v->info) != 1) {
        mem_free(v);
        return 0;
    }
    arc_free_ctx(m);
    (void)str_copy(v->orig, m->path, PATH_MAX);
    (void)str_copy(v->file, path, PATH_MAX);
    m->arc_ctx = v;
    arc_populate(m);
    return v->info.damaged ? 3 : 1;
}

/* enters the archive `name` of the folder shown: 1 / 3 (damaged) entered, 0 not an archive, 4 unreadable, 5 too large, 6 a format not supported yet */
static int arc_open(DirModel *m, const char *name)
{
    char *path = mem_alloc(PATH_MAX);
    if (!path || path_join(path, m->virtual_mode == DM_STACK && name[0] == '/' ? "/" : m->path, name, PATH_MAX) < 0) {             /* path-checked */
        mem_free(path);
        return 4;
    }
    int type = arc_detect_file(path);                                        /* by contents; the name decides where they say nothing */
    if (type <= 0 || type == ARC_UNSUPPORTED) {
        mem_free(path);
        return type ? 6 : 0;
    }
    int c = arc_vfs_enter_cached(m, path, type);                              /* entered before: the cached index, nothing unpacked */
    if (c) {
        mem_free(path);
        return c;
    }
    arc_free_ctx(m);
    ArcVfs *v = mem_alloc(sizeof *v);
    if (!v) { mem_free(path); return 4; }
    mem_zero(v, sizeof *v);
    int rc = arc_source_open(&v->src, path, type);
    if (rc != 0) {
        mem_free(v);
        mem_free(path);
        return arc_open_code(rc);
    }
    rc = arc_vfs_enter(m, v, path);
    mem_free(path);
    return rc;
}

int arc_open_code(intptr_t r) { return r == -EFBIG ? 5 : r == -ENOKEY ? ARC_ENTER_LOCKED : r == -EKEYREJECTED ? ARC_ENTER_WRONG_KEY : 4; }

/* a new folder of its own in the private temp folder (dir) and the member `it` of v extracted into it as `name` (path): 0, or 4 */
static int nest_extract(const ArcVfs *v, const ArcItem *it, const char *name, char *dir, char *path)
{
    if (tmp_ensure_dir(dir, PATH_MAX) < 0) return 4;
    size_t n = str_len(dir);
    intptr_t r = -EEXIST;
    for (int tries = 0; tries < 16 && r == -EEXIST; tries++) {
        char tail[48] = "/nest";
        size_t k = 5 + u64_to_dec((uint64_t)os_getpid(), tail + 5);
        tail[k++] = '-';
        (void)u64_to_dec(++g_nest_seq, tail + k);
        if (n + str_len(tail) >= PATH_MAX) return 4;
        (void)str_copy(dir + n, tail, PATH_MAX - n);
        r = os_mkdirat(AT_FDCWD, dir, 0700);
    }
    if (r < 0 || path_join(path, dir, name, PATH_MAX) < 0) {
        if (r >= 0) (void)os_unlinkat(AT_FDCWD, dir, AT_REMOVEDIR);    /* fault-checked: our own empty folder */
        return 4;
    }
    intptr_t fd = os_openat(AT_FDCWD, path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    volatile intptr_t rc = fd < 0 ? fd : -EIO;
    TryFrame f;
    if (fd >= 0 && os_try_begin(&f) == 0) {                             /* the outer archive may shrink under its mapping */
        rc = arc_extract_item(&v->src, it, (int)fd);
        os_try_end(&f);
    }
    arc_box_end(nullptr);                                               /* a password given later has to reach the next one */
    if (fd >= 0 && os_close((int)fd) < 0 && !rc) rc = -EIO;
    if (rc) nest_unlink(path, dir);
    return !rc ? 0 : rc == -EFBIG ? (arc_source_grows(&v->src) ? ARC_ENTER_NEED_DATA : 4) : arc_open_code(rc);   /* a lazy outer archive: unpack it first */
}

/* Enter on a member: a nested archive when its name says so - 1 / 3 entered, 0 not an archive or too deep (shown as a file), 4 unreadable,
 * 5 too large, 6 a format not supported yet. The outer folder stays as it was when the member cannot be opened. */
static int nest_enter(DirModel *m, const FileEntry *ent)
{
    ArcVfs *outer = vfs_of(m);
    const char *name = DirModel_entry_name(m, ent);
    int depth = 0;
    for (const ArcVfs *p = outer; p->parent; p = p->parent) depth++;
    if (depth >= ARC_NEST_MAX || arc_type_by_name(name) <= 0) return 0;
    char *buf = mem_alloc(3 * PATH_MAX);
    if (!buf) return 4;
    char *key = buf, *dir = buf + PATH_MAX, *path = buf + 2 * PATH_MAX;
    (void)str_copy(key, outer->sub, PATH_MAX);
    (void)str_cat(key, name, PATH_MAX);
    const ArcItem *it = arc_idx_find(&outer->idx, key);
    int rc = !it ? 4 : it->size > ARC_OPEN_TGZ_MAX ? 5 : nest_extract(outer, it, name, dir, path);
    bool made = !rc;                                                    /* the extracted file and its folder exist */
    int type = rc ? 0 : arc_detect_file(path);
    ArcVfs *v = nullptr;
    if (!rc && (type <= 0 || type == ARC_UNSUPPORTED)) rc = type == ARC_UNSUPPORTED ? 6 : -1;
    if (!rc) v = mem_alloc(sizeof *v);
    if (!rc && !v) rc = 4;
    if (!rc && v) {
        mem_zero(v, sizeof *v);
        int s = arc_source_open(&v->src, path, type);
        if (s) {
            mem_free(v);
            rc = arc_open_code(s);
        }
    }
    if (!rc) {
        m->arc_ctx = nullptr;                                           /* arc_vfs_enter makes v the pane's archive, or frees it */
        v->parent = outer;
        v->nested = true;
        rc = arc_vfs_enter(m, v, path);
        if (rc == 1 || rc == 3) {
            (void)str_copy(v->orig, outer->orig, PATH_MAX);           /* unpack destinations stay relative to the real folder */
            nest_track(v, true);
        } else {
            m->arc_ctx = outer;
        }
    }
    if (made && rc != 1 && rc != 3) nest_unlink(path, dir);
    mem_free(buf);
    return rc < 0 ? 0 : rc;
}

int arc_enter_model(DirModel *m, const FileEntry *ent)
{
    if (!ent) return 0;
    const char *name = DirModel_entry_name(m, ent);
    if (m->virtual_mode != 2) {
        if (ent->flags & FE_IS_DIR) return 0;
        return arc_open(m, name);
    }
    if (ent->flags & FE_IS_PARENT) return 2;
    if (!(ent->flags & FE_IS_DIR)) return nest_enter(m, ent);
    ArcVfs *v = vfs_of(m);                                              /* one folder deeper */
    size_t n = str_len(v->sub);
    if (n + str_len(name) + 2 > PATH_MAX) return 0;
    (void)str_cat(v->sub, name, PATH_MAX);
    n = str_len(v->sub);
    v->sub[n] = '/';
    v->sub[n + 1] = 0;
    arc_populate(m);
    return 1;
}

/* the member shown as `ent` into a new temp file (its path in out_tmp_path): 0, or -errno (the temp file is removed) */
intptr_t arc_extract_entry(DirModel *m, const FileEntry *ent, char *out_tmp_path)
{
    if (m->virtual_mode != 2 || !ent || (ent->flags & FE_IS_DIR)) return -EINVAL;
    const ArcVfs *v = vfs_of(m);
    char *key = mem_alloc(PATH_MAX);
    if (!key) return -ENOMEM;
    (void)str_copy(key, v->sub, PATH_MAX);
    (void)str_cat(key, DirModel_entry_name(m, ent), PATH_MAX);
    const ArcItem *it = arc_idx_find(&v->idx, key);
    mem_free(key);
    if (!it) return -ENOENT;
    volatile intptr_t rc = -EIO;
    intptr_t fd = tmp_open_unique("arc_view", ".tmp", out_tmp_path, PATH_MAX);
    if (os_is_err(fd)) return fd;
    TryFrame f;
    if (os_try_begin(&f) == 0) {                                        /* the archive may shrink under its mapping */
        rc = arc_extract_item(&v->src, it, (int)fd);
        os_try_end(&f);
    }
    arc_box_end(nullptr);                                               /* a password given later has to reach the next one */
    (void)os_close((int)fd);
    if (rc != 0) (void)os_unlinkat(AT_FDCWD, out_tmp_path, 0);
    return rc;
}
