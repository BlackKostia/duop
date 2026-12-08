/* include/duop_zstd_enc_int.h - what the files of the Zstandard compressor share (src/fs/zstd_enc.c: frame, blocks, input window; zstd_enc_match.c:
 * the match finder; zstd_enc_fse.c: FSE tables; zstd_enc_lit.c: the literals section; zstd_enc_seq.c: the sequences section).
 *
 * Bits are written LSB first into a forward buffer and closed with a 1 bit (the end mark) and zero padding: the decoder reads such a stream backwards,
 * most significant bit first, so whatever is written last is read first. Every FSE table of the encoder is built from the decoder's own table of the
 * same distribution (zstd_fse.c), so encoder and decoder can never disagree about a state. */
#pragma once
#include "duop_hash.h"
#include "duop_zstd_enc.h"
#include "duop_zstd_int.h"

enum {
    ZE_BLOCK = 128 << 10,              /* the input of one block */
    ZE_WLOG = 20, ZE_WIN = 1 << ZE_WLOG, ZE_BUF = 2 * ZE_WIN,           /* the window (frame header: 1 MiB) and the input buffer */
    ZE_HLOG = 17, ZE_CLOG = 17, ZE_MINMATCH = 4,
    ZE_MAXSEQ = ZE_BLOCK / ZE_MINMATCH + 1,
    ZE_OUT = ZE_BLOCK + 1024,          /* a compressed block is kept only when it is smaller than the raw one */
};
static_assert(ZE_CLOG <= 17, "a slide moves positions by a multiple of ZE_BLOCK: chain slots must not move");

typedef struct ZeBits { uint8_t *p; size_t n, cap; uint64_t acc; uint32_t cnt; bool over; } ZeBits;

static inline void zb_init(ZeBits *b, uint8_t *p, size_t cap) { *b = (ZeBits){p, 0, cap, 0, 0, false}; }

static inline void zb_put(ZeBits *b, uint64_t v, uint32_t nb)          /* nb <= 32, v < 2^nb */
{
    b->acc |= v << b->cnt;
    b->cnt += nb;
    while (b->cnt >= 8) {
        if (b->n < b->cap) b->p[b->n++] = (uint8_t)b->acc;
        else b->over = true;
        b->acc >>= 8;
        b->cnt -= 8;
    }
}

static inline size_t zb_pad(ZeBits *b)                                  /* the last bits up to a byte: bytes written, 0 when it did not fit */
{
    if (b->cnt) zb_put(b, 0, 8 - b->cnt);
    return b->over ? 0 : b->n;
}

static inline size_t zb_close(ZeBits *b)                                /* the end mark, then the padding */
{
    zb_put(b, 1, 1);
    return zb_pad(b);
}

/* an FSE table for encoding: the decoder's cells, and per symbol its cells in increasing order (the k-th has next state count + k) */
typedef struct ZeFse {
    FseTable dt;
    uint16_t first[64], cnt[64];       /* cnt: |normalized count| (a "less than one" symbol has one cell) */
    uint16_t cells[1u << ZSTD_FSE_LOG];
    uint32_t nsym;
    bool rle;                          /* one symbol, no bits at all */
} ZeFse;

typedef struct ZeSeq { uint32_t ll, ml, off; } ZeSeq;                   /* off: the distance back; replaced by the offset value when encoded */

typedef struct ZeLevel { uint32_t depth, nice; bool lazy, accel; } ZeLevel;

struct ZstdEnc {
    const CodecSink *sink;
    int level, err;
    ZeLevel lv;
    bool started, finished;
    uint8_t *buf;                      /* ZE_BUF: [0, cur) history, [cur, end) not compressed yet */
    size_t cur, end;
    uint32_t *hash, *chain;            /* positions + 1 (0: none) */
    uint32_t prep;                     /* the last distance the match finder used */
    uint32_t rep[3];                   /* the repeat offsets as the decoder keeps them */
    ZeSeq *seq;
    uint32_t nseq;
    uint8_t *lit, *llc, *mlc, *ofc;
    size_t nlit;
    uint8_t *out;                      /* the compressed block being built */
    Xxh64 xxh;
    ZeFse pre[3], tab[3], wt;          /* predefined and own tables (literal lengths, offsets, match lengths), the Huffman weights */
};

/* zstd_enc_match.c: the sequences and literals of buf[start, end) into z->seq / z->lit */
void ze_parse(ZstdEnc *z, size_t start, size_t end);
void ze_rebase(ZstdEnc *z, size_t shift);                               /* positions after the input moved down by shift */
/* zstd_enc_fse.c */
int ze_fse_from_dt(ZeFse *f, uint32_t nsym);                            /* the encoder side of f->dt: 0, or -EINVAL for a table that is not a distribution */
int ze_fse_predef(ZeFse *f, int which);                                 /* 0 literal lengths, 1 offsets, 2 match lengths */
void ze_fse_rle(ZeFse *f, uint32_t sym);                                /* one symbol: no bits */
/* An own table for count[0, nsym) (at least two distinct symbols): its description into d (cap bytes) and f built from it; description bytes, or 0 */
size_t ze_fse_own(ZeFse *f, const uint32_t *count, uint32_t nsym, uint32_t max_log, uint8_t *d, size_t cap);
uint64_t ze_fse_cost(const ZeFse *f, const uint32_t *count, uint32_t nsym);   /* 1/16 bits of coding count[] with f; UINT64_MAX when a symbol is missing */
uint32_t ze_fse_start(const ZeFse *f, uint32_t sym);                   /* a state that decodes sym */
uint32_t ze_fse_enc(const ZeFse *f, uint32_t sym, uint32_t next, ZeBits *b);   /* the state before `next` that decodes sym; its bits go to b */
/* zstd_enc_lit.c: the literals section of z->lit[0, nlit) at dst: bytes, or 0 when it does not fit in cap */
size_t ze_literals(ZstdEnc *z, uint8_t *dst, size_t cap);
/* zstd_enc_seq.c: the sequences section of z->seq (the repeat offsets advance as the decoder's will) at dst: bytes, or 0 when it does not fit */
size_t ze_sequences(ZstdEnc *z, uint8_t *dst, size_t cap);
