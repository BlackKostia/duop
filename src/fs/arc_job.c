/* src/fs/arc_job.c - one child without rights that unpacks a packed archive and reads its index (freestanding C23; include/duop_arcbox.h).
 *
 * It says how far it is every SAY_GAP_MS and at the end its result, then - when that is 0 - the access points of the stream and the index, as they lie
 * in memory. This side copies them into its own tables member by member (arc_idx_replay), so they obey the rules of every index. */
#include "duop_arcbox.h"
#include "duop_arccrypt.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_secret.h"
#include "duop_sys.h"

enum { SAY_GAP_MS = 100, GAP_MS = 200, SILENCE_MAX_MS = 600000 };

typedef struct Word { uint64_t len; int64_t rc; } Word;                     /* rc 1: there will be more */
typedef struct Head { int64_t rc; uint64_t names_len; uint32_t count, npoints; uint64_t step; ArcParseInfo info; } Head;
typedef struct Run { ArcJob *j; int out, scratch; uint64_t n; int64_t said; ArcTarStream *ts; ArcPoints pts; ArcIndex x; ArcParseInfo info; } Run;

/* ---- the child ---- */
static intptr_t say(Run *r, int64_t rc)
{
    Word w = {r->n, rc};
    r->said = os_clock_ms();
    intptr_t e = sys_write_all(r->out, &w, sizeof w);
    return e < 0 ? e : 0;
}

static intptr_t put(void *ctx, const uint8_t *buf, size_t len)
{
    Run *r = ctx;
    intptr_t e = 0;
    if (len && r->ts) e = arc_tar_stream_feed(r->ts, buf, len);
    if (len && !e && r->j->fd >= 0) e = sys_write_all(r->j->fd, buf, len);
    if (e < 0) return e;
    r->n += len;
    return os_clock_ms() - r->said >= SAY_GAP_MS ? say(r, 1) : 0;
}

static bool single(int type) { return type == ARC_GZ || type == ARC_ZST || type == ARC_XZ || type == ARC_BZ || type == ARC_LZMA; }

static intptr_t decode(Run *r)
{
    ArcJob *j = r->j;
    if (j->x && !single(j->type) && !(r->ts = arc_tar_stream_new(&r->x, &r->info))) return -ENOMEM;
    CodecSink sink = {put, r};
    CodecResult res;
    return j->points ? arc_points_collect(j->m, j->len, j->max, &sink, &res, &r->pts) : j->decode(j->m, j->len, j->max, &sink, &res);
}

/* the index of what was decoded: the tar stream's, or the one member of a single file of n bytes */
static int index_of(Run *r)
{
    const ArcJob *j = r->j;
    if (!j->decode) return arc_parse_here(j->src, j->path, &r->x, &r->info);
    if (r->ts) {
        int e = arc_tar_stream_end(r->ts);
        if (!e) arc_oci_mark(&r->x);                                        /* the whiteouts of an image layer */
        return e;
    }
    ArcSource one = {0};
    one.len = r->n;
    one.type = j->type;
    if (j->type == ARC_GZ) one.mtime = (int64_t)load_le32((const uint8_t *)j->m + 4);   /* the time of the gzip header (the magic was checked by the decoder) */
    return arc_parse_here(&one, j->path, &r->x, &r->info);
}

static void child(void *ctx, int out)
{
    Run *r = ctx;
    TryFrame f;
    volatile intptr_t rc = -EIO;
    r->out = out;
    r->said = os_clock_ms();
    g_zip_scratch = r->scratch;
    arc_idx_init(&r->x);
    if (os_try_begin(&f) == 0) {                                            /* the file may be cut short under the mapping */
        rc = r->j->decode ? decode(r) : 0;
        if (!rc && r->j->x) rc = index_of(r);
        os_try_end(&f);
    }
    if (say(r, rc < 0 ? rc : 0) || rc) return;
    Head h = {0, r->x.names_len, r->x.count, r->pts.off ? 0 : r->pts.n, r->pts.step, r->info};
    intptr_t e = sys_write_all(out, &h, sizeof h);
    if (e >= 0 && h.npoints) e = sys_write_all(out, r->pts.pt, h.npoints * sizeof(ArcPoint));
    for (uint32_t i = 0; e >= 0 && i < h.npoints && r->pts.hist; i++) e = sys_write_all(out, arc_points_history(&r->pts, i), r->pts.pt[i].wlen);
    if (e >= 0) e = sys_write_all(out, r->x.items, h.count * sizeof(ArcItem));
    if (e >= 0) e = sys_write_all(out, r->x.names, h.names_len);
}

