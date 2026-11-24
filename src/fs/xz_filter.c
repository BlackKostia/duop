/* src/fs/xz_filter.c - the filters in front of LZMA2 in an .xz block: Delta and the branch converters (BCJ) for x86, PowerPC, IA-64, ARM,
 * ARM-Thumb, SPARC and ARM64 (freestanding C23). RISC-V (xz 5.6) is left to a later version: it is refused, never guessed.
 *
 * The block header lists the filters in the order the encoder applied them; the decoder runs them backwards, so the LZMA2 output goes to the last
 * one first. Every filter is a stage with a 64 KiB working buffer: bytes come in, the converter rewrites what it has fully seen (a branch needs
 * its operand, so up to 15 bytes of a buffer wait for the next call) and the converted bytes go on to the next stage and finally to the check
 * and the sink (xz_out_deliver). At the end of the block the bytes that still wait pass on unconverted, as liblzma does. The converters are the
 * decoding halves of liblzma's simple filters, byte for byte; `pos` is the stream offset of the buffer's first byte (start offset + bytes done). */
#include "duop_oop.h"
#include "duop_xz_int.h"

enum { FBUF = 65536, MAX_STAGES = 3 };
enum { F_DELTA = 3, F_X86 = 4, F_PPC = 5, F_IA64 = 6, F_ARM = 7, F_ARMT = 8, F_SPARC = 9, F_ARM64 = 10, F_RISCV = 11 };

typedef struct Stage {
    uint32_t id, pos, dist, dpos;
    uint32_t prev_mask, prev_pos;               /* x86 */
    uint8_t hist[256];                          /* delta */
    uint8_t *buf;
    size_t have;
} Stage;

struct XzFilters {
    size_t n;
    Stage st[MAX_STAGES];                       /* in header order */
};

XzFilters *xzf_new(void)
{
    XzFilters *f = mem_alloc(sizeof *f);
    if (f) mem_zero(f, sizeof *f);
    return f;
}

void xzf_free(XzFilters *f)
{
    if (!f) return;
    for (size_t i = 0; i < f->n; i++) mem_free(f->st[i].buf);
    mem_free(f);
}

/* the alignment of the start offset (and of the instructions) of a BCJ filter */
static uint32_t align_of(uint32_t id)
{
    switch (id) {
    case F_PPC: case F_ARM: case F_SPARC: case F_ARM64: return 4;
    case F_ARMT: return 2;
    case F_IA64: return 16;
    default: return 1;
    }
}

int xzf_add(XzFilters *f, uint32_t id, const uint8_t *props, size_t n)
{
    if (id == F_RISCV) return -EOPNOTSUPP;
    if (id != F_DELTA && (id < F_X86 || id > F_ARM64)) return -EINVAL;
    if (f->n == MAX_STAGES) return -EINVAL;                       /* at most three filters before LZMA2 */
    Stage *s = &f->st[f->n];
    mem_zero(s, sizeof *s);
    s->id = id;
    if (id == F_DELTA) {
        if (n != 1) return -EINVAL;
        s->dist = (uint32_t)props[0] + 1;
    } else {
        if (n != 0 && n != 4) return -EINVAL;
        if (n == 4) {
            s->pos = load_le32(props);
            if (s->pos % align_of(id)) return -EINVAL;
        }
        s->prev_pos = (uint32_t)-5;                               /* x86 */
    }
    s->buf = mem_alloc(FBUF);
    if (!s->buf) return -ENOMEM;
    f->n++;
    return 0;
}

/* ---- the converters: decode direction, `size` bytes at b, the number of bytes finished ---- */

static inline bool ms_byte(uint8_t b) { return b == 0 || b == 0xFF; }
static inline uint32_t load_be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static size_t conv_x86(Stage *s, uint8_t *b, size_t size)
{
    static const bool allowed[8] = {true, true, true, false, true, false, false, false};
    static const uint32_t bit_number[8] = {0, 1, 2, 2, 3, 3, 3, 3};
    uint32_t prev_mask = s->prev_mask, prev_pos = s->prev_pos, now = s->pos;
    if (size < 5) return 0;
    if (now - prev_pos > 5) prev_pos = now - 5;
    size_t limit = size - 5, p = 0;
    while (p <= limit) {
        if (b[p] != 0xE8 && b[p] != 0xE9) {
            p++;
            continue;
        }
        uint32_t offset = now + (uint32_t)p - prev_pos;
        prev_pos = now + (uint32_t)p;
        if (offset > 5) {
            prev_mask = 0;
        } else {
            for (uint32_t i = 0; i < offset; i++) {
                prev_mask &= 0x77;
                prev_mask <<= 1;
            }
        }
        uint8_t top = b[p + 4];
        if (ms_byte(top) && allowed[(prev_mask >> 1) & 7] && (prev_mask >> 1) < 0x10) {
            uint32_t src = (uint32_t)top << 24 | (uint32_t)b[p + 3] << 16 | (uint32_t)b[p + 2] << 8 | b[p + 1], dest;
            for (;;) {
                dest = src - (now + (uint32_t)p + 5);
                if (prev_mask == 0) break;
                uint32_t i = bit_number[(prev_mask >> 1) & 7];
                if (!ms_byte((uint8_t)(dest >> (24 - i * 8)))) break;
                src = dest ^ ((1u << (32 - i * 8)) - 1);
            }
            b[p + 4] = (uint8_t)~(((dest >> 24) & 1) - 1);
            b[p + 3] = (uint8_t)(dest >> 16);
            b[p + 2] = (uint8_t)(dest >> 8);
            b[p + 1] = (uint8_t)dest;
            p += 5;
            prev_mask = 0;
        } else {
            p++;
            prev_mask |= 1;
            if (ms_byte(top)) prev_mask |= 0x10;
        }
    }
    s->prev_mask = prev_mask;
    s->prev_pos = prev_pos;
    return p;
}

