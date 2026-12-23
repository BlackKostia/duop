/* src/core/aes.c - AES-128 / 192 / 256 (FIPS 197), freestanding C23 (include/duop_crypto.h).
 *
 * Bit-sliced: q[i] holds bit i of the 64 bytes of four blocks, and every step is made of AND, XOR and shifts, so neither the cache nor the time
 * tells anything about the key. The S-box is the circuit of Boyar and Peralta (2011); the way back uses it between two affine maps. */
#include "duop_crypto.h"

static uint32_t le32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void sbox(uint64_t q[8])
{
    uint64_t x0 = q[7], x1 = q[6], x2 = q[5], x3 = q[4], x4 = q[3], x5 = q[2], x6 = q[1], x7 = q[0];
    uint64_t y14 = x3 ^ x5, y13 = x0 ^ x6, y9 = x0 ^ x3, y8 = x0 ^ x5, t0 = x1 ^ x2, y1 = t0 ^ x7, y4 = y1 ^ x3, y12 = y13 ^ y14;
    uint64_t y2 = y1 ^ x0, y5 = y1 ^ x6, y3 = y5 ^ y8, t1 = x4 ^ y12, y15 = t1 ^ x5, y20 = t1 ^ x1, y6 = y15 ^ x7, y10 = y15 ^ t0;
    uint64_t y11 = y20 ^ y9, y7 = x7 ^ y11, y17 = y10 ^ y11, y19 = y10 ^ y8, y16 = t0 ^ y11, y21 = y13 ^ y16, y18 = x0 ^ y16;

    uint64_t t2 = y12 & y15, t4 = (y3 & y6) ^ t2, t6 = (y4 & x7) ^ t2, t7 = y13 & y16, t9 = (y5 & y1) ^ t7, t11 = (y2 & y7) ^ t7;
    uint64_t t12 = y9 & y11, t14 = (y14 & y17) ^ t12, t16 = (y8 & y10) ^ t12;
    uint64_t t21 = t4 ^ t14 ^ y20, t22 = t6 ^ t16 ^ y19, t23 = t9 ^ t14 ^ y21, t24 = t11 ^ t16 ^ y18;

    uint64_t t25 = t21 ^ t22, t26 = t21 & t23, t27 = t24 ^ t26, t29 = (t25 & t27) ^ t22, t30 = t23 ^ t24, t31 = t22 ^ t26;
    uint64_t t33 = (t31 & t30) ^ t24, t34 = t23 ^ t33, t35 = t27 ^ t33, t36 = t24 & t35, t37 = t36 ^ t34, t38 = t27 ^ t36;
    uint64_t t40 = t25 ^ (t29 & t38), t41 = t40 ^ t37, t42 = t29 ^ t33, t43 = t29 ^ t40, t44 = t33 ^ t37, t45 = t42 ^ t41;

    uint64_t z0 = t44 & y15, z1 = t37 & y6, z2 = t33 & x7, z3 = t43 & y16, z4 = t40 & y1, z5 = t29 & y7, z6 = t42 & y11, z7 = t45 & y17;
    uint64_t z8 = t41 & y10, z9 = t44 & y12, z10 = t37 & y3, z11 = t33 & y4, z12 = t43 & y13, z13 = t40 & y5, z14 = t29 & y2;
    uint64_t z15 = t42 & y9, z16 = t45 & y14, z17 = t41 & y8;

    uint64_t t46 = z15 ^ z16, t47 = z10 ^ z11, t48 = z5 ^ z13, t49 = z9 ^ z10, t50 = z2 ^ z12, t51 = z2 ^ z5, t52 = z7 ^ z8, t53 = z0 ^ z3;
    uint64_t t54 = z6 ^ z7, t55 = z16 ^ z17, t56 = z12 ^ t48, t57 = t50 ^ t53, t58 = z4 ^ t46, t59 = z3 ^ t54, t60 = t46 ^ t57;
    uint64_t t61 = z14 ^ t57, t62 = t52 ^ t58, t63 = t49 ^ t58, t64 = z4 ^ t59, t65 = t61 ^ t62, t66 = z1 ^ t63, t67 = t64 ^ t65;
    uint64_t s3 = t53 ^ t66;
    q[7] = t59 ^ t63;
    q[6] = t64 ^ ~s3;
    q[5] = t55 ^ ~t67;
    q[4] = s3;
    q[3] = t51 ^ t66;
    q[2] = t47 ^ t65;
    q[1] = t56 ^ ~t62;
    q[0] = t48 ^ ~t60;
}

