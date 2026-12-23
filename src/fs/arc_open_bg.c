/* src/fs/arc_open_bg.c - the UI's half of opening a compressed archive in the background (freestanding C23; the worker's half is arc_open_task.c).
 *
 * arc_enter_begin decides what the Enter on a file of a pane needs: everything but a compressed archive is arc_enter_model's business (it is
 * entered or refused at once). For a compressed archive it only creates the anonymous scratch file (arc_temp.c: $TMPDIR, the archive's folder or the
 * private /tmp folder, whichever has the room) - the UI keeps the descriptor, the forked worker inherits it and unpacks into it. arc_enter_finish then maps the file, indexes it (archive_vfs.c) and enters the archive, or turns the
 * worker's failure into the code of arc_enter_model (5 too large, 4 not readable) or the -errno to report (-ECANCELED, -ENOSPC ...).
 * A pane that went elsewhere while the worker ran is left alone. An archive entered before opens from the index cache (arc_vfs_enter_cached) without the
 * worker; when a member of such a lazy archive lies too far in, arc_materialize_begin / _finish unpack it the same way and hand the data to the pane.
 * A compressed tar or single file of ARC_STREAM_MIN or more is opened in streaming mode when the index cache can be written: the worker indexes it while
 * decoding (arc_open_index.c) and keeps no data, and arc_enter_finish enters it from the cache it left. */
#include "duop_arccache.h"
#include "duop_arclimits.h"
#include "duop_arcvfs.h"
#include "duop_pal.h"
#include "duop_secret.h"
#include "duop_string.h"
#include "duop_sys.h"

#define ARC_STREAM_MIN (512u << 10)                                            /* smaller packed archives are unpacked to a temporary file as before */

static void close_fd(ArcOpening *o)
{
    if (o->fd >= 0) (void)os_close(o->fd);
    o->fd = -1;
}

void arc_opening_abort(ArcOpening *o) { close_fd(o); }

int arc_enter_begin(DirModel *m, const FileEntry *ent, ArcOpening *o)
{
    o->fd = -1;
    if (!ent || m->virtual_mode != 0 || (ent->flags & (FE_IS_DIR | FE_IS_PARENT))) return arc_enter_model(m, ent);
    if (path_join(o->file, m->path, DirModel_entry_name(m, ent), PATH_MAX) < 0) return arc_enter_model(m, ent);   /* it says 4 */
    int type = arc_detect_file(o->file);                                       /* by contents */
    if (type <= 0 || type == ARC_UNSUPPORTED || !arc_decoder_of(type)) return arc_enter_model(m, ent);
    int cached = arc_vfs_enter_cached(m, o->file, type);                       /* entered before: the cached index, no worker */
    if (cached) return cached;
    (void)str_copy(o->dir, m->path, PATH_MAX);
    o->type = type;
    o->stream = o->keyed = false;                                             /* a password that does not fit is no reason not to list */
    o->mtime = 0;
    FileStat st;
    if (arc_open_streams(type) && os_statat(AT_FDCWD, o->file, &st, 1) >= 0 && st.size >= (int64_t)ARC_STREAM_MIN && arc_cache_writable(o->file)) {
        o->stream = true;                                                      /* indexed while decoding: no temporary file, no size limit */
        return ARC_ENTER_BACKGROUND;
    }
    uint64_t need = 64ull << 20;                                               /* room to ask for: the packed size times 4 (a typical tarball) and a little more, at most the limit */
    if (os_statat(AT_FDCWD, o->file, &st, 0) >= 0 && st.size > 0 && (uint64_t)st.size < g_arc_open_max / 4) need += 4 * (uint64_t)st.size;
    else need = g_arc_open_max;
    if (need > g_arc_open_max) need = g_arc_open_max;
    intptr_t fd = arc_temp_open(o->file, need);                                /* anonymous: nothing to clean up after a crash */
    if (os_is_err(fd)) return (int)fd;                                         /* -ENOSPC, -EMFILE ...: the -errno is reported */
    (void)str_copy(o->dir, m->path, PATH_MAX);
    o->fd = (int)fd;
    o->type = type;
    o->mtime = 0;
    uint8_t head[10];
    size_t got = 0;
    if (type == ARC_GZ && fs_read_file_head(o->file, head, sizeof head, &got) >= 0 && got == sizeof head) o->mtime = (int64_t)load_le32(head + 4);   /* the gzip header time */
    return ARC_ENTER_BACKGROUND;
}

