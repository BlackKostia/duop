/* src/core/ed25519.c - checking an Ed25519 signature (RFC 8032, pure Ed25519), freestanding C23 (include/duop_ed25519.h).
 *
 * Only public data goes through here - a key, a signature, a message - so nothing has to take constant time. A field element is 16 limbs of 16 bits
 * in int64_t: slow (a check takes a few milliseconds) but free of wide multiplication, which the project does not use. A point is (X : Y : Z : T) with
 * x = X/Z, y = Y/Z, xy = T/Z. Refused besides a wrong signature: S not below the group order (it could be changed by anyone), a key that is no
 * point or not written in its shortest form. */
#include "duop_ed25519.h"

typedef int64_t Fe[16];
typedef struct { Fe x, y, z, t; } Point;

static const Fe fe_d = {0x78A3, 0x1359, 0x4DCA, 0x75EB, 0xD8AB, 0x4141, 0x0A4D, 0x0070, 0xE898, 0x7779, 0x4079, 0x8CC7, 0xFE73, 0x2B6F, 0x6CEE, 0x5203};
static const Fe fe_2d = {0xF159, 0x26B2, 0x9B94, 0xEBD6, 0xB156, 0x8283, 0x149A, 0x00E0, 0xD130, 0xEEF3, 0x80F2, 0x198E, 0xFCE7, 0x56DF, 0xD9DC, 0x2406};
static const Fe fe_sqrt_m1 = {0xA0B0, 0x4A0E, 0x1B27, 0xC4EE, 0xE478, 0xAD2F, 0x1806, 0x2F43, 0xD7A7, 0x3DFB, 0x0099, 0x2B4D, 0xDF0B, 0x4FC1, 0x2480, 0x2B83};
static const Fe base_x = {0xD51A, 0x8F25, 0x2D60, 0xC956, 0xA7B2, 0x9525, 0xC760, 0x692C, 0xDC5C, 0xFDD6, 0xE231, 0xC0A4, 0x53FE, 0xCD6E, 0x36D3, 0x2169};
static const Fe base_y = {0x6658, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666};
static const uint8_t order[32] = {0xED, 0xD3, 0xF5, 0x5C, 0x1A, 0x63, 0x12, 0x58, 0xD6, 0x9C, 0xF7, 0xA2, 0xDE, 0xF9, 0xDE, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10};   /* 2^252 + 27742317777372353535851937790883648493 */

static void fe_set(Fe r, const Fe a) { for (int i = 0; i < 16; i++) r[i] = a[i]; }
static void fe_small(Fe r, int64_t v) { for (int i = 0; i < 16; i++) r[i] = i ? 0 : v; }
static void fe_add(Fe r, const Fe a, const Fe b) { for (int i = 0; i < 16; i++) r[i] = a[i] + b[i]; }
static void fe_sub(Fe r, const Fe a, const Fe b) { for (int i = 0; i < 16; i++) r[i] = a[i] - b[i]; }

/* every limb back to 16 bits (the last one's carry is worth 38: 2^256 = 38) */
static void fe_carry(Fe a)
{
    for (int i = 0; i < 16; i++) {
        int64_t c = a[i] >> 16;
        a[i] -= c * 65536;
        if (i < 15) a[i + 1] += c;
        else a[0] += 38 * c;
    }
}

static void fe_mul(Fe r, const Fe a, const Fe b)
{
    int64_t t[31] = {};
    for (int i = 0; i < 16; i++)
        for (int k = 0; k < 16; k++) t[i + k] += a[i] * b[k];
    for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
    for (int i = 0; i < 16; i++) r[i] = t[i];
    fe_carry(r);
    fe_carry(r);
}

/* the one form below p, little-endian */
static void fe_bytes(uint8_t out[32], const Fe a)
{
    Fe t;
    fe_set(t, a);
    for (int i = 0; i < 3; i++) fe_carry(t);
    for (int pass = 0; pass < 2; pass++) {                             /* t - p kept while it is not negative */
        Fe m;
        int64_t borrow = 0;
        for (int i = 0; i < 16; i++) {
            m[i] = t[i] - (i == 0 ? 0xFFED : i == 15 ? 0x7FFF : 0xFFFF) - borrow;
            borrow = m[i] < 0;
            m[i] += borrow * 65536;
        }
        if (!borrow) fe_set(t, m);
    }
    for (int i = 0; i < 16; i++) {
        out[2 * i] = (uint8_t)t[i];
        out[2 * i + 1] = (uint8_t)(t[i] >> 8);
    }
}

static bool fe_equal(const Fe a, const Fe b)
{
    uint8_t x[32], y[32];
    fe_bytes(x, a);
    fe_bytes(y, b);
    return !os_mem_cmp_fast(x, y, 32);
}

static bool fe_odd(const Fe a)
{
    uint8_t x[32];
    fe_bytes(x, a);
    return x[0] & 1;
}

/* a^e for an exponent whose bits are all 1 but two: p - 2 (the inverse) and (p - 5) / 8 (part of a square root) */
static void fe_pow(Fe r, const Fe a, int top, int zero1, int zero2)
{
    Fe c;
    fe_set(c, a);
    for (int i = top - 1; i >= 0; i--) {
        fe_mul(c, c, c);
        if (i != zero1 && i != zero2) fe_mul(c, c, a);
    }
    fe_set(r, c);
}

static void fe_inv(Fe r, const Fe a) { fe_pow(r, a, 254, 2, 4); }

