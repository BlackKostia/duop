/* src/fs/arc_7z.c - .7z archives in the archive layer (freestanding C23): read only, like a compressed tar.
 *
 * Opening decodes every folder that can be decoded, one after the other, into the unlinked temporary file of the archive (arc_7z_decode, in the
 * worker with progress and cancel, or synchronously); the index then comes from the header of the archive itself (arc_7z_parse): every file
 * of a decoded folder points at its bytes in that file, with the CRC-32 of the header, which the extraction checks. The encrypted folders come
 * behind all others, so without the password the file is only shorter and every offset stays the same; an encrypted header, which needs the
 * password even for the names, is kept behind the data for the index. Files of a folder that cannot be decoded (BCJ2, PPMd ...) are listed and say why; anti items (the deletions of an update) are left out; a symlink
 * (Unix mode in the high half of the attributes) gets its target from its data. The header may itself be packed (kEncodedHeader, usually
 * LZMA): it is decoded in memory first, at most SZ_HEADER_MAX bytes. */
#include "duop_arc7z_int.h"
#include "duop_arcvfs.h"
#include "duop_hash.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_secret.h"
#include "duop_string.h"
#include "duop_sys.h"

#define SIG_LEN 32
#define ENCODED_DEPTH 4
#define FT_UNIX_DIFF 11644473600ll                                             /* seconds from 1601-01-01 to 1970-01-01 */
#define METHOD_NONE 0xFFFFu                                                    /* a member of a folder that cannot be decoded */

static const uint8_t sig[6] = {'7', 'z', 0xBC, 0xAF, 0x27, 0x1C};

bool arc_7z_plausible(const uint8_t *h, size_t n)
{
    return n >= SIG_LEN && !__builtin_memcmp(h, sig, 6) && h[6] == 0 && load_le32(h + 8) == ~crc32_update(0xFFFFFFFFu, h + 12, 20);
}

typedef struct MemSink { uint8_t *buf; uint64_t len, cap; } MemSink;

static intptr_t mem_write(void *ctx, const uint8_t *p, size_t n)
{
    MemSink *m = ctx;
    if (n > m->cap - m->len) return -EFBIG;
    __builtin_memcpy(m->buf + m->len, p, n);
    m->len += n;
    return 0;
}

/* the pack stream of folder f of s: its bytes in the archive a[0, len) */
static int pack_of(const Sz *s, const SzFolder *f, const uint8_t *a, uint64_t len, const uint8_t **p, uint64_t *n)
{
    uint64_t off = SIG_LEN + s->pack_pos;
    if (s->pack_pos > len) return -EINVAL;
    for (uint32_t k = 0; k < f->first_pack; k++) {
        if (s->pack_size[k] > len - off) return -EINVAL;
        off += s->pack_size[k];
    }
    if (f->first_pack >= s->n_pack || off > len || s->pack_size[f->first_pack] > len - off) return -EINVAL;
    *p = a + off;
    *n = s->pack_size[f->first_pack];
    return 0;
}

/* the header packed in folder 0 of e: decoded into a new buffer (its CRC checked when the folder has one), or taken from where the open left it */
static int unpack_header(const Sz *e, const uint8_t *a, uint64_t len, const SzOpen *o, uint8_t **out, uint64_t *out_len, bool *locked)
{
    if (!e->n_folders) return -EINVAL;
    const SzFolder *f = &e->folders[0];
    uint64_t size = sz_folder_size(f);
    if (size > SZ_HEADER_MAX || !size) return -EINVAL;
    const uint8_t *p;
    uint64_t n, got;
    int r = pack_of(e, f, a, len, &p, &n);
    if (r) return r;
    *locked = sz_folder_support(f) == SZ_LOCKED;
    if (*locked && !o->k && o->tail_len < size) return -ENOKEY;
    MemSink m = {mem_alloc((size_t)size + 1), 0, size};
    if (!m.buf) return -ENOMEM;
    CodecSink sink = {mem_write, &m};
    r = (int)(*locked && !o->k ? mem_write(&m, o->tail + o->tail_len - size, (size_t)size) : sz_decode_folder(f, p, n, &sink, o->k, &got));
    if (!r && f->has_crc && ~crc32_update(0xFFFFFFFFu, m.buf, (size_t)m.len) != f->crc) r = -EBADMSG;
    if (r) {
        mem_free(m.buf);
        return *locked ? (int)sz_key_error(r) : r == -EOPNOTSUPP || r == -ENOMEM ? r : -EINVAL;
    }
    *out = m.buf;
    *out_len = m.len;
    return 0;
}

