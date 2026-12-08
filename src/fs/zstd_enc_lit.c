/* src/fs/zstd_enc_lit.c - the literals section of a Zstandard block (RFC 8878 section 3.1.1.3.1; freestanding C23).
 *
 * Literals are raw, one repeated byte (RLE), or Huffman coded with codes of at most 11 bits (huff_len.c). The tree goes out as weights: four bits
 * each when there are at most 128 of them, else (or when smaller) FSE coded with two states taking turns; the weight of the last symbol is
 * implied. Codes are canonical in the decoder's order (long codes first, then by symbol). Up to 255 literals make one stream, more make four
 * behind a jump table. The coded form is used only when it is smaller than the raw one. */
#include "duop_zstd_enc_int.h"
#include "duop_huff.h"

enum { HUF_MAX = 11, ONE_STREAM = 256 };

typedef struct Huf { uint8_t len[256], w[256]; uint16_t code[256]; uint32_t top, mb; } Huf;

static size_t raw_header(uint8_t *d, size_t n, uint32_t type)
{
    if (n < 32) {
        d[0] = (uint8_t)(type | n << 3);
        return 1;
    }
    if (n < 4096) {
        d[0] = (uint8_t)(type | 1u << 2 | (n & 15) << 4);
        d[1] = (uint8_t)(n >> 4);
        return 2;
    }
    d[0] = (uint8_t)(type | 3u << 2 | (n & 15) << 4);
    d[1] = (uint8_t)(n >> 4);
    d[2] = (uint8_t)(n >> 12);
    return 3;
}

/* code lengths, weights and canonical codes from the byte counts (at least two distinct bytes) */
static void make_codes(Huf *h, uint32_t *freq)
{
    h->top = 0;
    for (uint32_t s = 0; s < 256; s++)
        if (freq[s]) h->top = s;
    huff_lengths(freq, h->top + 1, h->len, HUF_MAX);
    h->mb = 0;
    for (uint32_t s = 0; s <= h->top; s++)
        if (h->len[s] > h->mb) h->mb = h->len[s];
    uint32_t count[HUF_MAX + 2] = {0}, start[HUF_MAX + 2] = {0}, acc = 0;
    for (uint32_t s = 0; s <= h->top; s++) {
        h->w[s] = (uint8_t)(h->len[s] ? h->mb + 1 - h->len[s] : 0);
        count[h->w[s]]++;
    }
    for (uint32_t k = 1; k <= h->mb; k++) {                             /* short weights (long codes) first, as the decoder lays its table out */
        start[k] = acc;
        acc += count[k] << (k - 1);
    }
    for (uint32_t s = 0; s <= h->top; s++) {
        uint32_t k = h->w[s];
        if (!k) continue;
        h->code[s] = (uint16_t)(start[k] >> (k - 1));
        start[k] += 1u << (k - 1);
    }
}

/* the weights FSE coded: two states taking turns, as zstd_huf.c reads them back; bytes, or 0 */
static size_t weights_fse(ZstdEnc *z, const uint8_t *w, uint32_t nw, uint8_t *d, size_t cap)
{
    uint32_t count[13] = {0};
    if (nw < 2) return 0;
    for (uint32_t i = 0; i < nw; i++) count[w[i]]++;
    for (uint32_t s = 0; s < 13; s++)
        if (count[s] == nw) return 0;                                   /* one weight only: a state with no bits would not end the stream */
    size_t hn = ze_fse_own(&z->wt, count, 13, 6, d, cap);
    if (!hn) return 0;
    ZeBits b;
    zb_init(&b, d + hn, cap - hn);
    uint32_t st[2];
    st[(nw - 1) & 1] = ze_fse_start(&z->wt, w[nw - 1]);
    st[(nw - 2) & 1] = ze_fse_start(&z->wt, w[nw - 2]);
    for (uint32_t i = nw - 2; i-- > 0;) st[i & 1] = ze_fse_enc(&z->wt, w[i], st[i & 1], &b);
    zb_put(&b, st[1], z->wt.dt.log);
    zb_put(&b, st[0], z->wt.dt.log);
    size_t n = zb_close(&b);
    return n ? hn + n : 0;
}