static size_t conv_arm(Stage *s, uint8_t *b, size_t size)
{
    size_t i;
    for (i = 0; i + 4 <= size; i += 4) {
        if (b[i + 3] != 0xEB) continue;
        uint32_t src = (uint32_t)b[i + 2] << 16 | (uint32_t)b[i + 1] << 8 | b[i];
        uint32_t dest = ((src << 2) - (s->pos + (uint32_t)i + 8)) >> 2;
        b[i + 2] = (uint8_t)(dest >> 16);
        b[i + 1] = (uint8_t)(dest >> 8);
        b[i] = (uint8_t)dest;
    }
    return i;
}

static size_t conv_armt(Stage *s, uint8_t *b, size_t size)
{
    size_t i;
    for (i = 0; i + 4 <= size; i += 2) {
        if ((b[i + 1] & 0xF8) != 0xF0 || (b[i + 3] & 0xF8) != 0xF8) continue;
        uint32_t src = ((uint32_t)b[i + 1] & 7) << 19 | (uint32_t)b[i] << 11 | ((uint32_t)b[i + 3] & 7) << 8 | b[i + 2];
        uint32_t dest = ((src << 1) - (s->pos + (uint32_t)i + 4)) >> 1;
        b[i + 1] = (uint8_t)(0xF0 | ((dest >> 19) & 7));
        b[i] = (uint8_t)(dest >> 11);
        b[i + 3] = (uint8_t)(0xF8 | ((dest >> 8) & 7));
        b[i + 2] = (uint8_t)dest;
        i += 2;
    }
    return i;
}

static size_t conv_ppc(Stage *s, uint8_t *b, size_t size)
{
    size_t i;
    for (i = 0; i + 4 <= size; i += 4) {
        if ((b[i] >> 2) != 0x12 || (b[i + 3] & 3) != 1) continue;
        uint32_t src = ((uint32_t)b[i] & 3) << 24 | (uint32_t)b[i + 1] << 16 | (uint32_t)b[i + 2] << 8 | ((uint32_t)b[i + 3] & ~3u);
        uint32_t dest = src - (s->pos + (uint32_t)i);
        b[i] = (uint8_t)(0x48 | ((dest >> 24) & 3));
        b[i + 1] = (uint8_t)(dest >> 16);
        b[i + 2] = (uint8_t)(dest >> 8);
        b[i + 3] = (uint8_t)((b[i + 3] & 3) | (dest & 0xFF));
    }
    return i;
}

static size_t conv_sparc(Stage *s, uint8_t *b, size_t size)
{
    size_t i;
    for (i = 0; i + 4 <= size; i += 4) {
        if (!((b[i] == 0x40 && (b[i + 1] & 0xC0) == 0x00) || (b[i] == 0x7F && (b[i + 1] & 0xC0) == 0xC0))) continue;
        uint32_t src = load_be32(b + i);
        uint32_t dest = ((src << 2) - (s->pos + (uint32_t)i)) >> 2;
        dest = (((0u - ((dest >> 22) & 1)) << 22) & 0x3FFFFFFF) | (dest & 0x3FFFFF) | 0x40000000;
        b[i] = (uint8_t)(dest >> 24);
        b[i + 1] = (uint8_t)(dest >> 16);
        b[i + 2] = (uint8_t)(dest >> 8);
        b[i + 3] = (uint8_t)dest;
    }
    return i;
}

