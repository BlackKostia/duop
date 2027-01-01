/* src/fs/arc_points.c - access points of compressed streams beside the archive index cache (freestanding C23; include/duop_arccache.h has the contract).
 *
 * The background open (arc_job.c) decodes a .tar.gz / .gz, .tar.xz / .xz, .tar.bz2 / .bz2 or .tar.zst / .zst through arc_points_collect, without rights: the decoder's *_points
 * variant reports every place where decoding can start again (DEFLATE block boundaries with their 32 KiB history, xz block headers, bzip2 block magics, zstd frames)
 * and a point is kept every step unpacked bytes.
 * When ARC_POINTS_MAX are kept every other one goes and the step doubles, so a huge archive keeps 16 MiB of history at most. After a complete decode
 * they are written as "<slot>.cpt" (an 80-byte PtsHdr with the archive's key, the ArcPoint table, the histories), atomically like the index.
 *
 * arc_points_load (arc_cache.c) attaches them to a lazy source; arc_extract.c reads the one history an extraction needs and checks its CRC-32. */
#include "duop_arccache.h"
#include "duop_hash.h"
#include "duop_bzip2.h"
#include "duop_inflate.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_xz.h"
#include "duop_zstd.h"

uint64_t g_arc_point_step;

enum { HIST = ARC_POINT_HISTORY };
typedef ArcPoints Collect;

bool arc_points_room(ArcPoints *c, bool history)
{
    c->pt = mem_alloc(ARC_POINTS_MAX * sizeof(ArcPoint));
    c->hist = history ? mem_alloc((size_t)ARC_POINTS_MAX * HIST) : nullptr;
    c->off = !c->pt || (history && !c->hist);
    return !c->off;
}

uint8_t *arc_points_history(const ArcPoints *c, uint32_t i) { return c->hist + (uint64_t)i * HIST; }

void arc_points_free(ArcPoints *c)
{
    mem_free(c->pt);
    mem_free(c->hist);
    c->pt = nullptr;
    c->hist = nullptr;
}

static uint32_t crc_of(const void *p, size_t n) { return ~crc32_update(0xFFFFFFFFu, p, n); }

/* every other point dropped (the newest kept), the step doubled */
static void thin(Collect *c)
{
    uint32_t k = 0;
    for (uint32_t i = 1; i < c->n; i += 2, k++) {
        c->pt[k] = c->pt[i];
        if (c->hist) mem_copy(c->hist + (uint64_t)k * HIST, c->hist + (uint64_t)i * HIST, c->pt[i].wlen);
    }
    c->n = k;
    c->step *= 2;
}

static void on_point(void *ctx, const CodecPoint *cp)
{
    Collect *c = ctx;
    if (c->off || cp->out < c->next) return;
    if (!c->pt && !arc_points_room(c, cp->ring != nullptr)) return;     /* only DEFLATE needs history */
    if (c->n == ARC_POINTS_MAX) thin(c);
    ArcPoint *p = &c->pt[c->n];
    uint32_t valid = cp->ring ? cp->valid : 0;
    uint8_t *h = c->hist ? c->hist + (uint64_t)c->n * HIST : nullptr;
    for (uint32_t i = 0; i < valid; i++) h[i] = cp->ring[(cp->end - valid + i) & 0xFFFFu];
    p->in_bit = cp->in_bit;
    p->out = cp->out;
    p->wlen = valid;
    p->aux = cp->ring ? crc_of(h, valid) : cp->aux;
    c->n++;
    c->next = cp->out + c->step;
}

/* header, table and histories into a new file at tmp: 0 or -errno */
static intptr_t write_points(const char *tmp, const ArcPtsHdr *h, const Collect *c)
{
    intptr_t fd = os_openat(AT_FDCWD, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (os_is_err(fd)) return fd;
    intptr_t r = sys_write_all((int)fd, h, sizeof *h);
    if (r >= 0) r = sys_write_all((int)fd, c->pt, (size_t)c->n * sizeof(ArcPoint));
    for (uint32_t i = 0; r >= 0 && c->hist && i < c->n; i++) r = sys_write_all((int)fd, c->hist + (uint64_t)i * HIST, c->pt[i].wlen);
    if (os_close((int)fd) < 0 && r >= 0) r = -EIO;
    return r < 0 ? r : 0;
}

/* the points of c written beside the index of key k: 0 or -errno */
static int store(const ArcCacheKey *k, Collect *c, int codec)
{
    ArcPtsHdr h;
    mem_zero(&h, sizeof h);
    mem_copy(h.magic, ARC_PTS_MAGIC, sizeof h.magic);
    h.version = ARC_PTS_VERSION;
    h.codec = (uint32_t)codec;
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

/* the ARC_PTS_* of a stream by its magic, 0 for another */
static int codec_of(const uint8_t *p, uint64_t len)
{
    static const uint8_t xz[6] = {0xFD, '7', 'z', 'X', 'Z', 0};
    if (len >= 2 && p[0] == 0x1F && p[1] == 0x8B) return ARC_PTS_GZIP;
    if (len >= 6 && !os_mem_cmp_fast(p, xz, 6)) return ARC_PTS_XZ;
    if (len >= 4 && (load_le32(p) == ZSTD_MAGIC || (load_le32(p) & 0xFFFFFFF0u) == ZSTD_SKIP_MAGIC)) return ARC_PTS_ZSTD;   /* pzstd starts with a skippable one */
    return len >= 3 && p[0] == 'B' && p[1] == 'Z' && p[2] == 'h' ? ARC_PTS_BZIP2 : 0;
}

intptr_t arc_points_collect(const void *src, uint64_t len, uint64_t max_out, const CodecSink *sink, CodecResult *res, ArcPoints *c)
{
    int codec = codec_of(src, len);
    if (!codec) return -EINVAL;
    *c = (ArcPoints){nullptr, nullptr, 0, g_arc_point_step ? g_arc_point_step : 1u << 20, 0, false};
    c->next = c->step;
    CodecPoints pts = {on_point, c};
    return codec == ARC_PTS_GZIP ? gzip_decode_points(src, len, max_out, sink, res, &pts)
         : codec == ARC_PTS_XZ ? xz_decode_points(src, len, max_out, sink, res, &pts)
         : codec == ARC_PTS_ZSTD ? zstd_decode_points(src, len, max_out, sink, res, &pts) : bzip2_decode_points(src, len, max_out, sink, res, &pts);
}

void arc_points_store(const char *path, const void *src, uint64_t len, ArcPoints *c)
{
    ArcCacheKey k;
    void *m;
    uint64_t mlen;
    if (!c->n || c->off || arc_cache_key(path, &k, &m, &mlen)) return;    /* the file as it is now: a change since the decode would be another key */
    os_munmap(m, (size_t)mlen);
    (void)store(&k, c, codec_of(src, len));                               /* best effort: without points a lazy member decodes from the start */
}

intptr_t arc_points_decode(const char *path, const void *src, uint64_t len, uint64_t max_out, const CodecSink *sink, CodecResult *res)
{
    ArcPoints c = {0};
    intptr_t r = arc_points_collect(src, len, max_out, sink, res, &c);
    if (r == 0) arc_points_store(path, src, len, &c);
    arc_points_free(&c);
    return r;
}
