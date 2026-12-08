/* src/fs/lzma_alone.c - LZMA1: the .lzma file and the data of zip method 14 (freestanding C23).
 *
 * Both are one LZMA stream with the five-byte properties (lc / lp / pb byte, dictionary size). A .lzma file puts them in a 13-byte header
 * with the uncompressed size (all ones: unknown); zip method 14 puts a 4-byte version / size prefix before them and takes the size from the
 * entry. With an unknown size the stream must end with the end marker; with a known size it ends after that many bytes, optionally followed
 * by the marker. Either way the range coder must have used up the input exactly. The ring is as large as the dictionary (or the data, when
 * that is smaller), so a stream of any size costs the same RAM. lc + lp above 4 - which LZMA2 forbids and no real encoder writes - and a
 * dictionary beyond g_xz_dict_max are -EOPNOTSUPP. */
#include "duop_oop.h"
#include "duop_xz_int.h"

#define SIZE_UNKNOWN UINT64_MAX

/* produces the data into the ring and delivers it; stops at usize bytes (when known) or at the end marker */
static int run(Lzma *z, XzOut *o, uint64_t usize)
{
    bool known = usize != SIZE_UNKNOWN;
    uint64_t left = usize;
    while (!known || left) {
        size_t room = z->size - z->pos, step = known && left < room ? (size_t)left : room, before = z->pos;
        int r = lzma_run(z, z->pos + step);
        if (known) left -= z->pos - before;
        int w = lzma_ring_flush(z, o);
        if (w) return w;
        if (r < 0) return r;
        if (r == 1) return (known && left) || !lzma_rc_finished(z) ? -EINVAL : 0;      /* the end marker, and nothing after it */
    }
    if (z->pending) return -EINVAL;                                                    /* a match that runs past the size */
    if (lzma_rc_finished(z)) return 0;
    return lzma_end_marker(z) || !lzma_rc_finished(z) ? -EINVAL : 0;                   /* a marker after the last byte, then the end */
}

/* the stream at src[0, n) behind a header of `hdr` bytes: consumed = hdr + n when it decodes */
static intptr_t decode(uint32_t props, uint32_t dict, uint64_t usize, const uint8_t *src, size_t n, size_t hdr, uint64_t max_out, const CodecSink *sink, CodecResult *res)
{
    res->consumed = res->produced = 0;
    if (props > (4 * 5 + 4) * 9 + 8) return -EINVAL;
    if (dict > g_xz_dict_max) return -EOPNOTSUPP;
    Lzma *z = mem_alloc(sizeof *z);
    if (!z) return -ENOMEM;
    mem_zero(z, sizeof *z);
    z->allow_end = true;
    intptr_t rc = -EOPNOTSUPP;
    if (lzma_set_props(z, props)) {
        uint64_t need = usize < dict ? usize : dict;                        /* history never needs more than the data */
        size_t size = (need < 4096 ? 4096 : (size_t)need + 15) & ~(size_t)15;
        z->buf = mem_alloc(size);
        z->size = size;
        lzma_reset_state(z);
        rc = !z->buf ? -ENOMEM : lzma_rc_init(z, src, n);
    }
    XzOut o = {sink, max_out, 0, 0, nullptr, nullptr, nullptr};
    if (!rc) rc = run(z, &o, usize);
    if (!rc) res->consumed = hdr + n;
    res->produced = o.produced;
    mem_free(z->buf);
    mem_free(z);
    return rc;
}

intptr_t lzma1_decode(uint8_t props, uint32_t dict, uint64_t usize, const void *src, uint64_t n, uint64_t max_out, const CodecSink *sink, CodecResult *res)
{
    return decode(props, dict, usize, src, (size_t)n, 0, max_out, sink, res);
}

intptr_t lzma_alone_decode(const void *src, uint64_t src_len, uint64_t max_out, const CodecSink *sink, CodecResult *res)
{
    const uint8_t *p = src;
    if (src_len < 13) {
        res->consumed = res->produced = 0;
        return -EINVAL;
    }
    return decode(p[0], load_le32(p + 1), load_le64(p + 5), p + 13, (size_t)(src_len - 13), 13, max_out, sink, res);
}

intptr_t lzma_zip_decode(const void *src, uint64_t src_len, uint64_t usize, const CodecSink *sink, CodecResult *res)
{
    const uint8_t *p = src;
    if (src_len < 9 || load_le16(p + 2) != 5) {
        res->consumed = res->produced = 0;
        return -EINVAL;
    }
    return decode(p[4], load_le32(p + 5), usize, p + 9, (size_t)(src_len - 9), 9, usize, sink, res);
}

/* the header of a file that is probably a .lzma (what liblzma checks to tell one from other data): valid properties, a dictionary of 2^n or
 * 2^n + 2^(n-1), a size that is unknown or below 256 GiB, and the zero byte every range coder starts with */
bool lzma_alone_plausible(const uint8_t *h, size_t n)
{
    if (n < 14 || h[0] > (4 * 5 + 4) * 9 + 8 || h[13] != 0) return false;
    uint32_t dict = load_le32(h + 1);
    uint64_t usize = load_le64(h + 5);
    if (usize != SIZE_UNKNOWN && usize >= (1ull << 38)) return false;
    if (dict == UINT32_MAX) return true;
    uint32_t d = dict - 1;
    d |= d >> 2;
    d |= d >> 3;
    d |= d >> 4;
    d |= d >> 8;
    d |= d >> 16;
    return d + 1 == dict;
}