static size_t conv_ia64(Stage *s, uint8_t *b, size_t size)
{
    static const uint8_t branch[32] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 4, 6, 6, 0, 0, 7, 7, 4, 4, 0, 0, 4, 4, 0, 0};
    size_t i;
    for (i = 0; i + 16 <= size; i += 16) {
        uint32_t mask = branch[b[i] & 0x1F], bit_pos = 5;
        for (uint32_t slot = 0; slot < 3; slot++, bit_pos += 41) {
            if (!((mask >> slot) & 1)) continue;
            size_t byte_pos = bit_pos >> 3;
            uint32_t bit_res = bit_pos & 7;
            uint64_t instr = 0;
            for (size_t j = 0; j < 6; j++) instr |= (uint64_t)b[i + j + byte_pos] << (8 * j);
            uint64_t norm = instr >> bit_res;
            if (((norm >> 37) & 0xF) != 0x5 || ((norm >> 9) & 7) != 0) continue;
            uint32_t src = (uint32_t)((norm >> 13) & 0xFFFFF) | (uint32_t)((norm >> 36) & 1) << 20;
            uint32_t dest = ((src << 4) - (s->pos + (uint32_t)i)) >> 4;
            norm &= ~((uint64_t)0x8FFFFF << 13);
            norm |= (uint64_t)(dest & 0xFFFFF) << 13;
            norm |= (uint64_t)(dest & 0x100000) << (36 - 20);
            instr &= (1u << bit_res) - 1;
            instr |= norm << bit_res;
            for (size_t j = 0; j < 6; j++) b[i + j + byte_pos] = (uint8_t)(instr >> (8 * j));
        }
    }
    return i;
}

static size_t conv_arm64(Stage *s, uint8_t *b, size_t size)
{
    size_t i;
    for (i = 0; i + 4 <= size; i += 4) {
        uint32_t pc = s->pos + (uint32_t)i, instr = load_le32(b + i);
        if ((instr >> 26) == 0x25) {                                   /* BL: the whole 26-bit immediate */
            uint32_t out = 0x94000000u | ((instr - (pc >> 2)) & 0x03FFFFFF);
            for (int k = 0; k < 4; k++) b[i + (size_t)k] = (uint8_t)(out >> (8 * k));
        } else if ((instr & 0x9F000000) == 0x90000000) {               /* ADRP: only +/- 512 MiB */
            uint32_t src = ((instr >> 29) & 3) | ((instr >> 3) & 0x001FFFFC);
            if ((src + 0x00020000) & 0x001C0000) continue;
            uint32_t dest = src - (pc >> 12);
            uint32_t out = (instr & 0x9000001F) | ((dest & 3) << 29) | ((dest & 0x0003FFFC) << 3) | ((0u - (dest & 0x00020000)) & 0x00E00000);
            for (int k = 0; k < 4; k++) b[i + (size_t)k] = (uint8_t)(out >> (8 * k));
        }
    }
    return i;
}

static size_t conv_delta(Stage *s, uint8_t *b, size_t size)
{
    for (size_t i = 0; i < size; i++) {
        b[i] = (uint8_t)(b[i] + s->hist[(s->dist + s->dpos) & 0xFF]);
        s->hist[s->dpos-- & 0xFF] = b[i];
    }
    return size;
}

static size_t convert(Stage *s, uint8_t *b, size_t size)
{
    switch (s->id) {
    case F_DELTA: return conv_delta(s, b, size);
    case F_X86: return conv_x86(s, b, size);
    case F_PPC: return conv_ppc(s, b, size);
    case F_IA64: return conv_ia64(s, b, size);
    case F_ARM: return conv_arm(s, b, size);
    case F_ARMT: return conv_armt(s, b, size);
    case F_SPARC: return conv_sparc(s, b, size);
    default: return conv_arm64(s, b, size);
    }
}

/* ---- the pipeline: d counts the stages already passed (the depth is at most MAX_STAGES) ---- */

static int stage_push(XzOut *o, XzFilters *f, size_t d, const uint8_t *p, size_t n)
{
    if (d == f->n) return xz_out_deliver(o, p, n);
    Stage *s = &f->st[f->n - 1 - d];
    while (n) {
        size_t take = FBUF - s->have < n ? FBUF - s->have : n;
        __builtin_memcpy(s->buf + s->have, p, take);
        s->have += take;
        p += take;
        n -= take;
        size_t k = convert(s, s->buf, s->have);
        if (!k) continue;
        s->pos += (uint32_t)k;
        int r = stage_push(o, f, d + 1, s->buf, k);
        if (r) return r;
        __builtin_memmove(s->buf, s->buf + k, s->have - k);
        s->have -= k;
    }
    return 0;
}

int xzf_push(XzOut *o, const uint8_t *p, size_t n) { return stage_push(o, o->flt, 0, p, n); }

int xzf_finish(XzOut *o)
{
    XzFilters *f = o->flt;
    for (size_t d = 0; d < f->n; d++) {                           /* what still waits in a stage goes on unconverted */
        Stage *s = &f->st[f->n - 1 - d];
        size_t h = s->have;
        s->have = 0;
        if (h) {
            int r = stage_push(o, f, d + 1, s->buf, h);
            if (r) return r;
        }
    }
    return 0;
}
