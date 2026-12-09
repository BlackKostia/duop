/* src/fs/arc_open_index.c - the TaskWorker's streaming open of a compressed archive (freestanding C23; TASK_OP_ARCOPEN with ARC_OPEN_STREAM).
 *
 * A .tar.gz / .tar.zst / .tar.xz / .tar.bz2 / .tar.lzma is decoded and indexed at once: the decoded bytes go through the streaming tar parser
 * (arc_tar_stream_*, the same rules as arc_tar_parse) and are not kept anywhere - no temporary file, so no limit from the free space or from
 * arc_open_max_mb. A plain .gz / .xz / .zst / .bz2 / .lzma only needs its decoded length. The index then travels to the UI through the index cache
 * (arc_cache_put; the access points are stored on the way by arc_points_decode), and the UI enters the archive lazily (arc_vfs_enter_cached).
 * Progress: every decoded byte; cancel: the shared page's flag, checked per piece. */
#include "duop_arccache.h"
#include "duop_arcvfs.h"
#include "duop_pal.h"
#include "duop_sys.h"

typedef struct {
    ArcTarStream *ts;                   /* NULL for a single compressed file */
    TaskShared *shm;
    uint64_t n;
} IndexSink;

static intptr_t index_write(void *ctx, const uint8_t *buf, size_t len)
{
    IndexSink *s = ctx;
    if (fs_progress_cancelled()) return -ECANCELED;
    if (s->ts) {
        int r = arc_tar_stream_feed(s->ts, buf, len);
        if (r) return r;
    }
    s->n += len;
    s->shm->done_bytes += len;
    return 0;
}

bool arc_open_streams(int type)
{
    return type == ARC_TGZ || type == ARC_TZST || type == ARC_TXZ || type == ARC_TBZ || type == ARC_TLZ || type == ARC_GZ || type == ARC_ZST || type == ARC_XZ
           || type == ARC_BZ || type == ARC_LZMA;
}

/* the index of what was decoded: the tar stream's, or the one member of a single file of n bytes */
static int index_of(IndexSink *s, const char *path, int type, const uint8_t *m, ArcIndex *x, ArcParseInfo *info)
{
    if (s->ts) {
        int r = arc_tar_stream_end(s->ts);
        s->ts = nullptr;
        if (!r) arc_oci_mark(x);                                              /* the whiteouts of an image layer */
        return r;
    }
    ArcSource one = {0};
    one.len = s->n;
    one.type = type;
    if (type == ARC_GZ) one.mtime = (int64_t)load_le32(m + 4);              /* the time of the gzip header (the magic was checked by the decoder) */
    return arc_parse_source(&one, path, x, info);
}

intptr_t arc_open_index(const char *path, int type, TaskShared *shm)
{
    ArcDecodeFn decode = arc_decoder_of(type);
    if (!decode || !arc_open_streams(type)) return -EINVAL;
    uint64_t len = 0;
    int err = 0;
    void *m = arc_map_file(path, &len, &err);
    if (!m) return err;
    ArcIndex x;
    ArcParseInfo info = {0};
    arc_idx_init(&x);
    bool tar = type != ARC_GZ && type != ARC_ZST && type != ARC_XZ && type != ARC_BZ && type != ARC_LZMA;
    IndexSink s = {tar ? arc_tar_stream_new(&x, &info) : nullptr, shm, 0};
    volatile intptr_t rc = tar && !s.ts ? -ENOMEM : -EIO;
    TryFrame f;
    if (rc != -ENOMEM && os_try_begin(&f) == 0) {                            /* the file may be cut short under the mapping */
        CodecSink sink = {index_write, &s};
        CodecResult res;
        rc = arc_points_codec(type) ? arc_points_decode(path, m, len, CODEC_UNLIMITED, &sink, &res) : decode(m, len, CODEC_UNLIMITED, &sink, &res);
        os_try_end(&f);
    }
    int ir = s.ts || !tar ? index_of(&s, path, type, m, &x, &info) : 0;      /* the tar stream is ended (and freed) in every case */
    if (!rc) rc = ir;
    if (!rc) rc = arc_idx_finish(&x);
    if (!rc) {
        int st = arc_cache_put(path, type, s.n, &x, &info);                   /* the UI reads the index from there */
        rc = st < 0 ? st : st == 0 ? -EFBIG : 0;
    }
    arc_idx_free(&x);
    os_munmap(m, (size_t)len);
    return rc;
}