int sz_read(const uint8_t *a, uint64_t len, const SzOpen *o, Sz *s)
{
    mem_zero(s, sizeof *s);
    if (!arc_7z_plausible(a, (size_t)(len < 64 ? len : 64))) return -EINVAL;
    uint64_t off = load_le64(a + 12), size = load_le64(a + 20);
    if (off > len - SIG_LEN || size > len - SIG_LEN - off) return -EINVAL;   /* cut short */
    if (!size) return 0;                                                       /* an empty archive */
    const uint8_t *h = a + SIG_LEN + off;
    if (~crc32_update(0xFFFFFFFFu, h, (size_t)size) != load_le32(a + 28)) return -EBADMSG;
    for (int depth = 0; depth < ENCODED_DEPTH; depth++) {
        SzCursor c = {h, (size_t)size, 0, false};
        uint64_t id = sz_number(&c);
        if (id == 0x01) return sz_header(&c, s);
        if (id != 0x17) return -EINVAL;
        if (s->hdr_locked) return -EOPNOTSUPP;                                 /* the encrypted header is the last one */
        Sz e = {0};
        uint8_t *buf = nullptr;
        bool locked = false;
        int r = sz_streams_info(&c, &e);
        if (!r) r = unpack_header(&e, a, len, o, &buf, &size, &locked);
        sz_free(&e);
        if (r) return r;
        mem_free(s->hdr);
        s->hdr = buf;
        s->hdr_locked = locked ? size : 0;
        h = buf;
    }
    return -EINVAL;
}

/* an encrypted folder that broke off after `got` bytes - damaged, or of another password than the first: zeros in place of the rest, so that the others
 * stay readable; the CRC-32 every one of its files has tells them apart */
static intptr_t fill(const Sz *s, const SzFolder *f, uint64_t got, const CodecSink *sink)
{
    static const uint8_t zero[4096];
    uint32_t first = 0;
    for (const SzFolder *g = s->folders; g < f; g++) first += g->n_sub;
    for (uint32_t i = 0; i < f->n_sub; i++)
        if (!s->sub_has_crc[first + i]) return -EBADMSG;
    intptr_t r = 0;
    for (uint64_t left = sz_folder_size(f) - got; left && !r;) {
        size_t n = left < sizeof zero ? (size_t)left : sizeof zero;
        r = sink->write(sink->ctx, zero, n);
        left -= n;
    }
    return r;
}

/* the folders of kind `support` (0 or SZ_LOCKED), in order, into the sink */
static intptr_t folders(const Sz *s, int support, const uint8_t *a, uint64_t len, uint64_t max_out, const CodecSink *sink, SzKeys *k, CodecResult *res)
{
    intptr_t r = 0;
    for (uint32_t i = 0; !r && i < s->n_folders; i++) {
        const SzFolder *f = &s->folders[i];
        if (sz_folder_support(f) != support) continue;                         /* a folder of neither kind: its files are listed as such, arc_7z_index */
        const uint8_t *p;
        uint64_t n, got;
        r = pack_of(s, f, a, len, &p, &n);
        if (r) break;
        if (sz_folder_size(f) > max_out - res->produced) return -EFBIG;
        r = sz_decode_folder(f, p, n, sink, k, &got);
        if (support && sz_key_error(r) == -EKEYREJECTED) r = fill(s, f, got, sink);
        res->produced += r ? 0 : sz_folder_size(f);
    }
    return r;
}

/* the password against the first encrypted folder that holds data: 0, also when there is none */
static intptr_t unlock(const Sz *s, const uint8_t *a, uint64_t len, SzKeys *k)
{
    for (uint32_t i = 0; i < s->n_folders; i++) {
        const SzFolder *f = &s->folders[i];
        const uint8_t *p;
        uint64_t n;
        if (sz_folder_support(f) != SZ_LOCKED || !sz_folder_size(f)) continue;
        intptr_t r = pack_of(s, f, a, len, &p, &n);
        return r ? r : sz_unlock(s, f, p, n, k);
    }
    return 0;
}

/* every folder that can be decoded, the encrypted ones last (the open of the archive): 0, or the first error. Without the right password the
 * encrypted ones are left out, unless somebody can be asked (g_secret_ask); that, and encrypted names always: -ENOKEY / -EKEYREJECTED */
intptr_t arc_7z_decode(const void *src, uint64_t len, uint64_t max_out, const CodecSink *sink, CodecResult *res)
{
    res->consumed = res->produced = 0;
    Sz s;
    SzKeys k;
    sz_keys_init(&k, sink);
    intptr_t r = sz_read(src, len, &(SzOpen){&k, nullptr, 0}, &s), key = 0;
    if (!r) {
        key = unlock(&s, src, len, &k);
        bool only_key = key == -ENOKEY || key == -EKEYREJECTED || key == -EOPNOTSUPP;
        if (key && (!only_key || g_secret_ask)) r = key;
    }
    if (!r) r = folders(&s, 0, src, len, max_out, sink, nullptr, res);
    if (!r && !key) r = folders(&s, SZ_LOCKED, src, len, max_out, sink, &k, res);
    if (!r && s.hdr_locked) {
        r = s.hdr_locked > max_out - res->produced ? -EFBIG : sink->write(sink->ctx, s.hdr, (size_t)s.hdr_locked);
        res->produced += r ? 0 : s.hdr_locked;
    }
    sz_keys_wipe(&k);
    sz_free(&s);
    if (!r) res->consumed = len;
    return r;
}

