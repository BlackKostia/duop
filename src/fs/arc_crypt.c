/* src/fs/arc_crypt.c - reading the encrypted members of a zip (freestanding C23; include/duop_arccrypt.h).
 *
 * The parameters come from the member's local header: general purpose bit 0 (the traditional PKWARE cipher: a 12-byte header whose last byte
 * is known) or method 99 with the extra field 0x9901 (WinZip AES: salt, two check bytes, the data in counter mode, 10 bytes of HMAC-SHA1 over
 * the encrypted data; the keys are 1000 rounds of PBKDF2). PKWARE's own "strong encryption" (bit 6) is not supported. */
#include "duop_arcbox.h"
#include "duop_arccrypt.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_secret.h"
#include "duop_sys.h"

enum { STEP = 1 << 16, MAC_LEN = 10 };
int g_zip_scratch = -1;

/* ---- the traditional cipher ---- */
static uint32_t g_crc[256];

static uint32_t crc_step(uint32_t c, uint8_t b) { return g_crc[(c ^ b) & 255] ^ c >> 8; }

static void keys_mix(uint32_t k[3], uint8_t plain)
{
    k[0] = crc_step(k[0], plain);
    k[1] = (k[1] + (k[0] & 255)) * 134775813u + 1;
    k[2] = crc_step(k[2], (uint8_t)(k[1] >> 24));
}

static void keys_decrypt(uint32_t k[3], uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        uint32_t t = (k[2] | 2) & 0xFFFF;
        b[i] ^= (uint8_t)(t * (t ^ 1) >> 8);
        keys_mix(k, b[i]);
    }
}

static intptr_t pk_open(const uint8_t *h, const ArcItem *it, ZipLock *l, const uint8_t *pw, size_t pn)
{
    uint8_t head[12];
    if (l->n < sizeof head) return -EINVAL;
    if (!g_crc[255])
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? c >> 1 ^ 0xEDB88320u : c >> 1;
            g_crc[i] = c;
        }
    l->k[0] = 0x12345678;
    l->k[1] = 0x23456789;
    l->k[2] = 0x34567890;
    for (size_t i = 0; i < pn; i++) keys_mix(l->k, pw[i]);
    __builtin_memcpy(head, l->data, sizeof head);
    keys_decrypt(l->k, head, sizeof head);
    l->data += sizeof head;
    l->n -= sizeof head;
    bool ok = head[11] == it->crc32 >> 24 || ((load_le16(h + 6) & 8) && head[11] == h[11]);   /* bit 3: the CRC came later, the time stands for it */
    return ok ? 0 : -EKEYREJECTED;
}

/* ---- WinZip AES ---- */
/* the extra field 0x9901 of the local header h: NULL when it is missing or too short */
static const uint8_t *aes_extra(const uint8_t *h)
{
    const uint8_t *x = h + 30 + load_le16(h + 26);
    for (uint32_t n = load_le16(h + 28); n >= 4;) {
        uint32_t id = load_le16(x), sz = load_le16(x + 2);
        if (sz > n - 4) return nullptr;
        if (id == 0x9901) return sz >= 7 ? x + 4 : nullptr;
        x += 4 + sz;
        n -= 4 + sz;
    }
    return nullptr;
}

static intptr_t aes_open(const uint8_t *h, ZipLock *l, const uint8_t *pw, size_t pn)
{
    const uint8_t *x = aes_extra(h);
    if (!x) return -EINVAL;
    uint32_t ver = load_le16(x), strength = x[4];
    if (ver < 1 || ver > 2 || strength < 1 || strength > 3) return -EOPNOTSUPP;
    size_t key = 8 + 8 * strength, salt = key / 2;
    if (l->n < salt + 2 + MAC_LEN) return -EINVAL;
    l->method = (uint16_t)load_le16(x + 5);
    l->no_crc = ver == 2;
    uint8_t dk[2 * 32 + 2];                                                    /* the key, the key of the MAC, two check bytes */
    pbkdf2_sha1(pw, pn, l->data, salt, 1000, dk, 2 * key + 2);
    bool ok = secret_equal(dk + 2 * key, l->data + salt, 2) && aes_ctr_init(&l->a.ctr, dk, key);
    hmac_sha1_init(&l->a.hmac, dk + key, key);
    secret_wipe(dk, sizeof dk);
    l->data += salt + 2;
    l->n -= salt + 2 + MAC_LEN;
    l->mac = l->data + l->n;
    return ok ? 0 : -EKEYREJECTED;
}

intptr_t zip_lock_open(const ArcSource *s, const ArcItem *it, ZipLock *l)
{
    mem_zero(l, sizeof *l);
    intptr_t r = arc_zip_packed(s, it, &l->data);
    if (r) return r;
    const uint8_t *h = s->data + it->off;
    if (load_le16(h + 6) & 0x40) return -EOPNOTSUPP;
    l->n = it->comp_size;
    l->method = (uint16_t)load_le16(h + 8);
    l->aes = it->method == 99;
    size_t pn;
    const uint8_t *pw = secret_get(&pn);
    if (!pw) return -ENOKEY;
    r = l->aes ? aes_open(h, l, pw, pn) : pk_open(h, it, l, pw, pn);
    if (r) zip_lock_close(l);
    return r;
}

