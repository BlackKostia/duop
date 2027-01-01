/* src/fs/arc_extract.c - one archive member streamed into a file descriptor, verified on the way (freestanding C23).
 *
 * tar members are copied in place; zip members are stored or inflated (inflate_stream: 64 KiB window, so a member of any size costs
 * the same RAM) with the CRC-32 and the length compared against the central directory. A failed check is -EBADMSG and the caller
 * discards what was written. Encrypted zip members are decrypted on the way (arc_crypt.c). Methods other than 0 / 8 / 9 / 12 / 14 / 93 / 95
 * are refused, never guessed. What only has to be copied is copied here, everything else is decoded by a process without rights (arc_box.c). */
#include "duop_arcbox.h"
#include "duop_arccrypt.h"
#include "duop_arcvfs.h"
#include "duop_bzip2.h"
#include "duop_hash.h"
#include "duop_inflate.h"
#include "duop_pal.h"
#include "duop_secret.h"
#include "duop_sys.h"
#include "duop_xz.h"
#include "duop_zstd.h"

typedef struct {
    int fd;
    uint32_t crc;                   /* running CRC-32 (raw) */
    uint64_t n;
    ArcXfer *x;
    intptr_t err;                   /* the destination failed or the user cancelled: not the data's fault */
} FdTee;

#define COPY_CHUNK (1u << 20)

static intptr_t tee_write(void *ctx, const uint8_t *buf, size_t len)
{
    FdTee *t = ctx;
    t->crc = crc32_update(t->crc, buf, len);
    t->n += len;
    return t->err = arc_xfer_put(t->x, t->fd, buf, len);
}

intptr_t arc_xfer_put(ArcXfer *x, int fd, const uint8_t *buf, size_t len)
{
    intptr_t r = 0;
    if (x && x->buf) {                                                         /* into memory */
        if (len > x->cap - x->len) r = -EFBIG;
        else {
            __builtin_memcpy(x->buf + x->len, buf, len);
            x->len += len;
        }
    } else if (x && x->out) {                                                  /* into another stream */
        r = x->out->write(x->out->ctx, buf, len);
    } else {
        r = sys_write_all(fd, buf, len);
        if (r > 0) r = 0;
    }
    if (r == 0 && x && x->progress) r = x->progress(x->ctx, len);
    if (r >= 0) return 0;
    if (x) x->sink_err = r;
    return r;
}

/* data already in memory (tar, stored zip): handed over in chunks so progress and cancellation see it */
static intptr_t tee_copy(FdTee *t, const uint8_t *p, uint64_t n)
{
    while (n) {
        size_t c = n < COPY_CHUNK ? (size_t)n : COPY_CHUNK;
        intptr_t r = tee_write(t, p, c);
        if (r) return r;
        p += c;
        n -= c;
    }
    return 0;
}

/* the data of a zip member: behind its local header, at most comp_size bytes and what the file really holds */
static intptr_t zip_data(const ArcSource *s, const ArcItem *it, const uint8_t **p, uint64_t *comp)
{
    const uint8_t *d = s->data;
    uint64_t off = it->off;
    if (off > s->len || s->len - off < 30 || load_le32(d + off) != 0x04034B50u) return -EINVAL;
    uint64_t hdr = 30 + (uint64_t)load_le16(d + off + 26) + load_le16(d + off + 28);
    if (hdr > s->len - off) return -EINVAL;
    uint64_t avail = s->len - off - hdr;
    *p = d + off + hdr;
    *comp = it->comp_size < avail ? it->comp_size : avail;
    return 0;
}

/* a member of a lazy source (duop_arccache.h): the stream decoded from its start, the bytes before the member skipped, the member's bytes handed to the tee,
 * the decoder stopped as soon as they are all out (-EALREADY_ from the sink is that stop) */
enum { EALREADY_ = 114 };                                                       /* Linux EALREADY: only the sink's own stop signal here */

typedef struct {
    FdTee *t;
    uint64_t pos, lo, hi;
} LazyCut;