static bool has_nul(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (!p[i]) return true;
    return false;
}

static int64_t unix_time(uint64_t ft) { return ft ? (int64_t)(ft / 10000000u) - FT_UNIX_DIFF : 0; }

/* the item of file f (its bytes at data[off, off + size), beyond the data when its folder is encrypted and was left out) */
static int add_file(ArcIndex *x, const Sz *s, const SzFile *f, uint64_t off, int support, const uint8_t *data, uint64_t len, ArcParseInfo *info)
{
    ArcItem pr = {0};
    pr.mtime = f->has_mtime ? unix_time(f->mtime_ft) : 0;
    bool has_unix = f->has_attrib && (f->attrib & 0x8000);
    uint32_t type = has_unix ? (f->attrib >> 16) & 0170000 : 0;
    pr.mode = has_unix ? (f->attrib >> 16) & 07777 : f->has_attrib && (f->attrib & 1) ? 0444 : f->dir ? 0755 : 0644;
    const char *name = s->names + f->name, *link = nullptr;
    size_t ll = 0;
    if (f->dir || (f->has_attrib && (f->attrib & 0x10))) {
        pr.flags = ARC_F_DIR;
    } else if (support < 0) {
        pr.method = METHOD_NONE;
        pr.size = pr.comp_size = f->size;
        info->unsupported++;
    } else if (f->size) {
        bool here = off <= len && f->size <= len - off;
        pr.size = pr.comp_size = f->size;
        pr.off = off;
        pr.crc32 = f->crc;
        pr.flags |= (f->has_crc ? ARC_F_CRC : 0) | (support ? ARC_F_ENCRYPTED : 0);
        info->encrypted += support;
        info->secret |= support && here;
        if (!here && !support) {
            pr.flags |= ARC_F_TRUNCATED;
            info->damaged = 1;
        } else if (here && type == 0120000 && f->size < 4096 && !has_nul(data + off, (size_t)f->size)) {
            link = (const char *)data + off;
            ll = (size_t)f->size;
            pr.flags = (pr.flags & ~(uint32_t)ARC_F_ENCRYPTED) | ARC_F_SYMLINK;
            pr.size = pr.comp_size = 0;
        }
    }
    if (type && type != 0100000 && type != 0040000 && type != 0120000) pr.flags |= ARC_F_SPECIAL;
    int r = arc_idx_add(x, name, str_len(name), link, ll, &pr);
    if (r == -ENOMEM || r == -EFBIG) return r;
    if (r) info->skipped++;
    return 0;
}

/* the index of the archive a[0, alen) whose decoded folders are data[0, len) */
int arc_7z_index(ArcIndex *x, const uint8_t *a, uint64_t alen, const uint8_t *data, uint64_t len, ArcParseInfo *info)
{
    mem_zero(info, sizeof *info);
    Sz s;
    int r = sz_read(a, alen, &(SzOpen){nullptr, data, len}, &s);
    info->secret = s.hdr_locked != 0;
    if (s.hdr_locked) len -= s.hdr_locked;                                     /* only the members' data from here on */
    uint64_t next[2] = {0, 0}, base = 0, in_folder = 0;                        /* where the next plain / encrypted folder starts in data, the current one */
    for (uint32_t i = 0; !r && i < s.n_folders; i++)
        if (!sz_folder_support(&s.folders[i])) next[SZ_LOCKED] += sz_folder_size(&s.folders[i]);
    uint32_t fi = 0, left = 0;                                                 /* the next folder, the files of the current one still to come */
    int support = 0;
    for (uint32_t i = 0; !r && i < s.n_files; i++) {
        const SzFile *f = &s.files[i];
        if (f->anti) continue;
        if (f->stream) {
            while (!left && fi < s.n_folders) {                                /* the next folder that holds files */
                const SzFolder *d = &s.folders[fi++];
                support = sz_folder_support(d);
                left = d->n_sub;
                in_folder = 0;
                if (support < 0) continue;
                base = next[support];
                next[support] += sz_folder_size(d);
            }
            r = add_file(x, &s, f, base + in_folder, support, data, len, info);
            in_folder += f->size;
            left -= left > 0;
        } else {
            r = add_file(x, &s, f, 0, 0, data, len, info);
        }
    }
    sz_free(&s);
    info->end = len;
    return r;
}

/* arc_parse_source for ARC_7Z: the header comes from the archive file itself (mapped here, guarded against a file cut short) */
int arc_7z_parse(ArcIndex *x, const uint8_t *data, uint64_t len, const char *path, ArcParseInfo *info)
{
    uint64_t alen = 0;
    int err = 0;
    void *m = arc_map_file(path, &alen, &err);
    if (!m) return err;
    TryFrame t;
    volatile int r = -EIO;
    if (os_try_begin(&t) == 0) {
        r = arc_7z_index(x, m, alen, data, len, info);
        os_try_end(&t);
    }
    os_munmap(m, (size_t)alen);
    return r;
}
