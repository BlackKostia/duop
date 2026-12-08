/* src/fs/zstd_enc_match.c - the match finder of the Zstandard compressor (freestanding C23).
 *
 * Every position is hashed by its next four bytes into a table of the last position with that hash, which chains the earlier ones (a chain slot
 * per position modulo 128 KiB, so a chain reaches 128 KiB back while the table alone reaches the whole 1 MiB window). The last distance is tried
 * first. Level 1 follows two links and skips faster through data without matches; level 2 follows six; level 3 follows 24 and also looks one
 * byte ahead for a longer match (lazy). Matches never reach outside the window or past the end of the block, and they grow backwards over the literals before
 * them. The parse only finds sequences: how they are coded (repeat offsets included) is zstd_enc_seq.c's business. */
#include "duop_zstd_enc_int.h"
#include "duop_oop.h"

enum { CMASK = (1 << ZE_CLOG) - 1 };

static inline uint32_t hash4(const uint8_t *p) { return (load_le32(p) * 2654435761u) >> (32 - ZE_HLOG); }

/* the length of the common run of a and b, at most `max` bytes */
static uint32_t common(const uint8_t *a, const uint8_t *b, uint32_t max)
{
    uint32_t n = 0;
    while (n + 8 <= max) {
        uint64_t x = load_le64(a + n) ^ load_le64(b + n);
        if (x) return n + ((uint32_t)__builtin_ctzll(x) >> 3);
        n += 8;
    }
    while (n < max && a[n] == b[n]) n++;
    return n;
}

static void insert(ZstdEnc *z, size_t p)
{
    uint32_t h = hash4(z->buf + p);
    z->chain[p & CMASK] = z->hash[h];
    z->hash[h] = (uint32_t)p + 1;
}

/* the longest match for p (inserted on the way) within the window and before lim: its length (0 for none), *dist */
static uint32_t find(ZstdEnc *z, size_t p, size_t lim, uint32_t *dist)
{
    const uint8_t *b = z->buf;
    uint32_t h = hash4(b + p), cand = z->hash[h], best = 0, depth = z->lv.depth, max = (uint32_t)(lim - p);
    z->chain[p & CMASK] = cand;
    z->hash[h] = (uint32_t)p + 1;
    while (cand && depth--) {
        size_t c = cand - 1;
        if (c >= p || p - c > ZE_WIN) break;
        if (b[c + best] == b[p + best] && load_le32(b + c) == load_le32(b + p)) {
            uint32_t n = common(b + c, b + p, max);
            if (n > best) {
                best = n;
                *dist = (uint32_t)(p - c);
                if (n >= z->lv.nice || n == max) break;
            }
        }
        if (p - c > CMASK) break;                      /* its chain slot may belong to a newer position */
        uint32_t next = z->chain[c & CMASK];
        if (next >= cand) break;                                        /* a slot reused by a newer position: the chain ends */
        cand = next;
    }
    return best >= ZE_MINMATCH ? best : 0;
}

static void add_seq(ZstdEnc *z, size_t anchor, size_t p, uint32_t len, uint32_t dist)
{
    ZeSeq *s = &z->seq[z->nseq++];
    s->ll = (uint32_t)(p - anchor);
    s->ml = len;
    s->off = dist;
    __builtin_memcpy(z->lit + z->nlit, z->buf + anchor, p - anchor);
    z->nlit += p - anchor;
}

/* the match at p: the last distance again (levels 2-3) or the best of the table, one byte later when that is longer (level 3);
 * *ins: the first position not inserted yet */
static uint32_t best_at(ZstdEnc *z, size_t *pp, size_t end, uint32_t *dist, size_t *ins)
{
    size_t p = *pp;
    const uint8_t *b = z->buf;
    uint32_t len = 0, d = 0;
    if (z->prep && p >= z->prep && load_le32(b + p) == load_le32(b + p - z->prep)) {
        len = common(b + p - z->prep, b + p, (uint32_t)(end - p));
        d = z->prep;
    }
    uint32_t d2 = 0, len2 = find(z, p, end, &d2);
    *ins = p + 1;
    if (len2 > len + 1) {
        len = len2;
        d = d2;
    }
    if (z->lv.lazy && len && len < z->lv.nice && p + 1 + ZE_MINMATCH <= end) {
        uint32_t d3 = 0, len3 = find(z, p + 1, end, &d3);
        *ins = p + 2;
        if (len3 > len + 1) {
            *pp = p + 1;
            len = len3;
            d = d3;
        }
    }
    *dist = d;
    return len;
}

void ze_parse(ZstdEnc *z, size_t start, size_t end)
{
    const uint8_t *b = z->buf;
    size_t p = start, anchor = start;
    z->nseq = 0;
    z->nlit = 0;
    while (p + ZE_MINMATCH <= end) {
        uint32_t dist = 0;
        size_t at = p, ins;
        uint32_t len = best_at(z, &at, end, &dist, &ins);
        if (!len) {
            p += z->lv.accel ? 1 + ((p - anchor) >> 8) : 1;               /* level 1: faster through data without matches */
            continue;
        }
        p = at;
        while (p > anchor && p > dist && b[p - 1] == b[p - 1 - dist]) {   /* backwards over the literals */
            p--;
            len++;
        }
        add_seq(z, anchor, p, len, dist);
        size_t stop = p + len;
        for (size_t k = ins; k < stop && k + ZE_MINMATCH <= end; k++) insert(z, k);
        z->prep = dist;
        p = anchor = stop;
    }
    __builtin_memcpy(z->lit + z->nlit, b + anchor, end - anchor);       /* the literals after the last sequence */
    z->nlit += end - anchor;
}

void ze_rebase(ZstdEnc *z, size_t shift)
{
    for (uint32_t i = 0; i < (1u << ZE_HLOG); i++) z->hash[i] = z->hash[i] > shift ? z->hash[i] - (uint32_t)shift : 0;
    for (uint32_t i = 0; i <= CMASK; i++) z->chain[i] = z->chain[i] > shift ? z->chain[i] - (uint32_t)shift : 0;
}
