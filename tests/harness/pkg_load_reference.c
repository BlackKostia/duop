/* Frozen reference oracle: the 4 MiB / 1024-member package loader (src/fs/archive_parse.c and the archive half of src/fs/pkg_archive.c up to
 * v2.33.0) that src/fs/pkg_unpack.c replaced. The frozen asm package manager and package archive still call it. */
#include "duop_pkg.h"
#include "duop_arc.h"
#include "duop_hash.h"
#include "duop_inflate.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"

#define ARC_MAX_FILE 4194304
#define ARC_MAX_ENTRIES 1024
#define ARC_MAX_UNCOMP 67108864

typedef struct ArcEntry {            /* 288 bytes */
    char name[256];
    uint64_t off;                    /* tar: data offset; zip: local header offset */
    uint64_t size;                   /* uncompressed */
    uint64_t comp_size;
    uint32_t method;                 /* 0 stored, 8 deflate */
    uint32_t is_dir;
} ArcEntry;
_Static_assert(sizeof(ArcEntry) == 288, "AENT_SIZE of the assembler");

typedef struct ArcCtx {
    uint32_t type;                   /* ARC_TAR / ARC_TGZ / ARC_ZIP */
    uint32_t count;
    uint8_t *raw;                    /* the archive (a .tar.gz already gunzipped) */
    uint64_t raw_len;
    ArcEntry *entries;               /* ARC_MAX_ENTRIES slots */
    char sub[PATH_MAX];              /* the folder shown inside the archive ("" or "a/b/") */
    char orig[PATH_MAX];             /* the real directory the archive was entered from */
    char file[PATH_MAX];             /* the archive file */
} ArcCtx;
_Static_assert(sizeof(ArcCtx) == 32 + 3 * PATH_MAX, "ACTX_SIZE of the assembler");

int arc_is_archive(const char *name);
void arc_parse_tar(ArcCtx *ctx);
void arc_parse_zip(ArcCtx *ctx);
void *arc_ungzip(const uint8_t *src, uint64_t len, uint64_t *out_len);
void pkg_free_archive(ArcCtx *ctx);
ArcCtx *pkg_load_archive_sha(const char *path, char *out_sha_hex65);
ArcCtx *pkg_load_archive(const char *path);
int pkg_extract_entry_to(ArcCtx *ctx, ArcEntry *ent, const char *dest_path);

/* only for the harnesses without src/fs/arc_detect.c */
__attribute__((weak)) int arc_is_archive(const char *name)
{
    size_t n = str_len(name);
    if (n >= 4 && !str_casecmp(name + n - 4, ".zip")) return ARC_ZIP;
    return n >= 4 && !str_casecmp(name + n - 4, ".tar") ? ARC_TAR : ARC_TGZ;
}

/* tar numbers: octal digits, blanks skipped, ended by NUL or anything else */
static uint64_t arc_octal(const uint8_t *p, int n)
{
    uint64_t v = 0;
    for (int i = 0; i < n && p[i]; i++) {
        if (p[i] == ' ') continue;
        if (p[i] < '0' || p[i] > '7') break;
        v = v << 3 | (uint64_t)(p[i] - '0');
    }
    return v;
}

void arc_parse_tar(ArcCtx *ctx)
{
    const uint8_t *raw = ctx->raw;
    uint64_t len = ctx->raw_len, off = 0;
    while (len - off >= 512 && raw[off] && ctx->count < ARC_MAX_ENTRIES) {   /* off <= len holds throughout */
        ArcEntry *e = &ctx->entries[ctx->count];
        (void)str_copy(e->name, (const char *)raw + off, 100);
        uint64_t data = off + 512, avail = len - data, size = arc_octal(raw + off + 124, 12);
        if (size > avail) size = avail;                                  /* clamp to the buffer */
        e->size = e->comp_size = size;
        e->off = data;
        e->method = 0;
        e->is_dir = raw[off + 156] == '5';
        ctx->count++;
        off = data + ((size + 511) & ~(uint64_t)511);
        if (off > len) break;
    }
}

