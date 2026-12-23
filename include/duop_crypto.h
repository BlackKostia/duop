/* include/duop_crypto.h - what reading encrypted archives needs: SHA-1, HMAC-SHA1, PBKDF2 (src/core/crypto_sha1.c) and AES (src/core/aes.c).
 * Freestanding C23. No table lookup, branch or address depends on a key, a password or the data. */
#pragma once
#include "duop_abi.h"

/* memory that held a secret: the compiler may not drop this write */
static inline void secret_wipe(void *p, size_t n)
{
    os_mem_set_fast(p, 0, n);
    __asm__ __volatile__("" : : "r"(p) : "memory");
}
bool secret_equal(const uint8_t *a, const uint8_t *b, size_t n);       /* takes the same time wherever they differ */

#define SHA1_LEN 20
#define SHA1_BLOCK 64
typedef struct Sha1 {
    uint32_t h[5], used;                                               /* used: bytes waiting in buf */
    uint64_t total;
    uint8_t buf[SHA1_BLOCK];
} Sha1;
void sha1_init(Sha1 *s);
void sha1_update(Sha1 *s, const void *data, size_t n);
void sha1_final(Sha1 *s, uint8_t out[SHA1_LEN]);                       /* wipes s */

typedef struct HmacSha1 { Sha1 inner, outer; } HmacSha1;
void hmac_sha1_init(HmacSha1 *m, const void *key, size_t n);
void hmac_sha1_update(HmacSha1 *m, const void *data, size_t n);
void hmac_sha1_final(HmacSha1 *m, uint8_t out[SHA1_LEN]);              /* wipes m */
void pbkdf2_sha1(const void *pw, size_t pw_n, const void *salt, size_t salt_n, uint32_t rounds, uint8_t *out, size_t out_n);

#define AES_BLOCK 16
typedef struct Aes {
    uint64_t rk[15][8];                                                /* round keys, bit-sliced */
    uint32_t rounds;
} Aes;
bool aes_init(Aes *a, const uint8_t *key, size_t n);                   /* n = 16, 24 or 32 bytes, else false */
void aes_encrypt4(const Aes *a, uint8_t b[4 * AES_BLOCK]);             /* four independent blocks in place */
void aes_decrypt4(const Aes *a, uint8_t b[4 * AES_BLOCK]);
void aes_cbc_decrypt(const Aes *a, uint8_t iv[AES_BLOCK], uint8_t *data, size_t blocks);   /* in place; iv becomes the one of the next call */

/* the counter mode of WinZip AES: the counter is little-endian and starts at 1; encrypting and decrypting are the same */
typedef struct AesCtr {
    Aes aes;
    uint64_t next;
    uint32_t used;                                                     /* bytes of ks spent */
    uint8_t ks[4 * AES_BLOCK];
} AesCtr;
bool aes_ctr_init(AesCtr *c, const uint8_t *key, size_t n);
void aes_ctr_xor(AesCtr *c, uint8_t *data, size_t n);                  /* any split of the data gives the same result */
