/* src/fs/arc_7z_key.c - the encryption of .7z archives (freestanding C23): AES-256 in CBC mode (coder 06F10701) below the codec of a folder.
 *
 * The key is SHA-256 over 2^cycles repetitions of salt, password (UTF-16LE) and a counter; the coder's properties hold cycles, salt and IV.
 * cycles is read from the archive, so the work is bounded: 2^24 repetitions as in 7-Zip, and outside a worker, where nobody could cancel it,
 * secret_work_max() bytes in all. The format has no check of the password and no MAC: whether it fits shows in the CRC-32 of what comes out
 * (sz_unlock reads just enough of the first encrypted folder to know). */
#include "duop_arc7z_int.h"
#include "duop_arccrypt.h"
#include "duop_hash.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_secret.h"

enum { CYCLES_MAX = 24, CYCLES_NONE = 63, UNITS = 64, KEY_LEN = 32, STEP = 1 << 16, PROBE_MAX = 1 << 20, PROBE_FITS = -114 };

void sz_keys_init(SzKeys *k, const CodecSink *tick)
{
    mem_zero(k, sizeof *k);
    k->tick = tick;
    k->work_left = secret_work_max();
}

void sz_keys_wipe(SzKeys *k) { secret_wipe(k, sizeof *k); }

/* an empty write: the worker's sink answers -ECANCELED once the user gave up */
static intptr_t tick(const SzKeys *k) { return k->tick->write(k->tick->ctx, (const uint8_t *)"", 0); }

static bool spend(SzKeys *k, uint64_t n)
{
    if (n > k->work_left) return false;
    k->work_left -= n;
    return true;
}

/* one character of UTF-8 at p[*i], n bytes in all; a byte that starts none stands for itself */
static uint32_t next_char(const uint8_t *p, size_t n, size_t *i)
{
    uint32_t c = p[(*i)++];
    uint32_t more = c >= 0xF0 && c < 0xF8 ? 3 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xC2 && c < 0xE0 ? 1 : 0;
    if (!more || more > n - *i) return c;
    uint32_t v = c & (0x3Fu >> more);
    for (uint32_t k = 0; k < more; k++) {
        if ((p[*i + k] & 0xC0) != 0x80) return c;
        v = v << 6 | (p[*i + k] & 0x3F);
    }
    *i += more;
    return v;
}

static size_t to_utf16(const uint8_t *p, size_t n, uint8_t *out)
{
    size_t o = 0;
    for (size_t i = 0; i < n;) {
        uint32_t c = next_char(p, n, &i), hi = 0;
        if (c >= 0x10000) {
            hi = 0xD800 + ((c - 0x10000) >> 10 & 0x3FF);
            c = 0xDC00 + (c & 0x3FF);
            out[o++] = (uint8_t)hi;
            out[o++] = (uint8_t)(hi >> 8);
        }
        out[o++] = (uint8_t)c;
        out[o++] = (uint8_t)(c >> 8);
    }
    return o;
}

/* 2^cycles units of `unit` bytes, buf holding UNITS of them whose last 8 bytes are the counter */
static intptr_t stretch(SzKeys *k, uint8_t *buf, size_t unit, uint32_t cycles, uint8_t key[KEY_LEN])
{
    uint64_t rounds = 1ull << cycles;
    uint32_t batch = rounds < UNITS ? (uint32_t)rounds : UNITS;
    ShaCtx sha;
    sha256_init(&sha);
    intptr_t r = 0;
    for (uint64_t at = 0; at < rounds && !r; at += batch) {
        for (uint32_t u = 0; u < batch; u++) __builtin_memcpy(buf + (u + 1) * unit - 8, &(uint64_t){at + u}, 8);   /* little-endian, like every target */
        sha256_update(&sha, buf, batch * unit);
        if (!(at & 0x3FFF)) r = tick(k);
    }
    char hex[65];
    sha256_final_hex(&sha, hex);
    for (int i = 0; i < KEY_LEN; i++) key[i] = (uint8_t)(sha.state[i / 4] >> (24 - 8 * (i & 3)));
    secret_wipe(hex, sizeof hex);
    secret_wipe(&sha, sizeof sha);
    return r;
}

static intptr_t derive(SzKeys *k, const uint8_t *salt, uint32_t salt_len, uint32_t cycles)
{
    size_t pn;
    const uint8_t *pw = secret_get(&pn);
    if (!pw) return -ENOKEY;
    if (cycles > CYCLES_MAX && cycles != CYCLES_NONE) return -EOPNOTSUPP;
    size_t room = UNITS * (salt_len + 2 * pn + 8) + KEY_LEN;
    uint8_t *buf = mem_alloc(room), key[KEY_LEN];
    if (!buf) return -ENOMEM;
    mem_zero(buf, room);
    __builtin_memcpy(buf, salt, salt_len);
    size_t unit = salt_len + to_utf16(pw, pn, buf + salt_len) + 8;
    intptr_t r = 0;
    if (cycles == CYCLES_NONE) {
        __builtin_memcpy(key, buf, KEY_LEN);
    } else if (!spend(k, (uint64_t)unit << cycles)) {
        r = -EOPNOTSUPP;
    } else {
        for (uint32_t u = 1; u < UNITS; u++) os_mem_copy_fast(buf + u * unit, buf, unit);
        r = stretch(k, buf, unit, cycles, key);
    }
    secret_wipe(buf, room);
    mem_free(buf);
    k->have = !r && aes_init(&k->aes, key, KEY_LEN);
    secret_wipe(key, sizeof key);
    if (r) return r;
    __builtin_memcpy(k->salt, salt, salt_len);
    k->salt_len = salt_len;
    k->cycles = cycles;
    return 0;
}

