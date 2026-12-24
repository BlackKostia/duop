/* src/fs/inflate_stream.c - streaming RFC 1951 DEFLATE (and PKZIP Deflate64) decoder for the archive layer (freestanding C23).
 *
 * The whole compressed stream is in memory (an mmap of the archive); the output leaves through a sink in 64 KiB pieces from a ring
 * window, so the RAM in use is one ~83 KiB block whatever the size of the data - a 500 MiB entry costs the same as a 5 KiB one.
 * Unlike inflate.c (which pads a short input with zero bits and leaves the verdict to its output cap) this decoder is strict:
 *   - the input ending inside the stream is -EINVAL (zero bits are fed, but a symbol that used them is noticed at once);
 *   - an over-subscribed code, an incomplete one (more than a single code), a dynamic block without an end-of-block code, a distance
 *     before the start of the output or beyond the window, and a reserved block type are -EINVAL;
 *   - the output cap max_out is exact: the sink never receives a byte beyond it, the result is -EFBIG.
 * Huffman codes decode through an 11-bit lookup table (codes up to 15 bits fall back to the canonical bit-by-bit walk). Away from the
 * ends of the input and of the ring block_fast handles whole matches from one refill; everything it does not expect - a long code, the
 * end of the block, a match over the end of the ring, bad data - is left unread to the careful loop of block_huff, which gives the verdicts. */
#include "duop_inflate.h"
#include "duop_oop.h"
#include "duop_pal.h"

#define WSIZE 65536u
#define WMASK (WSIZE - 1)
#define FAST_BITS 11
#define FAST_SIZE (1u << FAST_BITS)
/* a table entry: value << 17 | extra bits << 13 | symbol << 4 | code length; value is the base length or distance, 0 for all other symbols */
#define E_SYM(e) ((e) >> 4 & 511u)
#define E_EXTRA(e) ((e) >> 13 & 15u)
#define E_VALUE(e) ((e) >> 17)
#define E_NOT_LITERAL 0x1000u       /* bit 8 of the symbol; alone (code length 0) it marks bits that start no code of the table */
#define FAST_IN 16                  /* block_fast: input bytes two refills may read */
#define FAST_OUT (3 + 258 + 16)     /* and the most it writes in one turn: literals, a match, the rest of its last 16 bytes */

typedef struct {
    uint32_t fast[FAST_SIZE];       /* the entries of codes up to FAST_BITS bits, indexed by the next bits */
    uint16_t count[16];             /* codes per length */
    uint16_t symbol[320];           /* symbols ordered by (length, value) */
} Code;

typedef struct {
    const uint8_t *src, *src_end, *base;
    uint64_t bitbuf;
    uint32_t bitcnt;                /* bits held in bitbuf; bits above it may already hold the next real bytes */
    uint32_t virt;                  /* zero bytes fed after the end of the input (a symbol that used them means truncation) */
    uint32_t wpos;
    uint32_t wstart;                /* bytes at the start of this lap of the ring delivered already (a resume: the history before its point) */
    bool d64;
    const CodecPoints *pts;       /* the access-point hook (inflate_stream_points), NULL otherwise */
    uint64_t floor;                 /* the first output position a distance may reach (a resume: its point minus its history) */
    uint64_t flushed, max_out;      /* bytes delivered; flushed <= max_out always */
    const CodecSink *sink;
    Code lit, dist;
    uint8_t win[WSIZE + 16];        /* ring: the byte at output position p lives at win[p & WMASK]; block_fast may read the 16 bytes behind it */
} Inf;

static const uint16_t len_base[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                      35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t len_ext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint32_t dist_base[32] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769,
                                       1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577, 32769, 49153};
static const uint8_t dist_ext[32] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14};
static const uint8_t cl_order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

static inline void refill(Inf *st)
{
    if (st->src_end - st->src >= 8) {                           /* 8 bytes at once; only whole bytes are counted */
        st->bitbuf |= load_le64(st->src) << st->bitcnt;
        uint32_t adv = (63 - st->bitcnt) >> 3;
        st->src += adv;
        st->bitcnt += adv << 3;
        return;
    }
    while (st->bitcnt <= 56) {
        if (st->src < st->src_end) st->bitbuf |= (uint64_t)*st->src++ << st->bitcnt;
        else st->virt++;
        st->bitcnt += 8;
    }
}

