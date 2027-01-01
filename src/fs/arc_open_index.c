/* src/fs/arc_open_index.c - the TaskWorker's streaming open of a compressed archive (freestanding C23; TASK_OP_ARCOPEN with ARC_OPEN_STREAM).
 *
 * A .tar.gz / .tar.zst / .tar.xz / .tar.bz2 / .tar.lzma is decoded and indexed at once by a child without rights (arc_job.c): the decoded bytes go through the streaming tar parser
 * (arc_tar_stream_*, the same rules as arc_tar_parse) and are not kept anywhere - no temporary file, so no limit from the free space or from
 * arc_open_max_mb. A plain .gz / .xz / .zst / .bz2 / .lzma only needs its decoded length. The index then travels to the UI through the index cache
 * (arc_cache_put; the access points are stored beside it), and the UI enters the archive lazily (arc_vfs_enter_cached).
 * Progress: every decoded byte; cancel: the shared page's flag, checked per piece. */
#include "duop_arcbox.h"
#include "duop_arcvfs.h"
#include "duop_pal.h"
#include "duop_sys.h"

bool arc_open_streams(int type)
{
    return type == ARC_TGZ || type == ARC_TZST || type == ARC_TXZ || type == ARC_TBZ || type == ARC_TLZ || type == ARC_GZ || type == ARC_ZST || type == ARC_XZ
           || type == ARC_BZ || type == ARC_LZMA;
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
    ArcJob s = {.path = path, .type = type, .decode = decode, .m = m, .len = len, .max = CODEC_UNLIMITED, .fd = -1, .points = arc_points_codec(type) != 0,
                .x = &x, .info = &info, .shm = shm};
    intptr_t rc = arc_job_run(&s);
    if (!rc) rc = arc_idx_finish(&x);
    if (!rc) {
        int st = arc_cache_put(path, type, s.produced, &x, &info);                   /* the UI reads the index from there */
        rc = st < 0 ? st : st == 0 ? -EFBIG : 0;
    }
    arc_idx_free(&x);
    os_munmap(m, (size_t)len);
    return rc;
}