/* the inverse of the affine map of the S-box; on both sides of it the S-box is its own inverse */
static void unmap(uint64_t q[8])
{
    uint64_t a = ~q[0], b = ~q[1], c = q[2], d = q[3], e = q[4], f = ~q[5], g = ~q[6], h = q[7];
    q[7] = b ^ e ^ g;
    q[6] = a ^ d ^ f;
    q[5] = h ^ c ^ e;
    q[4] = g ^ b ^ d;
    q[3] = f ^ a ^ c;
    q[2] = e ^ h ^ b;
    q[1] = d ^ g ^ a;
    q[0] = c ^ f ^ h;
}

static void swap_bits(uint64_t *x, uint64_t *y, uint64_t low, int s)
{
    uint64_t a = *x, b = *y;
    *x = (a & low) | (b & low) << s;
    *y = (a & ~low) >> s | (b & ~low);
}

/* bytes <-> bit planes; its own inverse */
static void transpose(uint64_t q[8])
{
    for (int i = 0; i < 8; i += 2) swap_bits(&q[i], &q[i + 1], 0x5555555555555555, 1);
    for (int i = 0; i < 8; i += i & 1 ? 3 : 1) swap_bits(&q[i], &q[i + 2], 0x3333333333333333, 2);
    for (int i = 0; i < 4; i++) swap_bits(&q[i], &q[i + 4], 0x0F0F0F0F0F0F0F0F, 4);
}

static uint64_t spread(uint32_t w)
{
    uint64_t x = w;
    x = (x | x << 16) & 0x0000FFFF0000FFFF;
    return (x | x << 8) & 0x00FF00FF00FF00FF;
}

static uint32_t gather(uint64_t x)
{
    x &= 0x00FF00FF00FF00FF;
    x = (x | x >> 8) & 0x0000FFFF0000FFFF;
    return (uint32_t)(x | x >> 16);
}

static void load4(uint64_t q[8], const uint8_t *b)
{
    for (int i = 0; i < 4; i++, b += AES_BLOCK) {
        q[i] = spread(le32(b)) | spread(le32(b + 8)) << 8;
        q[i + 4] = spread(le32(b + 4)) | spread(le32(b + 12)) << 8;
    }
    transpose(q);
}

static void store4(uint64_t q[8], uint8_t *b)
{
    transpose(q);
    for (int i = 0; i < 4; i++, b += AES_BLOCK) {
        put_le32(b, gather(q[i]));
        put_le32(b + 4, gather(q[i + 4]));
        put_le32(b + 8, gather(q[i] >> 8));
        put_le32(b + 12, gather(q[i + 4] >> 8));
    }
}

static uint32_t sub_word(uint32_t w)
{
    uint64_t q[8] = {w};
    transpose(q);
    sbox(q);
    transpose(q);
    w = (uint32_t)q[0];
    secret_wipe(q, sizeof q);
    return w;
}

bool aes_init(Aes *a, const uint8_t *key, size_t n)
{
    if (n != 16 && n != 24 && n != 32) return false;
    uint32_t w[60], nk = (uint32_t)n / 4, rcon = 1;
    a->rounds = nk + 6;
    for (uint32_t i = 0; i < 4 * (a->rounds + 1); i++) {
        if (i < nk) {
            w[i] = le32(key + 4 * i);
            continue;
        }
        uint32_t t = w[i - 1];
        if (i % nk == 0) {
            t = sub_word(t << 24 | t >> 8) ^ rcon;
            rcon = rcon << 1 ^ (rcon >> 7) * 0x11B;                    /* a public constant */
        } else if (nk == 8 && i % nk == 4) {
            t = sub_word(t);
        }
        w[i] = w[i - nk] ^ t;
    }
    for (uint32_t r = 0; r <= a->rounds; r++) {                        /* the same key for all four blocks */
        uint64_t *q = a->rk[r], lo = spread(w[4 * r]) | spread(w[4 * r + 2]) << 8, hi = spread(w[4 * r + 1]) | spread(w[4 * r + 3]) << 8;
        for (int i = 0; i < 4; i++) {
            q[i] = lo;
            q[i + 4] = hi;
        }
        transpose(q);
    }
    secret_wipe(w, sizeof w);
    return true;
}

static void add_key(uint64_t q[8], const uint64_t k[8])
{
    for (int i = 0; i < 8; i++) q[i] ^= k[i];
}

