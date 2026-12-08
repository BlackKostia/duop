/* src/fs/zstd_enc.c - the Zstandard compressor: frame, blocks and the input window (RFC 8878; freestanding C23; include/duop_zstd_enc.h).
 *
 * Input collects in a 2 MiB buffer; a block of 128 KiB is compressed as soon as more than that is waiting, so blocks start at fixed offsets of the
 * input and the last one (made by zstd_enc_finish) is never empty unless the input is. When the buffer is full the last 1 MiB (the window) moves
 * to its front - always by a multiple of the block size, so the chain slots of the match finder stay where they are. A block is RLE when all its
 * bytes are equal, compressed when that is smaller than the raw bytes, raw otherwise; a raw block leaves the repeat offsets as they were, as the
 * decoder does. The frame ends with the low 32 bits of the XXH64 of the input. */
#include "duop_zstd_enc_int.h"
#include "duop_oop.h"

static const ZeLevel g_levels[4] = {
    {0, 0, false, false},                                              /* 0: raw blocks */
    {2, 32, false, true},                                              /* 1: greedy, chains of two, faster through data without matches */
    {6, 64, false, false},                                             /* 2: greedy, short chains */
    {24, 128, true, false},                                            /* 3: lazy, longer chains */
};

void zstd_enc_free(ZstdEnc *z)
{
    if (!z) return;
    mem_free(z->buf);
    mem_free(z->hash);
    mem_free(z->chain);
    mem_free(z->seq);
    mem_free(z->lit);
    mem_free(z->llc);
    mem_free(z->out);
    mem_free(z);
}

/* the tables of a compressing level: 0, or -ENOMEM */
static int alloc_tables(ZstdEnc *z)
{
    z->hash = mem_alloc((size_t)4 << ZE_HLOG);
    z->chain = mem_alloc((size_t)4 << ZE_CLOG);
    z->seq = mem_alloc(sizeof(ZeSeq) * ZE_MAXSEQ);
    z->lit = mem_alloc(ZE_BLOCK + 32);
    z->llc = mem_alloc(3 * (size_t)ZE_MAXSEQ);
    z->out = mem_alloc(ZE_OUT);
    if (!z->hash || !z->chain || !z->seq || !z->lit || !z->llc || !z->out) return -ENOMEM;
    z->mlc = z->llc + ZE_MAXSEQ;
    z->ofc = z->mlc + ZE_MAXSEQ;
    mem_zero(z->hash, (size_t)4 << ZE_HLOG);
    mem_zero(z->chain, (size_t)4 << ZE_CLOG);
    for (int k = 0; k < 3; k++)
        if (ze_fse_predef(&z->pre[k], k)) return -ENOMEM;
    return 0;
}

ZstdEnc *zstd_enc_new(int level, const CodecSink *sink)
{
    ZstdEnc *z = mem_alloc(sizeof *z);
    if (!z) return nullptr;
    mem_zero(z, sizeof *z);
    z->level = level < 0 ? 0 : level > 3 ? 3 : level;
    z->lv = g_levels[z->level];
    z->sink = sink;
    z->rep[0] = 1;
    z->rep[1] = 4;
    z->rep[2] = 8;
    xxh64_init(&z->xxh);
    z->buf = mem_alloc(ZE_BUF);
    if (!z->buf || (z->level && alloc_tables(z))) {
        zstd_enc_free(z);
        return nullptr;
    }
    return z;
}

static int put(ZstdEnc *z, const uint8_t *p, size_t n)
{
    intptr_t r = z->sink->write(z->sink->ctx, p, n);
    return r < 0 ? (int)r : 0;
}

/* a block (the frame header before the first): type 0 raw, 1 RLE, 2 compressed; size: the bytes it stands for (raw / RLE) or its payload */
static int emit(ZstdEnc *z, uint32_t type, const uint8_t *p, size_t psize, size_t size, bool last)
{
    if (!z->started) {
        uint8_t h[6] = {0x28, 0xB5, 0x2F, 0xFD, 0x04, (uint8_t)((ZE_WLOG - 10) << 3)};   /* checksum, no content size, window 2^20 */
        int r = put(z, h, sizeof h);
        if (r) return r;
        z->started = true;
    }
    uint32_t bh = (last ? 1u : 0u) | type << 1 | (uint32_t)size << 3;
    uint8_t h[3] = {(uint8_t)bh, (uint8_t)(bh >> 8), (uint8_t)(bh >> 16)};
    int r = put(z, h, sizeof h);
    return r || !psize ? r : put(z, p, psize);
}

/* buf[start, end) compressed into z->out: its size, or 0 when that is not smaller than the raw block (the repeat offsets stay then) */
static size_t compress(ZstdEnc *z, size_t start, size_t end)
{
    uint32_t rep[3] = {z->rep[0], z->rep[1], z->rep[2]};
    size_t raw = end - start, cap = raw < ZE_OUT ? raw : ZE_OUT;
    ze_parse(z, start, end);
    size_t l = ze_literals(z, z->out, cap), s = l ? ze_sequences(z, z->out + l, cap - l) : 0;
    if (s && l + s < raw) return l + s;
    z->rep[0] = rep[0];
    z->rep[1] = rep[1];
    z->rep[2] = rep[2];
    return 0;
}

static int block(ZstdEnc *z, size_t start, size_t end, bool last)
{
    const uint8_t *b = z->buf + start;
    size_t n = end - start, i = 1;
    if (n > 1 && z->level) {
        while (i < n && b[i] == b[0]) i++;
        if (i == n) return emit(z, 1, b, 1, n, last);
        size_t c = compress(z, start, end);
        if (c) return emit(z, 2, z->out, c, c, last);
    }
    return emit(z, 0, b, n, n, last);
}

/* the buffer is full: the last window moves to the front */
static void slide(ZstdEnc *z)
{
    size_t shift = z->cur - ZE_WIN;
    __builtin_memmove(z->buf, z->buf + shift, z->end - shift);
    z->cur -= shift;
    z->end -= shift;
    if (z->hash) ze_rebase(z, shift);
}

int zstd_enc_write(ZstdEnc *z, const uint8_t *buf, size_t len)
{
    if (z->err) return z->err;
    if (z->finished) return z->err = -EINVAL;
    xxh64_update(&z->xxh, buf, len);
    while (len) {
        if (z->end == ZE_BUF) slide(z);
        size_t k = ZE_BUF - z->end < len ? ZE_BUF - z->end : len;
        __builtin_memcpy(z->buf + z->end, buf, k);
        z->end += k;
        buf += k;
        len -= k;
        while (z->end - z->cur > ZE_BLOCK) {
            int r = block(z, z->cur, z->cur + ZE_BLOCK, false);
            if (r) return z->err = r;
            z->cur += ZE_BLOCK;
        }
    }
    return 0;
}

int zstd_enc_finish(ZstdEnc *z)
{
    if (z->err) return z->err;
    if (z->finished) return z->err = -EINVAL;
    z->finished = true;
    int r = block(z, z->cur, z->end, true);
    z->cur = z->end;
    if (!r) {
        uint32_t h = (uint32_t)xxh64_digest(&z->xxh);
        uint8_t t[4] = {(uint8_t)h, (uint8_t)(h >> 8), (uint8_t)(h >> 16), (uint8_t)(h >> 24)};
        r = put(z, t, sizeof t);
    }
    return r ? (z->err = r) : 0;
}
