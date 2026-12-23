/* src/core/crypto_sha1.c - SHA-1 (FIPS 180-4), HMAC-SHA1 (RFC 2104) and PBKDF2 (RFC 8018), freestanding C23 (include/duop_crypto.h).
 * Only for formats that prescribe them (WinZip AES); HMAC and PBKDF2 do not rest on the collision resistance SHA-1 has lost. */
#include "duop_crypto.h"

static uint32_t rol(uint32_t x, int n) { return x << n | x >> (32 - n); }

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void compress(uint32_t h[5], const uint8_t *p)
{
    uint32_t w[16], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k, x;
        if (i < 16) x = w[i] = be32(p + 4 * i);
        else x = w[i & 15] = rol(w[(i + 13) & 15] ^ w[(i + 8) & 15] ^ w[(i + 2) & 15] ^ w[i & 15], 1);
        if (i < 20) f = d ^ (b & (c ^ d)), k = 0x5A827999;
        else if (i < 40) f = b ^ c ^ d, k = 0x6ED9EBA1;
        else if (i < 60) f = (b & c) | (d & (b | c)), k = 0x8F1BBCDC;
        else f = b ^ c ^ d, k = 0xCA62C1D6;
        x += rol(a, 5) + f + e + k;
        e = d;
        d = c;
        c = rol(b, 30);
        b = a;
        a = x;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    secret_wipe(w, sizeof w);
}

bool secret_equal(const uint8_t *a, const uint8_t *b, size_t n)
{
    uint32_t diff = 0;
    for (size_t i = 0; i < n; i++) {
        diff |= (uint32_t)(a[i] ^ b[i]);
        __asm__ __volatile__("" : "+r"(diff));                         /* no early way out */
    }
    return diff == 0;
}

void sha1_init(Sha1 *s) { *s = (Sha1){.h = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0}}; }

void sha1_update(Sha1 *s, const void *data, size_t n)
{
    const uint8_t *p = data;
    s->total += n;
    while (n) {
        if (!s->used && n >= SHA1_BLOCK) {
            compress(s->h, p);
            p += SHA1_BLOCK;
            n -= SHA1_BLOCK;
            continue;
        }
        size_t k = SHA1_BLOCK - s->used < n ? SHA1_BLOCK - s->used : n;
        os_mem_copy_fast(s->buf + s->used, p, k);
        s->used += (uint32_t)k;
        p += k;
        n -= k;
        if (s->used < SHA1_BLOCK) return;
        compress(s->h, s->buf);
        s->used = 0;
    }
}

void sha1_final(Sha1 *s, uint8_t out[SHA1_LEN])
{
    uint64_t bits = s->total * 8;
    s->buf[s->used++] = 0x80;
    if (s->used > SHA1_BLOCK - 8) {
        os_mem_set_fast(s->buf + s->used, 0, SHA1_BLOCK - s->used);
        compress(s->h, s->buf);
        s->used = 0;
    }
    os_mem_set_fast(s->buf + s->used, 0, SHA1_BLOCK - 8 - s->used);
    put_be32(s->buf + 56, (uint32_t)(bits >> 32));
    put_be32(s->buf + 60, (uint32_t)bits);
    compress(s->h, s->buf);
    for (int i = 0; i < 5; i++) put_be32(out + 4 * i, s->h[i]);
    secret_wipe(s, sizeof *s);
}

void hmac_sha1_init(HmacSha1 *m, const void *key, size_t n)
{
    uint8_t k[SHA1_BLOCK] = {};
    sha1_init(&m->inner);
    if (n > SHA1_BLOCK) {
        sha1_update(&m->inner, key, n);
        sha1_final(&m->inner, k);
        sha1_init(&m->inner);
    } else if (n) {
        os_mem_copy_fast(k, key, n);
    }
    sha1_init(&m->outer);
    for (int i = 0; i < SHA1_BLOCK; i++) k[i] ^= 0x36;
    sha1_update(&m->inner, k, sizeof k);
    for (int i = 0; i < SHA1_BLOCK; i++) k[i] ^= 0x36 ^ 0x5C;
    sha1_update(&m->outer, k, sizeof k);
    secret_wipe(k, sizeof k);
}

void hmac_sha1_update(HmacSha1 *m, const void *data, size_t n) { sha1_update(&m->inner, data, n); }

void hmac_sha1_final(HmacSha1 *m, uint8_t out[SHA1_LEN])
{
    sha1_final(&m->inner, out);
    sha1_update(&m->outer, out, SHA1_LEN);
    sha1_final(&m->outer, out);
}

void pbkdf2_sha1(const void *pw, size_t pw_n, const void *salt, size_t salt_n, uint32_t rounds, uint8_t *out, size_t out_n)
{
    HmacSha1 keyed, m;
    uint8_t u[SHA1_LEN], t[SHA1_LEN], num[4];
    hmac_sha1_init(&keyed, pw, pw_n);
    for (uint32_t block = 1; out_n; block++) {
        put_be32(num, block);
        m = keyed;
        hmac_sha1_update(&m, salt, salt_n);
        hmac_sha1_update(&m, num, sizeof num);
        hmac_sha1_final(&m, u);
        os_mem_copy_fast(t, u, sizeof t);
        for (uint32_t i = 1; i < rounds; i++) {
            m = keyed;
            hmac_sha1_update(&m, u, sizeof u);
            hmac_sha1_final(&m, u);
            for (int k = 0; k < SHA1_LEN; k++) t[k] ^= u[k];
        }
        size_t n = out_n < SHA1_LEN ? out_n : SHA1_LEN;
        os_mem_copy_fast(out, t, n);
        out += n;
        out_n -= n;
    }
    secret_wipe(&keyed, sizeof keyed);
    secret_wipe(u, sizeof u);
    secret_wipe(t, sizeof t);
}
