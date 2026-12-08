/* src/fs/zstd_enc_seq.c - the sequences section of a Zstandard block (RFC 8878 section 3.1.1.3.2; freestanding C23).
 *
 * Each sequence becomes three codes (literal length, offset, match length) with extra bits. A distance that equals one of the three repeat
 * offsets is sent as that repeat code, and the repeat offsets advance exactly as the decoder's do (zstd_seq.c pick_offset). Per code kind the
 * table is the cheapest of: one symbol (RLE), the predefined distribution, or an own distribution (its description counted in). The bitstream
 * is written from the last sequence to the first, so that the decoder, reading backwards, meets the first one first. */
#include "duop_zstd_enc_int.h"

static const uint8_t ll_bits[36] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
static const uint32_t ll_base[36] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 18, 20, 22, 24, 28, 32, 40, 48, 64, 128, 256, 512, 1024, 2048,
                                     4096, 8192, 16384, 32768, 65536};
static const uint8_t ml_bits[53] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                    1, 1, 1, 1, 2, 2, 3, 3, 4, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
static const uint32_t ml_base[53] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34,
                                     35, 37, 39, 41, 43, 47, 51, 59, 67, 83, 99, 131, 259, 515, 1027, 2051, 4099, 8195, 16387, 32771, 65539};

static uint32_t ll_code(uint32_t ll)
{
    if (ll < 16) return ll;
    if (ll >= 64) return zstd_hbit(ll) + 19;
    uint32_t c = 24;
    while (ll_base[c] > ll) c--;
    return c;
}

static uint32_t ml_code(uint32_t ml)
{
    uint32_t v = ml - 3;
    if (v < 32) return v;
    if (v >= 128) return zstd_hbit(v) + 36;
    uint32_t c = 42;
    while (ml_base[c] > ml) c--;
    return c;
}

/* the offset value of distance `off` after ll literals, the repeat offsets updated as the decoder will */
static uint32_t off_value(uint32_t *rep, uint32_t off, uint32_t ll)
{
    uint32_t idx;                                                       /* the decoder's: 1, 2 the older repeat offsets, 3 the newest minus one */
    if (ll) {
        if (off == rep[0]) return 1;
        idx = off == rep[1] ? 1 : off == rep[2] ? 2 : 4;
    } else {
        idx = off == rep[1] ? 1 : off == rep[2] ? 2 : off == rep[0] - 1 ? 3 : 4;
    }
    if (idx >= 2) rep[2] = rep[1];
    rep[1] = rep[0];
    rep[0] = off;
    return idx == 4 ? off + 3 : idx + (ll ? 1 : 0);
}

/* the table of code kind k (0 literal lengths, 1 offsets, 2 match lengths): its mode, its description at dst[*pos], or -1 */
static int pick(ZstdEnc *z, int k, const uint32_t *count, uint8_t *dst, size_t *pos, size_t cap, const ZeFse **t)
{
    uint32_t nsym = k == 0 ? 36 : k == 1 ? 32 : 53, distinct = 0, last = 0;
    for (uint32_t s = 0; s < nsym; s++)
        if (count[s]) {
            distinct++;
            last = s;
        }
    if (distinct == 1) {
        if (*pos >= cap) return -1;
        dst[(*pos)++] = (uint8_t)last;
        ze_fse_rle(&z->tab[k], last);
        *t = &z->tab[k];
        return 1;
    }
    uint64_t pc = ze_fse_cost(&z->pre[k], count, nsym), oc = UINT64_MAX;
    size_t hn = ze_fse_own(&z->tab[k], count, nsym, k == 1 ? 8 : 9, dst + *pos, cap - *pos);
    if (hn) oc = ze_fse_cost(&z->tab[k], count, nsym) + (uint64_t)hn * 128;
    if (oc < pc) {
        *pos += hn;
        *t = &z->tab[k];
        return 2;
    }
    *t = &z->pre[k];
    return pc == UINT64_MAX ? -1 : 0;
}

static void extra(ZeBits *b, const ZeSeq *s, uint32_t llc, uint32_t mlc, uint32_t ofc)
{
    zb_put(b, s->ll - ll_base[llc], ll_bits[llc]);
    zb_put(b, s->ml - ml_base[mlc], ml_bits[mlc]);
    zb_put(b, s->off - (1u << ofc), ofc);
}

/* the backward bitstream of the n sequences with tables t */
static size_t bitstream(const ZstdEnc *z, uint32_t n, const ZeFse *const *t, uint8_t *dst, size_t cap)
{
    ZeBits b;
    zb_init(&b, dst, cap);
    uint32_t i = n - 1;
    uint32_t sll = ze_fse_start(t[0], z->llc[i]), sof = ze_fse_start(t[1], z->ofc[i]), sml = ze_fse_start(t[2], z->mlc[i]);
    extra(&b, &z->seq[i], z->llc[i], z->mlc[i], z->ofc[i]);
    while (i-- > 0) {                                                   /* the decoder updates literal lengths, match lengths, offsets: here backwards */
        sof = ze_fse_enc(t[1], z->ofc[i], sof, &b);
        sml = ze_fse_enc(t[2], z->mlc[i], sml, &b);
        sll = ze_fse_enc(t[0], z->llc[i], sll, &b);
        extra(&b, &z->seq[i], z->llc[i], z->mlc[i], z->ofc[i]);
    }
    zb_put(&b, sml, t[2]->dt.log);
    zb_put(&b, sof, t[1]->dt.log);
    zb_put(&b, sll, t[0]->dt.log);
    return zb_close(&b);
}

size_t ze_sequences(ZstdEnc *z, uint8_t *dst, size_t cap)
{
    uint32_t n = z->nseq;
    size_t pos;
    if (cap < 8) return 0;
    if (n < 128) {
        dst[0] = (uint8_t)n;
        pos = 1;
    } else if (n < 0x7F00) {
        dst[0] = (uint8_t)((n >> 8) + 128);
        dst[1] = (uint8_t)n;
        pos = 2;
    } else {
        dst[0] = 255;
        dst[1] = (uint8_t)(n - 0x7F00);
        dst[2] = (uint8_t)((n - 0x7F00) >> 8);
        pos = 3;
    }
    if (!n) return pos;
    uint32_t cnt[3][64] = {0};
    for (uint32_t i = 0; i < n; i++) {
        ZeSeq *s = &z->seq[i];
        s->off = off_value(z->rep, s->off, s->ll);
        z->llc[i] = (uint8_t)ll_code(s->ll);
        z->ofc[i] = (uint8_t)zstd_hbit(s->off);
        z->mlc[i] = (uint8_t)ml_code(s->ml);
        cnt[0][z->llc[i]]++;
        cnt[1][z->ofc[i]]++;
        cnt[2][z->mlc[i]]++;
    }
    size_t mpos = pos++;
    const ZeFse *t[3];
    int mode[3];
    for (int k = 0; k < 3; k++) {
        mode[k] = pick(z, k, cnt[k], dst, &pos, cap, &t[k]);
        if (mode[k] < 0) return 0;
    }
    dst[mpos] = (uint8_t)(mode[0] << 6 | mode[1] << 4 | mode[2] << 2);
    size_t m = bitstream(z, n, t, dst + pos, cap - pos);
    return m ? pos + m : 0;
}
