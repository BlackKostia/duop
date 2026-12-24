/* include/duop_ed25519.h - SHA-512 (src/core/hash_sha512.c) and the check of Ed25519 signatures (src/core/ed25519.c): the package registry is signed.
 * Public data only: neither takes constant time, and Duop never signs. */
#pragma once
#include "duop_abi.h"

#define SHA512_LEN 64
#define SHA512_BLOCK 128
typedef struct Sha512 {
    uint64_t h[8], total;
    uint32_t used, pad;                                                /* used: bytes waiting in buf */
    uint8_t buf[SHA512_BLOCK];
} Sha512;
void sha512_init(Sha512 *s);
void sha512_update(Sha512 *s, const void *data, size_t n);
void sha512_final(Sha512 *s, uint8_t out[SHA512_LEN]);

#define ED25519_SIG 64
#define ED25519_KEY 32
/* sig is the signature of msg[0, len) by the holder of the key (RFC 8032, without context or prehash) */
DUOP_NODISCARD bool ed25519_verify(const uint8_t sig[ED25519_SIG], const uint8_t key[ED25519_KEY], const void *msg, size_t len);