static intptr_t lazy_write(void *ctx, const uint8_t *buf, size_t len)
{
    LazyCut *c = ctx;
    uint64_t a = c->pos;
    c->pos += len;
    if (c->pos > c->lo && a < c->hi) {
        uint64_t from = a < c->lo ? c->lo - a : 0, to = c->pos > c->hi ? c->hi - a : len;
        intptr_t r = tee_write(c->t, buf + from, (size_t)(to - from));
        if (r) return r;
    } else if (c->t->x && c->t->x->progress) {
        intptr_t r = c->t->x->progress(c->t->x->ctx, 0);                        /* still on the way */
        if (r < 0) return c->t->err = c->t->x->sink_err = r;
    }
    return c->pos >= c->hi ? -EALREADY_ : 0;
}

/* the history of access point p (its wlen bytes, from the points file of s) into win, checked against its CRC-32: 0 or -errno (-EBADMSG: damaged) */
static intptr_t point_history(const ArcSource *s, const ArcPoint *p, uint8_t *win)
{
    intptr_t r = os_lseek(s->points_fd, (int64_t)p->win_off, 0);
    for (uint32_t got = 0; r >= 0 && got < p->wlen;) {
        r = sys_read_retry(s->points_fd, win + got, p->wlen - got);
        if (r == 0) r = -EIO;
        if (r > 0) got += (uint32_t)r;
    }
    return r < 0 ? r : ~crc32_update(0xFFFFFFFFu, win, p->wlen) == p->aux ? 0 : -EBADMSG;
}

/* the last access point at or before off (NULL: decode from the start) */
static const ArcPoint *point_before(const ArcSource *s, uint64_t off)
{
    const ArcPoint *best = nullptr;
    for (uint32_t i = 0; i < s->npoints && s->points[i].out <= off; i++) best = &s->points[i];
    return best;
}

static intptr_t lazy_copy(const ArcSource *s, FdTee *t, uint64_t off, uint64_t size)
{
    if (!size) return 0;
    const ArcPoint *p = point_before(s, off);
    uint64_t from = p ? p->out : 0;
    if (off + size - from > s->lazy_max) return -EFBIG;                        /* too far from where decoding can start: unpack the archive */
    ArcDecodeFn decode = arc_decoder_of(s->type);
    if (!decode) return -EINVAL;
    LazyCut c = {t, from, off, off + size};
    CodecSink sink = {lazy_write, &c};
    CodecResult res;
    intptr_t r;
    if (p && p->wlen) {                                                        /* gzip from its access point: the stored history first */
        uint8_t *win = mem_alloc(32768);
        if (!win) return -ENOMEM;
        r = point_history(s, p, win);
        CodecAt at = {p->in_bit, p->out, win, p->wlen, 0};
        if (!r) r = gzip_resume(s->map, s->map_len, &at, off + size - from, &sink, &res);
        mem_free(win);
    } else if (p) {                                                            /* xz / bzip2 blocks and zstd frames start afresh: no history */
        CodecAt at = {p->in_bit, p->out, nullptr, 0, p->aux};
        bool xz = s->type == ARC_TXZ || s->type == ARC_XZ, zst = s->type == ARC_TZST || s->type == ARC_ZST;
        uint64_t cap = off + size - from;
        r = xz ? xz_resume(s->map, s->map_len, &at, cap, &sink, &res)
          : zst ? zstd_resume(s->map, s->map_len, &at, cap, &sink, &res) : bzip2_resume(s->map, s->map_len, &at, cap, &sink, &res);
    } else {
        r = decode(s->map, s->map_len, off + size, &sink, &res);
    }
    if (c.pos >= c.hi && (r == 0 || r == -EALREADY_ || r == -EFBIG)) return 0;   /* the member is out (the cap at its end may say -EFBIG) */
    return r < 0 && r != -EALREADY_ ? r : -EINVAL;                                /* the stream ends before the member does */
}

/* the packed bytes p[0, n) of a zip member unpacked into the tee */
static intptr_t zip_unpack(uint32_t method, const uint8_t *p, uint64_t n, uint64_t size, FdTee *t)
{
    CodecSink sink = {tee_write, t};
    CodecResult res;
    switch (method) {
    case 0: return size > n ? -EINVAL : tee_copy(t, p, size);
    case 8: return inflate_stream(p, n, 0, size, &sink, &res);
    case 9: return inflate_stream(p, n, INFLATE_DEFLATE64, size, &sink, &res);
    case 12: return bzip2_decode(p, n, size, &sink, &res);
    case 14: return lzma_zip_decode(p, n, size, &sink, &res);
    case 93: return zstd_decode(p, n, size, &sink, &res);
    case 95: return xz_decode(p, n, size, &sink, &res);
    default: return -EOPNOTSUPP;
    }
}