static inline uint32_t take(Inf *st, uint32_t n)                /* n <= 16 and bitcnt >= n (a refill before) */
{
    uint32_t v = (uint32_t)(st->bitbuf & ((1ull << n) - 1));
    st->bitbuf >>= n;
    st->bitcnt -= n;
    return v;
}

static inline bool overran(const Inf *st) { return st->virt && st->bitcnt < st->virt * 8; }

/* delivers win[0, wpos) (at most up to max_out) and starts the next lap of the ring */
static intptr_t flush(Inf *st)
{
    uint32_t n = st->wpos - st->wstart;
    bool over = false;
    if (st->max_out - st->flushed < n) {
        n = (uint32_t)(st->max_out - st->flushed);
        over = true;
    }
    if (n) {
        intptr_t r = st->sink->write(st->sink->ctx, st->win + st->wstart, n);
        if (r < 0) return r;
        st->flushed += n;
    }
    if (over) return -EFBIG;
    st->wpos = st->wstart = 0;
    return 0;
}

typedef enum { LENGTHS, LITERALS, DISTANCES } Kind;

static uint32_t entry(Kind kind, uint32_t sym, uint32_t len)
{
    uint32_t e = sym << 4 | len;
    if (kind == LITERALS && sym > 256 && sym < 286) e |= (uint32_t)len_base[sym - 257] << 17 | (uint32_t)len_ext[sym - 257] << 13;
    if (kind == DISTANCES && sym < 30) e |= dist_base[sym] << 17 | (uint32_t)dist_ext[sym] << 13;
    return e;
}

/* canonical Huffman code from code lengths (each <= 15): -EINVAL when over-subscribed or incomplete (a single code may be) */
static int code_build(Code *c, const uint8_t *lens, uint32_t n, Kind kind)
{
    uint16_t offs[17], next[17];
    for (int i = 0; i < 16; i++) c->count[i] = 0;
    for (uint32_t i = 0; i < n; i++) c->count[lens[i]]++;
    c->count[0] = 0;
    int left = 1;
    uint32_t total = 0;
    for (int len = 1; len < 16; len++) {
        left <<= 1;
        left -= c->count[len];
        if (left < 0) return -EINVAL;
        total += c->count[len];
    }
    if (left > 0 && total > 1) return -EINVAL;
    uint32_t code = 0;
    offs[1] = 0;
    for (int len = 1; len < 16; len++) {
        code = (code + c->count[len - 1]) << 1;
        next[len] = (uint16_t)code;
        offs[len + 1] = (uint16_t)(offs[len] + c->count[len]);
    }
    for (uint32_t i = 0; i < FAST_SIZE; i++) c->fast[i] = E_NOT_LITERAL;
    for (uint32_t sym = 0; sym < n; sym++) {
        uint32_t len = lens[sym];
        if (!len) continue;
        c->symbol[offs[len]++] = (uint16_t)sym;
        uint32_t cd = next[len]++, rev = 0;
        if (len > FAST_BITS) continue;
        for (uint32_t b = 0; b < len; b++) rev |= ((cd >> b) & 1u) << (len - 1 - b);   /* codes are packed MSB first */
        uint32_t e = entry(kind, sym, len);
        for (uint32_t j = rev; j < FAST_SIZE; j += 1u << len) c->fast[j] = e;
    }
    return 0;
}