/* the ZIP64 end-of-central-directory record behind its locator: (cd offset, entries) */
static void arc_zip64_eocd(const uint8_t *raw, uint64_t len, uint64_t eocd, uint64_t *cd, uint64_t *total)
{
    if (eocd < 20 || load_le32(raw + eocd - 20) != 0x07064b50) return;
    uint64_t z = load_le64(raw + eocd - 12);
    if (z > len || len - z < 56 || load_le32(raw + z) != 0x06064b50) return;
    *total = load_le64(raw + z + 32);
    if (*total > ARC_MAX_ENTRIES) *total = ARC_MAX_ENTRIES;
    *cd = load_le64(raw + z + 48);
}

/* the ZIP64 extra field (0x0001) of a central record: the 64-bit size / compressed size / offset that read 0xFFFFFFFF */
static void arc_zip64_extra(ArcEntry *e, const uint8_t *p, uint64_t rem)
{
    const uint64_t big = 0xFFFFFFFFu;
    if (e->size != big && e->comp_size != big && e->off != big) return;
    while (rem >= 4) {
        uint32_t id = load_le16(p), sz = load_le16(p + 2);
        p += 4;
        rem -= 4;
        if (sz > rem) return;
        if (id != 1) { p += sz; rem -= sz; continue; }
        uint64_t *fields[3] = {&e->size, &e->comp_size, &e->off};
        for (int i = 0; i < 3; i++) {
            if (*fields[i] != big) continue;
            if (sz < 8) return;
            *fields[i] = load_le64(p);
            p += 8;
            sz -= 8;
        }
        return;
    }
}

/* the local header must lie in the buffer; sizes are clamped to the data behind it. Only then the entry counts. */
static void arc_zip_validate(ArcCtx *ctx, ArcEntry *e)
{
    uint64_t len = ctx->raw_len, off = e->off;
    if (off > len || len - off < 30) return;
    uint64_t hdr = 30 + (uint64_t)load_le16(ctx->raw + off + 26) + load_le16(ctx->raw + off + 28);
    if (hdr > len - off) return;
    uint64_t avail = len - off - hdr;
    if (e->comp_size > avail) e->comp_size = avail;
    if (!e->method && e->size > e->comp_size) e->size = e->comp_size;
    ctx->count++;
}

void arc_parse_zip(ArcCtx *ctx)
{
    const uint8_t *raw = ctx->raw;
    uint64_t len = ctx->raw_len;
    if (len < 22) return;
    uint64_t eocd = len - 22;
    for (int steps = 0; load_le32(raw + eocd) != 0x06054b50; steps++) {   /* behind a comment of up to 64 KiB */
        if (!eocd || steps + 1 >= 65536) return;
        eocd--;
    }
    uint64_t cd = load_le32(raw + eocd + 16), total = load_le16(raw + eocd + 10);
    if (cd == 0xFFFFFFFFu || total == 0xFFFF) arc_zip64_eocd(raw, len, eocd, &cd, &total);
    for (uint32_t i = 0; i < (uint32_t)total; i++) {
        if (cd > len || len - cd < 46 || load_le32(raw + cd) != 0x02014b50 || ctx->count >= ARC_MAX_ENTRIES) return;
        const uint8_t *r = raw + cd;
        ArcEntry *e = &ctx->entries[ctx->count];
        e->method = load_le16(r + 10);
        e->comp_size = load_le32(r + 20);
        e->size = load_le32(r + 24);
        e->off = load_le32(r + 42);
        uint64_t nlen = load_le16(r + 28), xlen = load_le16(r + 30), clen = load_le16(r + 32);
        if (nlen > len - cd - 46) return;
        (void)str_copy(e->name, (const char *)r + 46, (nlen > 255 ? 255 : nlen) + 1);
        size_t n = str_len(e->name);
        e->is_dir = n && e->name[n - 1] == '/';
        if (xlen <= len - cd - 46 - nlen) arc_zip64_extra(e, r + 46 + nlen, xlen);
        arc_zip_validate(ctx, e);
        cd += 46 + nlen + xlen + clen;
    }
}

