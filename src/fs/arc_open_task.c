/* src/fs/arc_open_task.c - the TaskWorker's half of opening a compressed archive in the background (freestanding C23).
 *
 * The UI created an unlinked temporary file and handed its descriptor to the forked worker (job->count); the worker decodes the archive
 * (job->src_dir, of ARC_* type job->join_dst) into it, publishes every byte unpacked as progress and stops at the cancel flag of the
 * shared page, at the size limit (g_arc_open_max: -EFBIG) or at a write error (-ENOSPC ...). The UI maps the file afterwards
 * (arc_enter_finish). The total is unknown while decoding (no decoder tells it up front), so only done_bytes moves. gzip, xz and bzip2 are decoded through
 * arc_points_decode, which also stores their access points beside the index cache. */
#include "duop_arccache.h"
#include "duop_arclimits.h"
#include "duop_arcvfs.h"
#include "duop_pal.h"
#include "duop_secret.h"
#include "duop_sys.h"

typedef struct {
    int fd;
    TaskShared *shm;
} OpenSink;

static intptr_t open_write(void *ctx, const uint8_t *buf, size_t len)
{
    OpenSink *s = ctx;
    if (fs_progress_cancelled()) return -ECANCELED;
    intptr_t r = sys_write_all(s->fd, buf, len);
    if (r < 0) return r;
    s->shm->done_bytes += len;
    return 0;
}

intptr_t arc_open_decode(const TaskJob *job, TaskShared *shm)
{
    int fd = (int)job->count, type = (int)(job->join_dst & 0xFFu);
    ArcDecodeFn decode = arc_decoder_of(type);
    if (!decode || (fd < 0 && !(job->join_dst & ARC_OPEN_STREAM))) return -EINVAL;
    fs_progress_begin(job->src_dir);
    shm->phase = TASK_PHASE_RUN;
    g_secret_ask = (job->join_dst & ARC_OPEN_KEYED) != 0;
    if (job->join_dst & ARC_OPEN_STREAM) return arc_open_index(job->src_dir, type, shm);   /* no temporary file: index while decoding */
    uint64_t len = 0;
    int err = 0;
    void *m = arc_map_file(job->src_dir, &len, &err);
    if (!m) return err;
    OpenSink s = {fd, shm};
    CodecSink sink = {open_write, &s};
    CodecResult res;
    TryFrame f;
    volatile intptr_t rc = -EIO;
    if (os_try_begin(&f) == 0) {                                              /* the file may be cut short under the mapping */
        uint64_t cap = g_arc_open_max;
        rc = arc_points_codec(type) ? arc_points_decode(job->src_dir, m, len, cap, &sink, &res)   /* + the access points (arc_points.c) */
                                    : decode(m, len, cap, &sink, &res);
        os_try_end(&f);
    }
    os_munmap(m, (size_t)len);
    return rc;
}