static int decode_slow(Inf *st, const Code *c)
{
    uint32_t bits = (uint32_t)st->bitbuf, code = 0, first = 0, index = 0;
    for (uint32_t len = 1; len < 16; len++) {
        code |= bits & 1u;
        bits >>= 1;
        uint32_t count = c->count[len];
        if (code < first + count) {
            st->bitbuf >>= len;
            st->bitcnt -= len;
            return c->symbol[index + (code - first)];
        }
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

static inline int decode(Inf *st, const Code *c)
{
    uint32_t e = c->fast[st->bitbuf & (FAST_SIZE - 1)];
    if (e & 15) {
        st->bitbuf >>= e & 15;
        st->bitcnt -= e & 15;
        return (int)E_SYM(e);
    }
    return decode_slow(st, c);
}

static intptr_t copy_match(Inf *st, uint32_t dist, uint32_t len)
{
    uint32_t from = (st->wpos - dist) & WMASK;
    while (len) {
        uint32_t room = WSIZE - st->wpos, n = len < room ? len : room;
        for (uint32_t i = 0; i < n; i++) st->win[st->wpos + i] = st->win[(from + i) & WMASK];   /* forward: overlap repeats */
        st->wpos += n;
        from = (from + n) & WMASK;
        len -= n;
        if (st->wpos == WSIZE) {
            intptr_t r = flush(st);
            if (r) return r;
        }
    }
    return 0;
}

static inline void put64(uint8_t *to, uint64_t v)
{
    if (__BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__) v = __builtin_bswap64(v);
    __builtin_memcpy(to, &v, 8);
}

/* a match of block_fast: whole words, up to 15 bytes behind its end (positions more than 32 KiB back, which no distance reaches) */
static inline void copy_words(uint8_t *to, const uint8_t *from, uint32_t dist, uint32_t len)
{
    uint8_t *end = to + len;
    if (dist < 8) {                                             /* the period repeated until it fills a word: then whole periods back */
        uint64_t v = 0;
        for (uint32_t i = 0; i < 8; i++) v |= (uint64_t)from[i % dist] << (i * 8);
        uint32_t step = 8 - 8 % dist;
        for (; to < end; to += step) put64(to, v);
        return;
    }
    do {
        put64(to, load_le64(from));
        put64(to + 8, load_le64(from + 8));
        to += 16;
        from += 16;
    } while (to < end);
}

/* symbols as long as FAST_IN bytes of input and FAST_OUT bytes of the ring are left (not for Deflate64) */
#define REFILL() (buf |= load_le64(src) << cnt, src += (63 - cnt) >> 3, cnt |= 56)
#define NEXT() (e = lit[buf & (FAST_SIZE - 1)])
#define LITERAL() (win[wpos++] = (uint8_t)(e >> 4), buf >>= e & 15, cnt -= e & 15, NEXT())
static void block_fast(Inf *st)
{
    const uint32_t *lit = st->lit.fast, *dtab = st->dist.fast;
    const uint8_t *src = st->src, *src_stop = st->src_end - FAST_IN;
    uint8_t *win = st->win;
    uint64_t buf = st->bitbuf, before = st->flushed - st->wstart - st->floor;      /* + wpos = the bytes a distance may reach */
    uint64_t wpos = st->wpos;
    uint32_t cnt = st->bitcnt, e;
    REFILL();
    NEXT();
    while (src <= src_stop && wpos <= WSIZE - FAST_OUT) {
        REFILL();                                                                  /* at least 56 bits: e stays what it was */
        if (!(e & E_NOT_LITERAL)) {
            LITERAL();
            if (!(e & E_NOT_LITERAL)) {
                LITERAL();
                if (!(e & E_NOT_LITERAL)) {
                    LITERAL();
                    continue;
                }
            }
            REFILL();
        }
        uint32_t used = (e & 15) + E_EXTRA(e);                                     /* a match takes 11 + 5 + 11 + 13 = 40 bits at most */
        uint32_t len = E_VALUE(e) + ((uint32_t)(buf >> (e & 15)) & ((1u << E_EXTRA(e)) - 1));
        uint64_t rest = buf >> used;
        uint32_t d = dtab[rest & (FAST_SIZE - 1)];
        uint32_t dist = E_VALUE(d) + ((uint32_t)(rest >> (d & 15)) & ((1u << E_EXTRA(d)) - 1));
        uint64_t from = (wpos - dist) & WMASK;
        if (!E_VALUE(e) || !E_VALUE(d) || dist > before + wpos || from + len > WSIZE) break;   /* nothing of this symbol is taken */
        buf = rest >> ((d & 15) + E_EXTRA(d));
        cnt -= used + (d & 15) + E_EXTRA(d);
        NEXT();                                                                    /* 16 bits are left, enough for it */
        copy_words(win + wpos, win + from, dist, len);
        wpos += len;
    }
    st->src = src;
    st->bitbuf = buf;
    st->bitcnt = cnt;
    st->wpos = (uint32_t)wpos;
}

static intptr_t block_huff(Inf *st)
{
    const uint32_t ndist = st->d64 ? 32 : 30;
    for (;;) {
        if (!st->d64 && st->src_end - st->src >= FAST_IN) block_fast(st);
        refill(st);
        int s = decode(st, &st->lit);
        if (s < 0 || overran(st)) return -EINVAL;
        if (s < 256) {
            st->win[st->wpos++] = (uint8_t)s;
            if (st->wpos == WSIZE) {
                intptr_t r = flush(st);
                if (r) return r;
            }
            continue;
        }
        if (s == 256) return 0;
        s -= 257;
        if (s >= 29) return -EINVAL;
        uint32_t len = len_base[s];
        if (st->d64 && s == 28) len = 3 + take(st, 16);
        else if (len_ext[s]) len += take(st, len_ext[s]);
        refill(st);
        int d = decode(st, &st->dist);
        if (d < 0 || (uint32_t)d >= ndist) return -EINVAL;
        uint32_t dist = dist_base[d] + (dist_ext[d] ? take(st, dist_ext[d]) : 0);
        if (overran(st)) return -EINVAL;
        if (dist > st->flushed + st->wpos - st->wstart - st->floor) return -EINVAL;   /* before the first byte or the history (never beyond the window) */
        intptr_t r = copy_match(st, dist, len);
        if (r) return r;
    }
}

static intptr_t block_stored(Inf *st)
{
    uint32_t drop = st->bitcnt & 7;
    st->bitbuf >>= drop;
    st->bitcnt -= drop;
    int64_t real = (int64_t)(st->bitcnt >> 3) - (int64_t)st->virt;             /* whole real bytes still in the bit buffer */
    if (real < 0) return -EINVAL;
    st->src -= real;
    st->bitbuf = 0;
    st->bitcnt = 0;
    st->virt = 0;
    if (st->src_end - st->src < 4) return -EINVAL;
    uint32_t len = load_le16(st->src), nlen = load_le16(st->src + 2);
    st->src += 4;
    if ((~nlen & 0xFFFFu) != len) return -EINVAL;
    if (len > (uint64_t)(st->src_end - st->src)) return -EINVAL;
    while (len) {
        uint32_t room = WSIZE - st->wpos, n = len < room ? len : room;
        mem_copy(st->win + st->wpos, st->src, n);
        st->wpos += n;
        st->src += n;
        len -= n;
        if (st->wpos == WSIZE) {
            intptr_t r = flush(st);
            if (r) return r;
        }
    }
    return 0;
}

static intptr_t build_fixed(Inf *st)
{
    uint8_t l[288];
    int i = 0;
    for (; i < 144; i++) l[i] = 8;
    for (; i < 256; i++) l[i] = 9;
    for (; i < 280; i++) l[i] = 7;
    for (; i < 288; i++) l[i] = 8;
    if (code_build(&st->lit, l, 288, LITERALS) < 0) return -EINVAL;
    for (i = 0; i < 32; i++) l[i] = 5;
    return code_build(&st->dist, l, 32, DISTANCES) < 0 ? -EINVAL : 0;
}

/* the code-length symbols of a dynamic header: total lengths into lens[] */
static intptr_t read_lengths(Inf *st, uint8_t *lens, uint32_t total)
{
    uint32_t n = 0;
    while (n < total) {
        refill(st);
        int s = decode(st, &st->lit);                                          /* the code-length code lives in the lit slot */
        if (s < 0 || overran(st)) return -EINVAL;
        if (s < 16) {
            lens[n++] = (uint8_t)s;
            continue;
        }
        uint32_t rep;
        uint8_t v = 0;
        if (s == 16) {
            if (!n) return -EINVAL;
            rep = 3 + take(st, 2);
            v = lens[n - 1];
        } else if (s == 17) {
            rep = 3 + take(st, 3);
        } else {
            rep = 11 + take(st, 7);
        }
        if (overran(st) || rep > total - n) return -EINVAL;
        while (rep--) lens[n++] = v;
    }
    return 0;
}

static intptr_t load_dynamic(Inf *st)
{
    uint8_t lens[320];
    for (int i = 0; i < 320; i++) lens[i] = 0;
    refill(st);
    uint32_t hlit = take(st, 5) + 257, hdist = take(st, 5) + 1, hclen = take(st, 4) + 4;
    if (hlit > 286 || hdist > (st->d64 ? 32u : 30u)) return -EINVAL;
    for (uint32_t i = 0; i < hclen; i++) {
        refill(st);
        lens[cl_order[i]] = (uint8_t)take(st, 3);
    }
    if (overran(st) || code_build(&st->lit, lens, 19, LENGTHS) < 0) return -EINVAL;
    uint8_t all[320];
    for (int i = 0; i < 320; i++) all[i] = 0;
    intptr_t r = read_lengths(st, all, hlit + hdist);
    if (r) return r;
    if (!all[256]) return -EINVAL;                                             /* no end-of-block code */
    if (code_build(&st->lit, all, hlit, LITERALS) < 0 || code_build(&st->dist, all + hlit, hdist, DISTANCES) < 0) return -EINVAL;
    return 0;
}

static intptr_t inflate_blocks(Inf *st)
{
    bool last;
    do {
        uint64_t out = st->flushed + st->wpos - st->wstart;
        if (st->pts && out && !st->virt) {                                     /* a block boundary: where decoding can start again */
            CodecPoint pt = {(uint64_t)(st->src - st->base) * 8 - st->bitcnt, out, st->win, (uint32_t)(out & WMASK), out < 32768 ? (uint32_t)out : 32768, 0};
            st->pts->fn(st->pts->ctx, &pt);
        }
        refill(st);
        last = take(st, 1) != 0;
        uint32_t type = take(st, 2);
        intptr_t r = -EINVAL;
        if (type == 0) {
            r = block_stored(st);
        } else if (type == 1) {
            r = build_fixed(st);
            if (!r) r = block_huff(st);
        } else if (type == 2) {
            r = load_dynamic(st);
            if (!r) r = block_huff(st);
        }
        if (r) return r;
        if (overran(st)) return -EINVAL;
    } while (!last);
    return flush(st);
}

static Inf *inf_new(const void *src, uint64_t src_len, uint64_t max_out, const CodecSink *sink)
{
    Inf *st = mem_alloc(sizeof *st);
    if (!st) return nullptr;
    st->src = st->base = src;
    st->src_end = (const uint8_t *)src + src_len;
    st->bitbuf = 0;
    st->bitcnt = st->virt = st->wpos = st->wstart = 0;
    st->d64 = false;
    st->pts = nullptr;
    st->floor = 0;
    st->flushed = 0;
    st->max_out = max_out;
    st->sink = sink;
    return st;
}

/* the blocks decoded; produced counts from out0; consumed is the end of the stream from base */
static intptr_t inf_run(Inf *st, uint64_t out0, CodecResult *res)
{
    intptr_t r = inflate_blocks(st);
    res->produced = st->flushed - out0;
    if (r == 0) {
        int64_t real = (int64_t)(st->bitcnt >> 3) - (int64_t)st->virt;         /* whole unread bytes behind the final block */
        if (real < 0) r = -EINVAL;
        else res->consumed = (uint64_t)(st->src - st->base) - (uint64_t)real;
    }
    mem_free(st);
    return r;
}

intptr_t inflate_stream(const void *src, uint64_t src_len, uint32_t flags, uint64_t max_out, const CodecSink *sink, CodecResult *res)
{
    res->consumed = res->produced = 0;
    Inf *st = inf_new(src, src_len, max_out, sink);
    if (!st) return -ENOMEM;
    st->d64 = flags & INFLATE_DEFLATE64;
    return inf_run(st, 0, res);
}

intptr_t inflate_stream_points(const void *src, uint64_t src_len, uint64_t max_out, const CodecSink *sink, CodecResult *res, const CodecPoints *pts)
{
    res->consumed = res->produced = 0;
    Inf *st = inf_new(src, src_len, max_out, sink);
    if (!st) return -ENOMEM;
    st->pts = pts;
    return inf_run(st, 0, res);
}

intptr_t inflate_resume(const void *src, uint64_t src_len, const CodecAt *at, uint64_t max_out, const CodecSink *sink, CodecResult *res)
{
    res->consumed = res->produced = 0;
    if (at->in_bit / 8 > src_len || at->wlen > 32768 || at->wlen > at->out) return -EINVAL;
    Inf *st = inf_new(src, src_len, max_out > UINT64_MAX - at->out ? UINT64_MAX : at->out + max_out, sink);
    if (!st) return -ENOMEM;
    st->src += at->in_bit / 8;
    st->wpos = st->wstart = (uint32_t)(at->out & WMASK);                       /* the history counts as delivered: output position p stays at win[p & WMASK] */
    st->flushed = at->out;
    st->floor = at->out - at->wlen;
    for (uint32_t i = 0; i < at->wlen; i++) st->win[(at->out - at->wlen + i) & WMASK] = at->win[i];
    if (at->in_bit & 7) {
        refill(st);
        (void)take(st, (uint32_t)(at->in_bit & 7));
    }
    return inf_run(st, at->out, res);
}