static void shift_rows(uint64_t q[8])
{
    for (int i = 0; i < 8; i++) {
        uint64_t x = q[i];
        q[i] = (x & 0x000000000000FFFF) | (x & 0x00000000FFF00000) >> 4 | (x & 0x00000000000F0000) << 12 | (x & 0x0000FF0000000000) >> 8 |
               (x & 0x000000FF00000000) << 8 | (x & 0xF000000000000000) >> 12 | (x & 0x0FFF000000000000) << 4;
    }
}

static void unshift_rows(uint64_t q[8])
{
    for (int i = 0; i < 8; i++) {
        uint64_t x = q[i];
        q[i] = (x & 0x000000000000FFFF) | (x & 0x000000000FFF0000) << 4 | (x & 0x00000000F0000000) >> 12 | (x & 0x000000FF00000000) << 8 |
               (x & 0x0000FF0000000000) >> 8 | (x & 0x000F000000000000) << 12 | (x & 0xFFF0000000000000) >> 4;
    }
}

static uint64_t rot(uint64_t x, int n) { return x >> n | x << (64 - n); }

/* every byte times x in GF(2^8) */
static void times_x(uint64_t t[8])
{
    uint64_t top = t[7];
    for (int i = 7; i; i--) t[i] = t[i - 1];
    t[0] = top;
    t[1] ^= top;
    t[3] ^= top;
    t[4] ^= top;
}

static void mix_columns(uint64_t q[8])
{
    uint64_t t[8];
    for (int i = 0; i < 8; i++) t[i] = q[i] ^ rot(q[i], 16);
    for (int i = 0; i < 8; i++) q[i] = rot(q[i], 16) ^ rot(t[i], 32);
    times_x(t);
    add_key(q, t);
}

/* the inverse matrix is the forward one times (5 0 4 0) */
static void unmix_columns(uint64_t q[8])
{
    uint64_t t[8];
    for (int i = 0; i < 8; i++) t[i] = q[i] ^ rot(q[i], 32);
    times_x(t);
    times_x(t);
    add_key(q, t);
    mix_columns(q);
}

void aes_encrypt4(const Aes *a, uint8_t b[4 * AES_BLOCK])
{
    uint64_t q[8];
    load4(q, b);
    add_key(q, a->rk[0]);
    for (uint32_t r = 1; r <= a->rounds; r++) {
        sbox(q);
        shift_rows(q);
        if (r < a->rounds) mix_columns(q);
        add_key(q, a->rk[r]);
    }
    store4(q, b);
}

void aes_decrypt4(const Aes *a, uint8_t b[4 * AES_BLOCK])
{
    uint64_t q[8];
    load4(q, b);
    for (uint32_t r = a->rounds; r; r--) {
        add_key(q, a->rk[r]);
        if (r < a->rounds) unmix_columns(q);
        unshift_rows(q);
        unmap(q);
        sbox(q);
        unmap(q);
    }
    add_key(q, a->rk[0]);
    store4(q, b);
}

void aes_cbc_decrypt(const Aes *a, uint8_t iv[AES_BLOCK], uint8_t *data, size_t blocks)
{
    uint8_t in[4 * AES_BLOCK], out[4 * AES_BLOCK] = {};
    while (blocks) {
        size_t k = blocks < 4 ? blocks : 4, n = k * AES_BLOCK;
        os_mem_copy_fast(in, data, n);
        os_mem_copy_fast(out, data, n);
        aes_decrypt4(a, out);
        for (size_t i = 0; i < n; i++) data[i] = out[i] ^ (i < AES_BLOCK ? iv[i] : in[i - AES_BLOCK]);
        os_mem_copy_fast(iv, in + n - AES_BLOCK, AES_BLOCK);
        data += n;
        blocks -= k;
    }
    secret_wipe(out, sizeof out);
}

bool aes_ctr_init(AesCtr *c, const uint8_t *key, size_t n)
{
    c->next = 1;
    c->used = sizeof c->ks;
    return aes_init(&c->aes, key, n);
}

void aes_ctr_xor(AesCtr *c, uint8_t *data, size_t n)
{
    for (size_t i = 0; i < n;) {
        if (c->used == sizeof c->ks) {
            os_mem_set_fast(c->ks, 0, sizeof c->ks);
            for (int k = 0; k < 4; k++, c->next++) {
                put_le32(c->ks + AES_BLOCK * k, (uint32_t)c->next);
                put_le32(c->ks + AES_BLOCK * k + 4, (uint32_t)(c->next >> 32));
            }
            aes_encrypt4(&c->aes, c->ks);
            c->used = 0;
        }
        for (; i < n && c->used < sizeof c->ks; i++) data[i] ^= c->ks[c->used++];
    }
}
