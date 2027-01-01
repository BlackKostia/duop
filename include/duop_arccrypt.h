/* include/duop_arccrypt.h - the encrypted members of a zip (src/fs/arc_crypt.c): the traditional cipher and WinZip AES (AE-1, AE-2),
 * reading only. The password is the one of duop_secret.h. */
#pragma once
#include "duop_arcvfs.h"
#include "duop_crypto.h"

typedef struct ZipLock {
    const uint8_t *data;                       /* the encrypted bytes, without salt, check bytes and MAC */
    uint64_t n;
    const uint8_t *mac;                        /* AES: the 10 bytes behind the data */
    uint16_t method;                           /* what the decrypted bytes are packed with */
    bool aes;
    bool no_crc;                               /* AE-2: the MAC stands for the CRC-32, which is not stored */
    union {
        struct { AesCtr ctr; HmacSha1 hmac; } a;
        uint32_t k[3];
    };
} ZipLock;

/* the password against the check bytes of the member: 0, -ENOKEY (none given), -EKEYREJECTED, -EOPNOTSUPP (another cipher), -EINVAL (damaged).
 * The check is weak (one byte, AES two): what follows - CRC-32 or MAC - decides. */
intptr_t zip_lock_open(const ArcSource *s, const ArcItem *it, ZipLock *l);
/* The decrypted bytes into sink. AES: the MAC of all the data first (-EBADMSG), so nothing unverified ever leaves. x (may be NULL): asked for a cancel */
intptr_t zip_lock_read(ZipLock *l, const CodecSink *sink, ArcXfer *x);
void zip_lock_close(ZipLock *l);               /* wipes the keys */

#define ZIP_PLAIN_MEM (64u << 20)
extern int g_zip_scratch;                      /* in a child that can open no file: the nameless one it uses (-1: none) */
/* the decrypted, still packed bytes in one piece: memory up to ZIP_PLAIN_MEM, an unlinked temporary file above */
typedef struct ZipPlain { uint8_t *p; uint64_t n; int fd; } ZipPlain;
intptr_t zip_plain_read(ZipLock *l, ArcXfer *x, ZipPlain *out);        /* 0 or an error with nothing left behind */
/* the same for other formats: room for n bytes; the sink that fills it; then sealed for reading (r: how the writing went, returned) */
intptr_t zip_plain_open(ZipPlain *z, uint64_t n);
intptr_t zip_plain_write(void *z, const uint8_t *buf, size_t n);
intptr_t zip_plain_done(ZipPlain *z, uint64_t n, intptr_t r);
void zip_plain_free(ZipPlain *z);                                       /* wipes the memory */
/* the password against the first encrypted member among sel (n item numbers): 0 also when none is encrypted */
intptr_t arc_check_password(const ArcSource *s, const ArcIndex *x, const uint32_t *sel, uint32_t n);