/* the worker's failure as the code of arc_enter_model, or the -errno worth telling the user */
static int map_error(int64_t r)
{
    bool plain = r == -EINVAL || r == -EBADMSG || r == -EOPNOTSUPP || r == -EFBIG || r == -ENOKEY || r == -EKEYREJECTED;
    return plain ? arc_open_code(r) : (int)r;
}

int arc_enter_finish(DirModel *m, ArcOpening *o, int64_t result)
{
    if (result != 0) {
        close_fd(o);
        return map_error(result);
    }
    if (m->virtual_mode != 0 || str_cmp(m->path, o->dir) != 0) {                  /* the user went somewhere else: nobody waits for this archive */
        close_fd(o);
        return 0;
    }
    if (o->stream) {                                                           /* the worker left the index in the cache */
        int r = arc_vfs_enter_cached(m, o->file, o->type);
        return r ? r : 4;                                                      /* the archive changed meanwhile */
    }
    ArcVfs *v = mem_alloc(sizeof *v);
    if (!v) {
        close_fd(o);
        return -ENOMEM;
    }
    mem_zero(v, sizeof *v);
    int fd = o->fd;
    o->fd = -1;
    int rc = arc_source_adopt(&v->src, fd, o->type, o->mtime);                 /* closes fd */
    if (rc != 0) {
        mem_free(v);
        return map_error(rc);
    }
    return arc_vfs_enter(m, v, o->file);
}

int arc_materialize_begin(DirModel *m, ArcOpening *o)
{
    o->fd = -1;
    ArcVfs *v = m->virtual_mode == 2 ? (ArcVfs *)m->arc_ctx : nullptr;
    if (!v || !arc_source_grows(&v->src)) return 0;
    intptr_t fd = arc_temp_open(v->file, v->src.len + (1u << 20));            /* the unpacked length is known from the cache */
    if (os_is_err(fd)) return (int)fd;
    (void)str_copy(o->dir, v->orig, PATH_MAX);
    (void)str_copy(o->file, v->file, PATH_MAX);
    o->fd = (int)fd;
    size_t n;
    o->stream = false;
    o->keyed = secret_get(&n) != nullptr;
    o->type = v->src.type;
    o->mtime = v->src.mtime;
    return ARC_ENTER_BACKGROUND;
}

/* the unpacked data is what the index describes. A .7z is longer with its encrypted folders than without */
static bool same_data(const ArcVfs *v, const ArcSource *ns)
{
    if (ns->type != ARC_7Z) return ns->len == v->src.len;
    for (uint32_t i = 0; i < v->idx.count; i++) {
        const ArcItem *it = &v->idx.items[i];
        if (!it->method && !(it->flags & (ARC_F_ENCRYPTED | ARC_F_TRUNCATED)) && (it->off > ns->len || it->size > ns->len - it->off)) return false;
    }
    return true;
}

int arc_materialize_finish(DirModel *m, ArcOpening *o, int64_t result)
{
    if (result != 0) {
        close_fd(o);
        return map_error(result);
    }
    ArcVfs *v = m->virtual_mode == 2 ? (ArcVfs *)m->arc_ctx : nullptr;
    if (!v || !arc_source_grows(&v->src) || str_cmp(v->file, o->file) != 0) {           /* the pane shows something else now */
        close_fd(o);
        return 0;
    }
    ArcSource ns;
    int fd = o->fd;
    o->fd = -1;
    int rc = arc_source_adopt(&ns, fd, o->type, o->mtime);                    /* closes fd */
    if (rc != 0) return map_error(rc);
    if (!same_data(v, &ns)) {                                               /* not what the index describes: keep the lazy source */
        arc_source_close(&ns);
        return 4;
    }
    arc_source_close(&v->src);                                                /* the packed mapping */
    v->src = ns;
    return 1;
}