/* ---- this side ---- */
/* until the child says how it ended: that, -ECANCELED or -EIO */
static intptr_t follow(ArcJob *j, const Isolated *p)
{
    uint64_t base = j->shm ? j->shm->done_bytes : 0;
    Word w = {0, 1};
    for (int waited = 0;;) {
        if (fs_progress_cancelled()) return -ECANCELED;
        if (w.rc != 1) return w.rc > 0 || w.rc < -4095 ? -EIO : (intptr_t)w.rc;
        int ready = os_poll_in(p->fd, GAP_MS);
        if (ready < 0 && ready != -EINTR) return ready;
        if (ready <= 0) {
            if ((waited += GAP_MS) > SILENCE_MAX_MS) return -EIO;
            continue;
        }
        if (!isolated_read(p, &w, sizeof w)) return -EIO;
        waited = 0;
        j->produced = w.len;
        if (j->shm) j->shm->done_bytes = base + w.len;
    }
}

static bool take_points(const ArcJob *j, const Isolated *p, const Head *h)
{
    ArcPoints c = {0};
    if (!h->npoints) return true;
    if (!j->points || h->npoints > ARC_POINTS_MAX || !arc_points_room(&c, true)) return false;
    bool ok = isolated_read(p, c.pt, h->npoints * sizeof(ArcPoint));
    for (uint32_t i = 0; ok && i < h->npoints; i++) ok = c.pt[i].wlen <= ARC_POINT_HISTORY && (!c.pt[i].wlen || isolated_read(p, arc_points_history(&c, i), c.pt[i].wlen));
    c.n = h->npoints;
    c.step = h->step;
    if (ok) arc_points_store(j->path, j->m, j->len, &c);
    arc_points_free(&c);
    return ok;
}

static intptr_t take_index(const ArcJob *j, const Isolated *p, const Head *h)
{
    size_t items = (size_t)h->count * sizeof(ArcItem);
    if (h->count > ARC_IDX_MAX_ITEMS || h->names_len > UINT32_MAX) return -EIO;
    uint8_t *buf = mem_alloc(items + (size_t)h->names_len + 1);
    if (!buf) return -ENOMEM;
    intptr_t r = isolated_read(p, buf, items + (size_t)h->names_len) ? arc_idx_replay(j->x, buf, h->count, (const char *)buf + items, h->names_len) : -EIO;
    mem_free(buf);
    *j->info = h->info;
    uint64_t len = j->src ? j->src->len : 0;
    if (h->info.comment_off > len || h->info.comment_len > len - h->info.comment_off) j->info->comment_off = j->info->comment_len = 0;
    return r;
}

intptr_t arc_job_run(ArcJob *j)
{
    Run *run = mem_alloc(sizeof *run);
    if (!run) return -ENOMEM;
    mem_zero(run, sizeof *run);
    run->j = j;
    size_t n;
    bool big = j->decode && j->type == ARC_7Z && j->len > ZIP_PLAIN_MEM && secret_get(&n);
    run->scratch = big ? (int)arc_temp_open("/", j->len) : -1;              /* none: a large encrypted folder is then the child's error */
    IsolateKeep k = {j->src && j->type == ARC_7Z ? j->path : nullptr, {-1, j->decode ? j->fd : -1, run->scratch}, {-1, -1}};
    Isolated p;
    Head h;
    intptr_t r = isolated_start_keep(&p, &k, child, run);
    if (run->scratch >= 0) (void)os_close(run->scratch);
    if (!r) {
        r = follow(j, &p);
        if (!r && (j->points || j->x)) r = isolated_read(&p, &h, sizeof h) && take_points(j, &p, &h) ? 0 : -EIO;
        if (!r && j->x) r = take_index(j, &p, &h);
        isolated_end_wait(&p);
    }
    mem_free(run);
    return r;
}