/* the key and the IV for coder c; folder after folder usually has the same key */
static intptr_t key_for(SzKeys *k, const SzCoder *c, uint8_t iv[AES_BLOCK])
{
    mem_zero(iv, AES_BLOCK);
    if (!c->props_len) return -EINVAL;
    uint32_t b0 = c->props[0], b1 = c->props_len > 1 ? c->props[1] : 0, salt_len = 0, iv_len = 0;
    if (b0 & 0xC0) {
        if (c->props_len < 2) return -EINVAL;
        salt_len = (b0 >> 7) + (b1 >> 4);
        iv_len = (b0 >> 6 & 1) + (b1 & 15);
        if (c->props_len != 2 + salt_len + iv_len) return -EINVAL;
        __builtin_memcpy(iv, c->props + 2 + salt_len, iv_len);
    }
    const uint8_t *salt = c->props + (salt_len ? 2 : 0);
    if (k->have && k->cycles == (b0 & 63) && k->salt_len == salt_len && !__builtin_memcmp(k->salt, salt, salt_len)) return 0;
    return derive(k, salt, salt_len, b0 & 63);
}

intptr_t sz_decrypt(SzKeys *k, const SzCoder *c, const uint8_t *p, uint64_t n, uint64_t usize, const CodecSink *sink)
{
    if ((n & (AES_BLOCK - 1)) || n < usize || n - usize >= AES_BLOCK) return -EINVAL;
    uint8_t iv[AES_BLOCK];
    intptr_t r = key_for(k, c, iv);
    if (r) return r;
    uint8_t *b = mem_alloc(STEP);
    if (!b) return -ENOMEM;
    for (uint64_t at = 0; at < usize && !r;) {
        size_t got = n - at < STEP ? (size_t)(n - at) : STEP, out = usize - at < got ? (size_t)(usize - at) : got;
        __builtin_memcpy(b, p + at, got);
        aes_cbc_decrypt(&k->aes, iv, b, got / AES_BLOCK);
        r = sink->write(sink->ctx, b, out);
        if (!r) r = tick(k);
        at += got;
    }
    secret_wipe(b, STEP);
    mem_free(b);
    return r;
}

/* ---- does the password fit? ---- */
typedef struct Probe {
    const uint64_t *size;                      /* the substreams of the folder */
    const uint32_t *want;
    const uint8_t *has;
    uint32_t n, crc;
    uint64_t in, total;                        /* bytes of the current substream, of all */
    bool stored;                               /* no codec: garbage does not fail by itself */
    SzKeys *k;
} Probe;

static intptr_t probe_write(void *ctx, const uint8_t *p, size_t n)
{
    Probe *b = ctx;
    if (!spend(b->k, n)) return -EOPNOTSUPP;
    b->total += n;
    while (b->n) {
        uint64_t left = *b->size - b->in;
        size_t take = n < left ? n : (size_t)left;
        b->crc = crc32_update(b->crc, p, take);
        b->in += take;
        p += take;
        n -= take;
        if (b->in < *b->size) break;
        if (*b->size && *b->has) return ~b->crc == *b->want ? PROBE_FITS : -EBADMSG;
        b->size++;
        b->want++;
        b->has++;
        b->n--;
        b->in = 0;
        b->crc = 0xFFFFFFFFu;
    }
    return !b->stored && b->total >= PROBE_MAX ? PROBE_FITS : tick(b->k);
}

intptr_t sz_key_error(intptr_t r) { return r == -EINVAL || r == -EBADMSG || r == -EFBIG ? -EKEYREJECTED : r; }

intptr_t sz_unlock(const Sz *s, const SzFolder *f, const uint8_t *p, uint64_t n, SzKeys *k)
{
    uint32_t first = 0;
    for (const SzFolder *g = s->folders; g < f; g++) first += g->n_sub;
    Probe b = {s->sub_size + first, s->sub_crc + first, s->sub_has_crc + first, f->n_sub, 0xFFFFFFFFu, 0, 0, sz_folder_stored(f), k};
    CodecSink sink = {probe_write, &b};
    uint64_t got;
    intptr_t r = sz_decode_folder(f, p, n, &sink, k, &got);
    return r == PROBE_FITS ? 0 : sz_key_error(r);
}