/* the tree description: bytes, or 0 when it cannot be written */
static size_t tree(ZstdEnc *z, const Huf *h, uint8_t *d, size_t cap)
{
    uint32_t nw = h->top;                                               /* the weight of the last symbol is implied */
    size_t direct = nw <= 128 ? 1 + (nw + 1) / 2 : SIZE_MAX;
    uint8_t tmp[160];
    size_t f = weights_fse(z, h->w, nw, tmp, sizeof tmp);
    if (f && f <= 127 && f + 1 < direct) {
        if (1 + f > cap) return 0;
        d[0] = (uint8_t)f;
        __builtin_memcpy(d + 1, tmp, f);
        return 1 + f;
    }
    if (direct > cap) return 0;
    d[0] = (uint8_t)(127 + nw);
    for (uint32_t i = 0; i < nw; i += 2) d[1 + i / 2] = (uint8_t)(h->w[i] << 4 | (i + 1 < nw ? h->w[i + 1] : 0));
    return direct;
}

/* one stream of lit[0, n): the last literal first, so the decoder reads the first one first */
static size_t stream(const Huf *h, const uint8_t *lit, size_t n, uint8_t *d, size_t cap)
{
    ZeBits b;
    zb_init(&b, d, cap);
    for (size_t i = n; i-- > 0;) zb_put(&b, h->code[lit[i]], h->len[lit[i]]);
    return zb_close(&b);
}

/* the Huffman coded literals (header, tree, streams): bytes, or 0 when they do not fit in cap */
static size_t coded(ZstdEnc *z, const Huf *h, uint8_t *dst, size_t cap)
{
    size_t n = z->nlit, hdr = n < 1024 ? 3 : n < 16384 ? 4 : 5;
    if (cap < hdr + 8) return 0;
    uint8_t *p = dst + hdr, *lim = dst + cap;
    size_t t = tree(z, h, p, (size_t)(lim - p));
    if (!t) return 0;
    p += t;
    if (n < ONE_STREAM) {
        size_t s = stream(h, z->lit, n, p, (size_t)(lim - p));
        if (!s) return 0;
        p += s;
    } else {
        size_t seg = (n + 3) / 4;
        uint8_t *jump = p;
        if (lim - p < 6) return 0;
        p += 6;
        for (int k = 0; k < 4; k++) {
            size_t a = seg * (size_t)k, e = k == 3 ? n : a + seg;
            size_t s = stream(h, z->lit + a, e - a, p, (size_t)(lim - p));
            if (!s || s > 0xFFFF) return 0;
            if (k < 3) {
                jump[2 * k] = (uint8_t)s;
                jump[2 * k + 1] = (uint8_t)(s >> 8);
            }
            p += s;
        }
    }
    uint64_t comp = (uint64_t)(p - dst) - hdr, bits = hdr == 3 ? 10 : hdr == 4 ? 14 : 18;
    if (comp >> bits) return 0;
    uint64_t fmt = n < ONE_STREAM ? 0 : hdr == 3 ? 1 : hdr == 4 ? 2 : 3;
    uint64_t v = 2 | fmt << 2 | (uint64_t)n << 4 | comp << (4 + bits);
    for (size_t k = 0; k < hdr; k++) dst[k] = (uint8_t)(v >> (8 * k));
    return (size_t)(p - dst);
}

size_t ze_literals(ZstdEnc *z, uint8_t *dst, size_t cap)
{
    size_t n = z->nlit;
    uint32_t freq[256] = {0}, distinct = 0;
    for (size_t i = 0; i < n; i++) freq[z->lit[i]]++;
    for (uint32_t s = 0; s < 256; s++) distinct += freq[s] != 0;
    if (distinct == 1 && n > 2) {                                       /* one byte repeated */
        size_t h = raw_header(dst, n, 1);
        dst[h] = z->lit[0];
        return h + 1;
    }
    size_t raw = (n < 32 ? 1 : n < 4096 ? 2 : 3) + n;
    if (n >= 64 && distinct > 1) {
        Huf h;
        make_codes(&h, freq);
        size_t c = coded(z, &h, dst, cap < raw ? cap : raw);
        if (c && c < raw) return c;
    }
    if (raw > cap) return 0;
    size_t hl = raw_header(dst, n, 0);
    __builtin_memcpy(dst + hl, z->lit, n);
    return hl + n;
}