void zip_lock_close(ZipLock *l) { secret_wipe(l, sizeof *l); }

/* ---- the data ---- */
static intptr_t cancelled(ArcXfer *x)
{
    intptr_t r = x && x->progress ? x->progress(x->ctx, 0) : 0;
    if (r < 0) x->sink_err = r;
    return r < 0 ? r : 0;
}

static intptr_t mac_check(ZipLock *l, ArcXfer *x)
{
    for (uint64_t at = 0; at < l->n;) {
        size_t k = l->n - at < 16 * STEP ? (size_t)(l->n - at) : 16 * STEP;
        intptr_t r = cancelled(x);
        if (r) return r;
        hmac_sha1_update(&l->a.hmac, l->data + at, k);
        at += k;
    }
    uint8_t mac[SHA1_LEN];
    hmac_sha1_final(&l->a.hmac, mac);
    return secret_equal(mac, l->mac, MAC_LEN) ? 0 : -EBADMSG;
}

intptr_t zip_lock_read(ZipLock *l, const CodecSink *sink, ArcXfer *x)
{
    intptr_t r = l->aes ? mac_check(l, x) : 0;
    if (r) return r;
    uint8_t *b = mem_alloc(STEP);
    if (!b) return -ENOMEM;
    for (uint64_t at = 0; at < l->n && !r;) {
        size_t k = l->n - at < STEP ? (size_t)(l->n - at) : STEP;
        __builtin_memcpy(b, l->data + at, k);
        if (l->aes) aes_ctr_xor(&l->a.ctr, b, k);
        else keys_decrypt(l->k, b, k);
        r = sink->write(sink->ctx, b, k);
        at += k;
        if (!r) r = cancelled(x);
    }
    secret_wipe(b, STEP);
    mem_free(b);
    return r;
}

intptr_t zip_plain_write(void *ctx, const uint8_t *buf, size_t n)
{
    ZipPlain *z = ctx;
    if (z->fd < 0) {
        __builtin_memcpy(z->p + z->n, buf, n);
    } else {
        intptr_t r = sys_write_all(z->fd, buf, n);
        if (r < 0) return r;
    }
    z->n += n;
    return 0;
}

intptr_t zip_plain_open(ZipPlain *z, uint64_t n)
{
    *z = (ZipPlain){nullptr, 0, -1};
    uint64_t room = n ? n : 1;
    if (room > ZIP_PLAIN_MEM) {
        intptr_t fd = g_zip_scratch >= 0 ? g_zip_scratch : arc_temp_open("/", room);
        if (fd < 0) return fd;
        if (fd == g_zip_scratch) (void)os_lseek((int)fd, 0, 0);                 /* over what the member before left there */
        z->fd = (int)fd;
        return 0;
    }
    intptr_t p = os_mmap(nullptr, room, PROT_READ | PROT_WRITE, MAP_PRIVATE_ANON, -1, 0);
    if (os_is_err(p)) return -ENOMEM;
    z->p = (uint8_t *)p;
    return 0;
}

intptr_t zip_plain_done(ZipPlain *z, uint64_t n, intptr_t r)
{
    uint64_t room = n ? n : 1;
    if (!r && z->fd >= 0) {
        intptr_t p = os_mmap(nullptr, room, PROT_READ, MAP_SHARED, z->fd, 0);
        if (os_is_err(p)) r = p;
        else z->p = (uint8_t *)p;
    }
    z->n = z->p ? room : 0;                                                    /* what zip_plain_free unmaps */
    if (r) zip_plain_free(z);
    else z->n = n;
    return r;
}

intptr_t zip_plain_read(ZipLock *l, ArcXfer *x, ZipPlain *out)
{
    intptr_t r = zip_plain_open(out, l->n);
    if (r) return r;
    CodecSink sink = {zip_plain_write, out};
    return zip_plain_done(out, l->n, zip_lock_read(l, &sink, x));
}

void zip_plain_free(ZipPlain *z)
{
    size_t room = z->n ? z->n : 1;
    if (z->p && z->fd < 0) secret_wipe(z->p, room);
    if (z->p) (void)os_munmap(z->p, room);
    if (z->fd >= 0 && z->fd != g_zip_scratch) (void)os_close(z->fd);
    *z = (ZipPlain){nullptr, 0, -1};
}

intptr_t arc_check_password(const ArcSource *s, const ArcIndex *x, const uint32_t *sel, uint32_t n)
{
    if (s->type != ARC_ZIP) return 0;
    for (uint32_t i = 0; i < n; i++) {
        const ArcItem *it = &x->items[sel[i]];
        if (!(it->flags & ARC_F_ENCRYPTED) || (it->flags & (ARC_F_DIR | ARC_F_UNSAFE | ARC_F_SPECIAL | ARC_F_TRUNCATED))) continue;
        intptr_t r = arc_box_password(s, it);
        return r == -ENOKEY || r == -EKEYREJECTED ? r : 0;                     /* any other trouble is this member's own */
    }
    return 0;
}
