/* src/fs/zstd_enc_fse.c - the FSE tables of the Zstandard compressor (RFC 8878 section 4.1; freestanding C23).
 *
 * An own table is made from symbol counts: they are normalized to a power of two (a symbol rarer than one cell gets "less than one", -1; the rest
 * is shared out by the largest remainders), the description is written as the format says, and then read back by the decoder (zstd_fse_read) to get
 * the cells. The encoder works from those cells: the k-th cell of a symbol with count c has the next state c + k, so the state before a known next
 * state is found by arithmetic, and encoder and decoder can never disagree. Costs are estimated in 1/16 bits from the counts. */
#include "duop_zstd_enc_int.h"
#include "duop_oop.h"

int ze_fse_from_dt(ZeFse *f, uint32_t nsym)
{
    uint32_t size = 1u << f->dt.log;
    uint16_t fill[64];
    if (nsym > 64) return -EINVAL;
    mem_zero(f->cnt, sizeof f->cnt);
    for (uint32_t u = 0; u < size; u++) {
        uint32_t s = f->dt.cell[u].sym;
        if (s >= nsym) return -EINVAL;
        f->cnt[s]++;
    }
    uint32_t acc = 0;
    for (uint32_t s = 0; s < nsym; s++) {
        f->first[s] = fill[s] = (uint16_t)acc;
        acc += f->cnt[s];
    }
    for (uint32_t u = 0; u < size; u++) f->cells[fill[f->dt.cell[u].sym]++] = (uint16_t)u;
    f->nsym = nsym;
    f->rle = false;
    return 0;
}

int ze_fse_predef(ZeFse *f, int which)
{
    int r = zstd_fse_predef(&f->dt, which);
    return r ? r : ze_fse_from_dt(f, which == 0 ? 36 : which == 1 ? 29 : 53);
}

void ze_fse_rle(ZeFse *f, uint32_t sym)
{
    zstd_fse_rle(&f->dt, (uint8_t)sym);
    mem_zero(f->cnt, sizeof f->cnt);
    f->cnt[sym] = 1;
    f->nsym = sym + 1;
    f->rle = true;
}

/* the accuracy log for `total` symbols up to maxsym (as libzstd chooses it) */
static uint32_t pick_log(uint32_t total, uint32_t maxsym, uint32_t max_log)
{
    int32_t src = (int32_t)zstd_hbit(total - 1) - 2, log = (int32_t)max_log;
    int32_t a = (int32_t)zstd_hbit(total - 1) + 1, b = (int32_t)zstd_hbit(maxsym ? maxsym : 1) + 2, min = a < b ? a : b;
    if (src < log) log = src;
    if (min > log) log = min;
    return log < 5 ? 5 : log > (int32_t)max_log ? max_log : (uint32_t)log;
}

/* counts -> a distribution adding up to 2^log: 0, or -1 when it cannot be made */
static int normalize(int16_t *norm, const uint32_t *count, uint32_t nsym, uint32_t total, uint32_t log)
{
    uint64_t step = (1ull << 62) / total, half = 1ull << (61 - log), frac[64];
    int32_t left = 1 << log;
    uint32_t low = total >> log;
    for (uint32_t s = 0; s < nsym; s++) {
        frac[s] = 0;
        norm[s] = 0;
        if (!count[s]) continue;
        if (count[s] <= low) {
            norm[s] = -1;                                               /* rarer than one cell */
            left--;
            continue;
        }
        uint64_t v = count[s] * step;
        norm[s] = (int16_t)(v >> (62 - log));
        frac[s] = (v & ((half << 1) - 1)) + 1;
        left -= norm[s];
    }
    while (left > 0) {                                                  /* the largest remainders get one more cell each */
        uint32_t best = 0;
        for (uint32_t s = 1; s < nsym; s++)
            if (frac[s] > frac[best] || (!frac[best] && norm[s] > norm[best])) best = s;
        if (norm[best] <= 0) return -1;
        norm[best]++;
        frac[best] = 0;
        left--;
    }
    while (left < 0) {                                                  /* too many: the largest give one back */
        uint32_t best = 0;
        for (uint32_t s = 1; s < nsym; s++)
            if (norm[s] > norm[best]) best = s;
        if (norm[best] <= 1) return -1;
        norm[best]--;
        left++;
    }
    return 0;
}