static intptr_t zip_verify(const FdTee *t, const ArcItem *it, bool no_crc)
{
    return t->n != it->size || (!no_crc && ~t->crc != it->crc32) ? -EBADMSG : 0;
}

/* an encrypted zip member. The traditional cipher only has a one-byte check of the password: data that does not decode after it means a wrong one */
static intptr_t zip_locked(const ArcSource *s, const ArcItem *it, FdTee *t)
{
    ZipLock l;
    ZipPlain z;
    intptr_t r = zip_lock_open(s, it, &l);
    if (r) return r;
    bool weak = !l.aes, no_crc = l.no_crc;
    if (!l.method) {                                                           /* stored: no copy in between */
        CodecSink sink = {tee_write, t};
        r = l.n == it->size ? zip_lock_read(&l, &sink, t->x) : -EINVAL;
    } else {
        r = zip_plain_read(&l, t->x, &z);
        if (!r) {
            r = zip_unpack(l.method, z.p, z.n, it->size, t);
            zip_plain_free(&z);
        }
    }
    zip_lock_close(&l);
    if (!r) r = zip_verify(t, it, no_crc);
    bool data = r == -EINVAL || r == -EBADMSG || r == -EFBIG;
    if (weak && data && !t->err) r = -EKEYREJECTED;
    return r;
}

intptr_t arc_extract_to(const ArcSource *s, const ArcItem *it, int fd, ArcXfer *x)
{
    if (x) x->sink_err = 0;
    if (it->flags & (ARC_F_DIR | ARC_F_UNSAFE | ARC_F_SPECIAL)) return -EINVAL;
    if ((it->flags & ARC_F_ENCRYPTED) && s->type == ARC_7Z && (s->lazy_max || it->off > s->len || it->size > s->len - it->off)) {
        size_t n;
        return secret_get(&n) ? -EFBIG : -ENOKEY;                              /* left out when the archive was opened: arc_materialize_begin */
    }
    if (it->flags & ARC_F_TRUNCATED) return -EBADMSG;                          /* the archive ends inside this member */
    if ((it->flags & (ARC_F_SYMLINK | ARC_F_HARDLINK)) && !(x && x->buf)) return -EOPNOTSUPP;
    bool plain = s->type == ARC_ZIP ? !it->method && !(it->flags & ARC_F_ENCRYPTED) : it->method || !s->lazy_max;
    return plain || g_isolated ? arc_extract_here(s, it, fd, x) : arc_box_extract(s, it, fd, x);   /* bytes to copy, or to decode */
}

intptr_t arc_extract_here(const ArcSource *s, const ArcItem *it, int fd, ArcXfer *x)
{
    FdTee t = {fd, 0xFFFFFFFFu, 0, x, 0};
    if (s->type != ARC_ZIP) {                                                  /* tar: the bytes in place */
        if (it->method) return -EOPNOTSUPP;                                    /* 7z: a folder that could not be decoded */
        if (it->off > s->len || it->size > s->len - it->off) return -EINVAL;
        intptr_t c = s->lazy_max ? lazy_copy(s, &t, it->off, it->size) : tee_copy(&t, s->data + it->off, it->size);
        return !c && (it->flags & ARC_F_CRC) && ~t.crc != it->crc32 ? -EBADMSG : c;
    }
    if (it->flags & ARC_F_ENCRYPTED) return zip_locked(s, it, &t);
    const uint8_t *p;
    uint64_t comp;
    intptr_t r = zip_data(s, it, &p, &comp);
    if (!r) r = zip_unpack(it->method, p, comp, it->size, &t);
    return r ? r : zip_verify(&t, it, false);
}

intptr_t arc_zip_packed(const ArcSource *s, const ArcItem *it, const uint8_t **p)
{
    uint64_t comp;
    intptr_t r = zip_data(s, it, p, &comp);
    return r ? r : comp < it->comp_size ? -EINVAL : 0;
}

intptr_t arc_extract_item(const ArcSource *s, const ArcItem *it, int fd) { return arc_extract_to(s, it, fd, nullptr); }