/* p += q (complete: also for equal points) */
static void point_add(Point *p, const Point *q)
{
    Fe a, b, c, d, t, e, f, g, h;
    fe_sub(a, p->y, p->x);
    fe_sub(t, q->y, q->x);
    fe_mul(a, a, t);
    fe_add(b, p->x, p->y);
    fe_add(t, q->x, q->y);
    fe_mul(b, b, t);
    fe_mul(c, p->t, q->t);
    fe_mul(c, c, fe_2d);
    fe_mul(d, p->z, q->z);
    fe_add(d, d, d);
    fe_sub(e, b, a);
    fe_sub(f, d, c);
    fe_add(g, d, c);
    fe_add(h, b, a);
    fe_mul(p->x, e, f);
    fe_mul(p->y, h, g);
    fe_mul(p->z, g, f);
    fe_mul(p->t, e, h);
}

static void point_set(Point *p, const Fe x, const Fe y)
{
    fe_set(p->x, x);
    fe_set(p->y, y);
    fe_small(p->z, 1);
    fe_mul(p->t, x, y);
}

/* r = a * p + b * q for 256-bit little-endian a and b */
static void point_mul2(Point *r, const uint8_t a[32], const Point *p, const uint8_t b[32], const Point *q)
{
    fe_small(r->x, 0);
    fe_small(r->y, 1);
    fe_small(r->z, 1);
    fe_small(r->t, 0);
    for (int i = 255; i >= 0; i--) {
        Point s = *r;
        point_add(r, &s);
        if (a[i / 8] >> (i & 7) & 1) point_add(r, p);
        if (b[i / 8] >> (i & 7) & 1) point_add(r, q);
    }
}

static void point_bytes(uint8_t out[32], const Point *p)
{
    Fe zi, x, y;
    fe_inv(zi, p->z);
    fe_mul(x, p->x, zi);
    fe_mul(y, p->y, zi);
    fe_bytes(out, y);
    out[31] |= (uint8_t)(fe_odd(x) << 7);
}

/* the point with the opposite x of the one key encodes: false when key is no point */
static bool point_neg(Point *p, const uint8_t key[32])
{
    Fe y, one, num, den, x, t;
    for (int i = 0; i < 16; i++) y[i] = key[2 * i] + (int64_t)key[2 * i + 1] * 256;
    y[15] &= 0x7FFF;
    uint8_t back[32];
    fe_bytes(back, y);
    if (back[31] != (key[31] & 0x7F) || os_mem_cmp_fast(back, key, 31)) return false;      /* y not below p */
    fe_small(one, 1);
    fe_mul(num, y, y);                                                 /* x^2 = (y^2 - 1) / (d y^2 + 1) = num / den */
    fe_mul(den, num, fe_d);
    fe_sub(num, num, one);
    fe_add(den, den, one);
    fe_mul(t, den, den);                                               /* x = num den^3 (num den^7)^((p-5)/8), perhaps times sqrt(-1) */
    fe_mul(t, t, den);
    fe_mul(x, t, t);
    fe_mul(x, x, den);
    fe_mul(x, x, num);
    fe_pow(x, x, 251, 1, -1);
    fe_mul(x, x, t);
    fe_mul(x, x, num);
    fe_mul(t, x, x);
    fe_mul(t, t, den);
    if (!fe_equal(t, num)) fe_mul(x, x, fe_sqrt_m1);
    fe_mul(t, x, x);
    fe_mul(t, t, den);
    if (!fe_equal(t, num)) return false;
    fe_small(t, 0);
    bool odd = key[31] >> 7;
    if (odd && fe_equal(x, t)) return false;                           /* -0 */
    if (fe_odd(x) == odd) fe_sub(x, t, x);
    fe_carry(x);
    fe_carry(x);
    point_set(p, x, y);
    return true;
}

static bool below_order(const uint8_t s[32])
{
    for (int i = 31; i >= 0; i--)
        if (s[i] != order[i]) return s[i] < order[i];
    return false;
}

/* a 512-bit little-endian number modulo the group order, bit by bit from the top */
static void mod_order(uint8_t r[32], const uint8_t h[64])
{
    os_mem_set_fast(r, 0, 32);
    for (int i = 511; i >= 0; i--) {
        uint32_t c = h[i / 8] >> (i & 7) & 1;
        for (int k = 0; k < 32; k++) {                                 /* r = 2 r + bit: below 2^254 */
            c |= (uint32_t)r[k] << 1;
            r[k] = (uint8_t)c;
            c >>= 8;
        }
        if (below_order(r)) continue;
        int32_t borrow = 0;
        for (int k = 0; k < 32; k++) {
            int32_t v = r[k] - order[k] - borrow;
            borrow = v < 0;
            r[k] = (uint8_t)v;
        }
    }
}

bool ed25519_verify(const uint8_t sig[ED25519_SIG], const uint8_t key[ED25519_KEY], const void *msg, size_t len)
{
    Point a, b, r;
    if (!below_order(sig + 32) || !point_neg(&a, key)) return false;
    Sha512 h;
    uint8_t digest[SHA512_LEN], k[32], got[32];
    sha512_init(&h);
    sha512_update(&h, sig, 32);
    sha512_update(&h, key, ED25519_KEY);
    sha512_update(&h, msg, len);
    sha512_final(&h, digest);
    mod_order(k, digest);
    point_set(&b, base_x, base_y);
    point_mul2(&r, sig + 32, &b, k, &a);                               /* R = S B - k A */
    point_bytes(got, &r);
    return !os_mem_cmp_fast(got, sig, 32);
}