/* the table description (RFC 8878 section 4.1.1): bytes, 0 when it does not fit */
static size_t write_ncount(const int16_t *norm, uint32_t nsym, uint32_t log, uint8_t *d, size_t cap)
{
    ZeBits b;
    zb_init(&b, d, cap);
    zb_put(&b, log - 5, 4);
    int32_t remaining = (1 << log) + 1, threshold = 1 << log;
    uint32_t nbits = log + 1, s = 0;
    bool prev0 = false;
    while (remaining > 1 && s < nsym) {
        if (prev0) {                                                    /* zeros: in 2-bit repeat flags */
            uint32_t start = s;
            while (s < nsym && !norm[s]) s++;
            if (s == nsym) return 0;
            for (; s >= start + 24; start += 24) zb_put(&b, 0xFFFF, 16);
            for (; s >= start + 3; start += 3) zb_put(&b, 3, 2);
            zb_put(&b, s - start, 2);
        }
        int32_t count = norm[s++], max = 2 * threshold - 1 - remaining;
        remaining -= count < 0 ? -count : count;
        count++;
        if (count >= threshold) count += max;
        zb_put(&b, (uint32_t)count, nbits - (count < max));
        prev0 = count == 1;
        while (remaining < threshold) {
            nbits--;
            threshold >>= 1;
        }
    }
    return remaining == 1 ? zb_pad(&b) : 0;
}

size_t ze_fse_own(ZeFse *f, const uint32_t *count, uint32_t nsym, uint32_t max_log, uint8_t *d, size_t cap)
{
    int16_t norm[64];
    uint32_t top = 0, total = 0;
    for (uint32_t s = 0; s < nsym; s++) {
        total += count[s];
        if (count[s]) top = s;
    }
    uint32_t log = pick_log(total, top, max_log);
    if (total < 2 || normalize(norm, count, top + 1, total, log)) return 0;
    size_t n = write_ncount(norm, top + 1, log, d, cap), used;
    if (!n || zstd_fse_read(&f->dt, d, n, max_log, nsym - 1, &used) || used != n || ze_fse_from_dt(f, nsym)) return 0;
    return n;
}

static const uint8_t frac16[16] = {0, 1, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 15};   /* 16 * log2(1 + i / 16) */

static uint32_t log2_16(uint32_t v)
{
    uint32_t h = zstd_hbit(v), f = h >= 4 ? (v >> (h - 4)) & 15 : (v << (4 - h)) & 15;
    return (h << 4) + frac16[f];
}

uint64_t ze_fse_cost(const ZeFse *f, const uint32_t *count, uint32_t nsym)
{
    uint64_t c = 0, lg = (uint64_t)f->dt.log << 4;
    for (uint32_t s = 0; s < nsym; s++) {
        if (!count[s]) continue;
        if (s >= f->nsym || !f->cnt[s]) return UINT64_MAX;
        if (!f->rle) c += count[s] * (lg - log2_16(f->cnt[s]));
    }
    return c;
}

uint32_t ze_fse_start(const ZeFse *f, uint32_t sym) { return f->rle ? 0 : f->cells[f->first[sym]]; }

uint32_t ze_fse_enc(const ZeFse *f, uint32_t sym, uint32_t next, ZeBits *b)
{
    if (f->rle) return 0;
    uint32_t x = next + (1u << f->dt.log), c = f->cnt[sym], nb = zstd_hbit(x) - zstd_hbit(c);
    if ((x >> nb) < c) nb--;
    zb_put(b, x & ((1u << nb) - 1), nb);
    return f->cells[f->first[sym] + (x >> nb) - c];
}