/* gzip member -> inflated data (capacity: ISIZE clamped to 64 KiB .. 8 MiB) */
void *arc_ungzip(const uint8_t *src, uint64_t len, uint64_t *out_len)
{
    if (len < 18 || load_le16(src) != 0x8B1F || src[2] != 8) return nullptr;
    uint8_t flg = src[3];
    uint64_t p = 10;
    if (flg & 4) {                                                      /* FEXTRA */
        if (len - p < 2) return nullptr;
        p += 2 + (uint64_t)load_le16(src + p);
    }
    for (int f = 8; f <= 16; f += 8)                                     /* FNAME, FCOMMENT: NUL-terminated */
        if (flg & f) {
            do {
                if (p >= len) return nullptr;
            } while (src[p++]);
        }
    if (flg & 2) p += 2;                                                 /* FHCRC */
    if (p > len || len - p < 8) return nullptr;
    uint32_t cap = load_le32(src + len - 4);                             /* ISIZE */
    if (cap < 65536) cap = 65536;
    if (cap > 8388608) cap = 8388608;
    uint8_t *dst = mem_alloc(cap);
    if (!dst) return nullptr;
    intptr_t r = inflate_raw(src + p, len - p - 8, dst, cap);
    if (r < 0) {
        mem_free(dst);
        return nullptr;
    }
    *out_len = (uint64_t)r;
    return dst;
}

void pkg_free_archive(ArcCtx *ctx)
{
    if (!ctx) return;
    mem_free(ctx->raw);
    mem_free(ctx->entries);
    mem_free(ctx);
}

/* the archive at path, indexed; out_sha_hex65 (may be NULL) gets the SHA-256 of the bytes read. NULL when unreadable or OOM. */
ArcCtx *pkg_load_archive_sha(const char *path, char *out_sha_hex65)
{
    int type = arc_is_archive(path);
    if (!type) return nullptr;
    ArcCtx *ctx = mem_alloc(sizeof *ctx);
    if (!ctx) return nullptr;
    mem_zero(ctx, sizeof *ctx);
    ctx->type = (uint32_t)type;
    ctx->entries = mem_alloc(ARC_MAX_ENTRIES * sizeof(ArcEntry));
    ctx->raw = mem_alloc(ARC_MAX_FILE);
    size_t got = 0;
    if (!ctx->entries || !ctx->raw || fs_read_file_head(path, ctx->raw, ARC_MAX_FILE, &got) < 0) goto fail;
    ctx->raw_len = got;
    if (out_sha_hex65) {
        ShaCtx sha;
        sha256_init(&sha);
        sha256_update(&sha, ctx->raw, ctx->raw_len);
        sha256_final_hex(&sha, out_sha_hex65);
    }
    if (type == ARC_TGZ) {
        uint64_t n = 0;
        uint8_t *plain = arc_ungzip(ctx->raw, ctx->raw_len, &n);
        if (!plain) goto fail;
        mem_free(ctx->raw);
        ctx->raw = plain;
        ctx->raw_len = n;
    }
    if (type == ARC_ZIP) arc_parse_zip(ctx);
    else arc_parse_tar(ctx);
    return ctx;
fail:
    pkg_free_archive(ctx);
    return nullptr;
}

ArcCtx *pkg_load_archive(const char *path)
{
    return pkg_load_archive_sha(path, nullptr);
}

/* entry ent of ctx written to dest_path (stored, deflated or tar data): 0 / -1 */
int pkg_extract_entry_to(ArcCtx *ctx, ArcEntry *ent, const char *dest_path)
{
    uint64_t avail = ctx->raw_len;
    if (ent->off > avail) return -1;
    const uint8_t *p = ctx->raw + ent->off;
    avail -= ent->off;
    uint64_t comp = avail;
    if (ctx->type == ARC_ZIP) {
        if (avail < 30) return -1;
        uint64_t hdr = 30 + (uint64_t)load_le16(p + 26) + load_le16(p + 28);
        if (avail < hdr) return -1;
        p += hdr;
        avail -= hdr;
        comp = ent->comp_size < avail ? ent->comp_size : avail;
    }
    if (ent->method == 8) {
        if (ent->size > ARC_MAX_UNCOMP) return -1;
        uint8_t *out = mem_alloc(ent->size ? ent->size : 1);
        if (!out) return -1;
        int64_t n = inflate_raw(p, comp, out, ent->size);
        int r = n < 0 ? -1 : pkg_write_file(dest_path, out, (uint64_t)n);
        mem_free(out);
        return r;
    }
    if (ent->method) return -1;
    uint64_t len = ent->size < comp ? ent->size : comp;
    return pkg_write_file(dest_path, p, len < avail ? len : avail);
}
