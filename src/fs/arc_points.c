/* src/fs/arc_points.c - access points of gzip streams beside the archive index cache (freestanding C23; include/duop_arccache.h has the contract).
 *
 * The background open (arc_open_task.c) decodes a .tar.gz / .gz through arc_points_gzip: gzip_decode_points reports every DEFLATE block boundary and
 * a point is kept every step unpacked bytes - its bit position, its output position and the 32 KiB of history the decoder needs to go on from there.
 * When ARC_POINTS_MAX are kept every other one goes and the step doubles, so a huge archive keeps 16 MiB of history at most. After a complete decode
 * they are written as "<slot>.cpt" (an 80-byte PtsHdr with the archive's key, the ArcPoint table, the histories), atomically like the index.
 *
 * arc_points_load (arc_cache.c) attaches them to a lazy source; arc_extract.c reads the one history an extraction needs and checks its CRC-32. */
#include "duop_arccache.h"
#include "duop_hash.h"
#include "duop_inflate.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"

uint64_t g_arc_point_step;

enum { HIST = 32768 };

typedef struct {
    ArcPoint *pt;                    /* ARC_POINTS_MAX entries once the first point comes */
    uint8_t *hist;                   /* ARC_POINTS_MAX histories of HIST bytes */
    uint32_t n;
    uint64_t step, next;
    bool off;                        /* no memory: decoding goes on without points */
} Collect;

static uint32_t crc_of(const void *p, size_t n) { return ~crc32_update(0xFFFFFFFFu, p, n); }

/* every other point dropped (the newest kept), the step doubled */
static void thin(Collect *c)
{
    uint32_t k = 0;
    for (uint32_t i = 1; i < c->n; i += 2, k++) {
        c->pt[k] = c->pt[i];
        mem_copy(c->hist + (uint64_t)k * HIST, c->hist + (uint64_t)i * HIST, c->pt[i].wlen);
    }
    c->n = k;
    c->step *= 2;
}

static void on_point(void *ctx, uint64_t in_bit, uint64_t out, const uint8_t *ring, uint32_t end, uint32_t valid)
{
    Collect *c = ctx;
    if (c->off || out < c->next) return;
    if (!c->pt) {
        c->pt = mem_alloc(ARC_POINTS_MAX * sizeof(ArcPoint));
        c->hist = mem_alloc((size_t)ARC_POINTS_MAX * HIST);
        if (!c->pt || !c->hist) {
            c->off = true;
            return;
        }
    }
    if (c->n == ARC_POINTS_MAX) thin(c);
    ArcPoint *p = &c->pt[c->n];
    uint8_t *h = c->hist + (uint64_t)c->n * HIST;
    for (uint32_t i = 0; i < valid; i++) h[i] = ring[(end - valid + i) & 0xFFFFu];
    p->in_bit = in_bit;
    p->out = out;
    p->wlen = valid;
    p->wcrc = crc_of(h, valid);
    c->n++;
    c->next = out + c->step;
}

/* header, table and histories into a new file at tmp: 0 or -errno */
static intptr_t write_points(const char *tmp, const ArcPtsHdr *h, const Collect *c)
{
    intptr_t fd = os_openat(AT_FDCWD, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (os_is_err(fd)) return fd;
    intptr_t r = sys_write_all((int)fd, h, sizeof *h);
    if (r >= 0) r = sys_write_all((int)fd, c->pt, (size_t)c->n * sizeof(ArcPoint));
    for (uint32_t i = 0; r >= 0 && i < c->n; i++) r = sys_write_all((int)fd, c->hist + (uint64_t)i * HIST, c->pt[i].wlen);
    if (os_close((int)fd) < 0 && r >= 0) r = -EIO;
    return r < 0 ? r : 0;
}

/* the points of c written beside the index of key k: 0 or -errno */
static int store(const ArcCacheKey *k, Collect *c)
{
    ArcPtsHdr h;
    mem_zero(&h, sizeof h);
    mem_copy(h.magic, ARC_PTS_MAGIC, sizeof h.magic);
    h.version = ARC_PTS_VERSION;
    h.dev = k->dev;
    h.ino = k->ino;
    h.size = k->size;
    h.mtime = k->mtime;
    h.nsec = k->nsec;
    h.head = k->head;
    h.tail = k->tail;
    h.count = c->n;
    h.step = c->step;
    uint64_t off = sizeof h + (uint64_t)c->n * sizeof(ArcPoint);
    for (uint32_t i = 0; i < c->n; i++) {
        c->pt[i].win_off = off;
        off += c->pt[i].wlen;
    }
    h.table_crc = crc_of(c->pt, (size_t)c->n * sizeof(ArcPoint));
    h.header_crc = crc_of(&h, offsetof(ArcPtsHdr, header_crc));
    char *path = mem_alloc(2 * PATH_MAX);
    if (!path) return -ENOMEM;
    char *tmp = path + PATH_MAX;
    intptr_t r = arc_cache_path(k, ".cpt", path, true) ? 0 : -ENOENT;
    size_t n = str_copy(tmp, path, PATH_MAX);
    if (!r && n + 32 >= PATH_MAX) r = -ENAMETOOLONG;
    if (!r) {
        (void)str_copy(tmp + n, ".tmp.", PATH_MAX - n);
        (void)u64_to_dec((uint64_t)os_getpid(), tmp + n + 5);
        (void)os_unlinkat(AT_FDCWD, tmp, 0);                              /* fault-checked: a stray of this pid */
        r = write_points(tmp, &h, c);
        if (r >= 0) r = os_renameat2(AT_FDCWD, tmp, AT_FDCWD, path, 0);  /* atomic-replace: our own points file, a reader sees the old or the new one */
        if (r < 0) (void)os_unlinkat(AT_FDCWD, tmp, 0);                  /* fault-checked: ours */
    }
    mem_free(path);
    return r < 0 ? (int)r : 0;
}

intptr_t arc_points_gzip(const char *path, const void *src, uint64_t len, uint64_t max_out, const CodecSink *sink, CodecResult *res)
{
    Collect c = {nullptr, nullptr, 0, g_arc_point_step ? g_arc_point_step : 1u << 20, 0, false};
    c.next = c.step;
    InflatePoints pts = {on_point, &c};
    intptr_t r = gzip_decode_points(src, len, max_out, sink, res, &pts);
    if (r == 0 && c.n && !c.off) {
        ArcCacheKey k;
        void *m;
        uint64_t mlen;
        if (arc_cache_key(path, &k, &m, &mlen) == 0) {                    /* the file as it is now: a change since the decode would be another key */
            os_munmap(m, (size_t)mlen);
            (void)store(&k, &c);                                          /* best effort: without points a lazy member decodes from the start */
        }
    }
    mem_free(c.pt);
    mem_free(c.hist);
    return r;
}
