/* include/duop_xz_int.h - between src/fs/xz_dec.c, lzma2_dec.c, xz_filter.c and lzma_alone.c: where decoded bytes go (through the BCJ / Delta filters of a block, to the
 * check and the sink), and the LZMA2 chunk decoder. */
#pragma once
#include "duop_lzma_int.h"

typedef struct XzFilters XzFilters;

typedef struct XzOut {
    const CodecSink *sink;
    uint64_t max_out, produced;            /* the cap over all streams, and what the sink has received */
    uint64_t block_out;                    /* bytes of the current block */
    void (*check)(void *ctx, const uint8_t *p, size_t n);   /* the integrity check of the block, fed with every byte delivered */
    void *check_ctx;
    XzFilters *flt;                        /* the filters of the block (NULL: none): LZMA2 output goes through them first */
} XzOut;

int xz_out_write(XzOut *o, const uint8_t *p, size_t n);     /* decoded bytes: through the filters of the block, if any, then xz_out_deliver */
int xz_out_deliver(XzOut *o, const uint8_t *p, size_t n);   /* to the check and the sink, in pieces of CODEC_CHUNK, never beyond max_out (-EFBIG) */
int lzma_ring_flush(Lzma *z, XzOut *o);                     /* delivers [done, pos) of the ring and wraps it when it is full */

/* xz_filter.c: the filter chain of a block header (in header order), at most three before LZMA2 */
XzFilters *xzf_new(void);
void xzf_free(XzFilters *f);
int xzf_add(XzFilters *f, uint32_t id, const uint8_t *props, size_t n);   /* 0, -EINVAL (props, too many), -EOPNOTSUPP (RISC-V) */
int xzf_push(XzOut *o, const uint8_t *p, size_t n);
int xzf_finish(XzOut *o);                                   /* the end of the block: what waits in the stages passes on unconverted */
/* The LZMA2 data of one block: chunks up to the end mark. A ring of dict_size bytes is allocated for it. 0, -EINVAL, -EFBIG, -ENOMEM, a sink error;
 * *used = bytes taken from src, the end mark included. */
int lzma2_decode(Lzma *z, XzOut *o, uint32_t dict_size, const uint8_t *src, size_t n, size_t *used);
