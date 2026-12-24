/* src/fs/arc_cache.c - the persistent index of compressed archives (freestanding C23; include/duop_arccache.h has the contract).
 *
 * A cache file is a 128-byte CacheHdr (the key of the archive, the parse report, the counts, the CRC-32 of the payload and of the header
 * itself), the ArcItem table in the order the parser added the members, and the names arena. Nothing in it is trusted: the size must add up,
 * both CRCs must match, the key must equal the archive as it is now, and the members go through arc_idx_add again - a name the table rules
 * would refuse or skip makes the whole cache a miss. A store writes a private temporary file and renames it over the slot, so a reader sees
 * the old cache or the new one, never a mix; a crash leaves at most a stray "*.tmp.<pid>" that the next store of that process replaces. */
#include "duop_arccache.h"
#include "duop_hash.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"

uint64_t g_arc_lazy_cap;

enum { CACHE_VERSION = 2, EDGE = 65536 };
static const char CACHE_MAGIC[8] = "DUOPAIX";

typedef struct {
    char magic[8];
    uint32_t version, type;
    uint64_t dev, ino;
    int64_t size, mtime;
    uint32_t nsec, head, tail, count;               /* head / tail: CRC-32 of the first and the last EDGE bytes of the archive */
    uint64_t ulen, names_len;                       /* the unpacked length; the bytes of the names arena */
    uint32_t damaged, skipped, unsupported, encrypted, overlap, comment_len;
    uint64_t end, comment_off;
    uint32_t payload_crc, header_crc;               /* items + names; the 120 bytes before header_crc */
} CacheHdr;
_Static_assert(sizeof(CacheHdr) == 128, "the cache header is 128 bytes");

uint64_t arc_lazy_budget(int type)
{
    uint64_t b = type == ARC_TZST || type == ARC_ZST ? 512ull << 20 : type == ARC_TBZ || type == ARC_BZ ? 16ull << 20 : 128ull << 20;
    return g_arc_lazy_cap && g_arc_lazy_cap < b ? g_arc_lazy_cap : b;
}

static uint32_t crc_of(const void *p, size_t n) { return ~crc32_update(0xFFFFFFFFu, p, n); }

static void key_into(CacheHdr *h, const ArcCacheKey *k)
{
    h->dev = k->dev;
    h->ino = k->ino;
    h->size = k->size;
    h->mtime = k->mtime;
    h->nsec = k->nsec;
    h->head = k->head;
    h->tail = k->tail;
}

int arc_cache_key(const char *path, ArcCacheKey *h, void **map, uint64_t *len)
{
    intptr_t fd = os_openat(AT_FDCWD, path, O_RDONLY | O_CLOEXEC | O_NONBLOCK, 0);
    if (os_is_err(fd)) return (int)fd;
    FileStat st;
    int r = os_fstat((int)fd, &st);
    void *m = !r && (st.mode & S_IFMT) == S_IFREG && st.size > 0 ? os_mmap_file_ro((int)fd, (size_t)st.size) : nullptr;
    (void)os_close((int)fd);
    if (!m) return r < 0 ? r : (st.mode & S_IFMT) != S_IFREG || st.size <= 0 ? -EINVAL : -ENOMEM;
    uint64_t n = (uint64_t)st.size, e = n < EDGE ? n : EDGE;
    TryFrame f;
    volatile int rc = -EIO;
    if (os_try_begin(&f) == 0) {                                          /* the file may be cut short under the mapping */
        h->head = crc_of(m, (size_t)e);
        h->tail = crc_of((const uint8_t *)m + n - e, (size_t)e);
        rc = 0;
        os_try_end(&f);
    }
    if (rc) {
        os_munmap(m, (size_t)n);
        return rc;
    }
    h->dev = st.dev;
    h->ino = st.ino;
    h->size = st.size;
    h->mtime = st.mtime;
    h->nsec = st.mtime_nsec;
    *map = m;
    *len = n;
    return 0;
}

static const char *env_value(const char *name, size_t n)
{
    for (char **e = g_envp; e && *e; e++)
        if (str_starts_with(*e, name) && (*e)[n]) return *e + n;
    return nullptr;
}

bool arc_cache_path(const ArcCacheKey *h, const char *ext, char *out, bool make)
{
    const char *base = env_value("XDG_CACHE_HOME=", 15);
    if (base && base[0] == '/') {
        (void)str_copy(out, base, PATH_MAX);
    } else {
        const char *home = env_value("HOME=", 5);
        if (!home || home[0] != '/' || path_join(out, home, ".cache", PATH_MAX) < 0) return false;
    }
    static const char *const parts[] = {"duop", "arcidx"};
    for (int i = 0; i < 2; i++) {
        if (make) (void)os_mkdirat(AT_FDCWD, out, 0700);                  /* fault-checked: may exist; the open of the slot reports the rest */
        if (path_join(out, out, parts[i], PATH_MAX) < 0) return false;
    }
    if (make) (void)os_mkdirat(AT_FDCWD, out, 0700);                      /* fault-checked: may exist */
    uint64_t v = 0xCBF29CE484222325ull;                                   /* FNV-1a over device and inode picks the slot */
    for (int i = 0; i < 16; i++) v = (v ^ (uint8_t)((i < 8 ? h->dev : h->ino) >> (8 * (i & 7)))) * 0x100000001B3ull;
    char name[16] = "/00";
    uint32_t slot = (uint32_t)(v % ARC_CACHE_SLOTS);
    name[1] = (char)('0' + slot / 10);
    name[2] = (char)('0' + slot % 10);
    (void)str_cat(name, ext, sizeof name);
    return str_cat(out, name, PATH_MAX) < PATH_MAX - 1;
}

/* writes header + items + names into a new temporary file beside slot and renames it over slot: 0 or -errno (no temporary file left) */
static int write_slot(const char *slot, const CacheHdr *h, const ArcIndex *x)
{
    char tmp[PATH_MAX];
    size_t n = str_copy(tmp, slot, sizeof tmp);
    if (n + 32 >= sizeof tmp) return -ENAMETOOLONG;
    (void)str_copy(tmp + n, ".tmp.", sizeof tmp - n);
    (void)u64_to_dec((uint64_t)os_getpid(), tmp + n + 5);
    (void)os_unlinkat(AT_FDCWD, tmp, 0);                                  /* fault-checked: a stray of this pid from an earlier crash */
    intptr_t fd = os_openat(AT_FDCWD, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (os_is_err(fd)) return (int)fd;
    intptr_t r = sys_write_all((int)fd, h, sizeof *h);
    if (r >= 0) r = sys_write_all((int)fd, x->items, (size_t)x->count * sizeof(ArcItem));
    if (r >= 0) r = sys_write_all((int)fd, x->names, (size_t)x->names_len);
    if (os_close((int)fd) < 0 && r >= 0) r = -EIO;
    if (r >= 0) r = os_renameat2(AT_FDCWD, tmp, AT_FDCWD, slot, 0);      /* atomic-replace: the slot is our own cache file, a reader sees the old or the new one */
    if (r < 0) (void)os_unlinkat(AT_FDCWD, tmp, 0);                      /* fault-checked: best effort, ours */
    return r < 0 ? (int)r : 0;
}

int arc_cache_store(const char *path, const ArcSource *s, const ArcIndex *x, const ArcParseInfo *info)
{
    if (!arc_decoder_of(s->type) || s->lazy_max || s->len < ARC_CACHE_MIN || info->secret) return 0;
    return arc_cache_put(path, s->type, s->len, x, info);
}

int arc_cache_put(const char *path, int type, uint64_t ulen, const ArcIndex *x, const ArcParseInfo *info)
{
    uint64_t items = (uint64_t)x->count * sizeof(ArcItem);
    if (x->names_len >= UINT32_MAX || sizeof(CacheHdr) + items + x->names_len > ARC_CACHE_MAX_FILE) return 0;
    CacheHdr h;
    mem_zero(&h, sizeof h);
    ArcCacheKey k;
    void *m;
    uint64_t mlen;
    int r = arc_cache_key(path, &k, &m, &mlen);
    if (r) return r;
    os_munmap(m, (size_t)mlen);
    key_into(&h, &k);
    mem_copy(h.magic, CACHE_MAGIC, sizeof h.magic);
    h.version = CACHE_VERSION;
    h.type = (uint32_t)type;
    h.count = x->count;
    h.ulen = ulen;
    h.names_len = x->names_len;
    h.damaged = info->damaged;
    h.skipped = info->skipped;
    h.unsupported = info->unsupported;
    h.encrypted = info->encrypted;
    h.overlap = info->overlap;
    h.comment_len = info->comment_len;
    h.end = info->end;
    h.comment_off = info->comment_off;
    h.payload_crc = ~crc32_update(crc32_update(0xFFFFFFFFu, (const uint8_t *)x->items, (size_t)items), (const uint8_t *)x->names, (size_t)x->names_len);
    h.header_crc = crc_of(&h, offsetof(CacheHdr, header_crc));
    char *slot = mem_alloc(PATH_MAX);
    if (!slot) return -ENOMEM;
    r = arc_cache_path(&k, ".idx", slot, true) ? write_slot(slot, &h, x) : -ENOENT;
    mem_free(slot);
    return r ? r : 1;
}

/* the cache file of key k read whole into *buf (mem_alloc'd): its length, 0 when there is none usable */
static uint64_t read_slot(const ArcCacheKey *k, uint8_t **buf)
{
    char slot[PATH_MAX];
    if (!arc_cache_path(k, ".idx", slot, false)) return 0;
    intptr_t fd = os_openat(AT_FDCWD, slot, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0);
    if (os_is_err(fd)) return 0;
    FileStat st;
    uint64_t n = 0;
    if (os_fstat((int)fd, &st) == 0 && (st.mode & S_IFMT) == S_IFREG && st.size >= (int64_t)sizeof(CacheHdr) && (uint64_t)st.size <= ARC_CACHE_MAX_FILE)
        n = (uint64_t)st.size;
    uint8_t *b = n ? mem_alloc((size_t)n) : nullptr;
    uint64_t got = 0;
    while (b && got < n) {
        intptr_t r = sys_read_retry((int)fd, b + got, (size_t)(n - got));
        if (r <= 0) break;
        got += (uint64_t)r;
    }
    (void)os_close((int)fd);
    if (!b || got != n) {
        mem_free(b);
        return 0;
    }
    *buf = b;
    return n;
}

/* the header of buf matches the archive (key k, type) and the sizes and checksums add up */
static bool header_ok(const uint8_t *buf, uint64_t n, const ArcCacheKey *k, int type, CacheHdr *h)
{
    mem_copy(h, buf, sizeof *h);
    if (os_mem_cmp_fast(h->magic, CACHE_MAGIC, sizeof h->magic) || h->version != CACHE_VERSION || h->header_crc != crc_of(h, offsetof(CacheHdr, header_crc))) return false;
    if (h->type != (uint32_t)type || h->dev != k->dev || h->ino != k->ino || h->size != k->size || h->mtime != k->mtime || h->nsec != k->nsec) return false;
    if (h->head != k->head || h->tail != k->tail || h->count > ARC_IDX_MAX_ITEMS || h->names_len >= UINT32_MAX) return false;
    uint64_t items = (uint64_t)h->count * sizeof(ArcItem);
    if (n - sizeof *h != items + h->names_len) return false;
    return h->payload_crc == crc_of(buf + sizeof *h, (size_t)(n - sizeof *h));
}

/* the length of the NUL-terminated string at off of the arena, or -1 when off is outside or no NUL follows */
static int64_t arena_str(const char *names, uint64_t len, uint32_t off)
{
    if (off >= len) return -1;
    for (uint64_t i = off; i < len; i++)
        if (!names[i]) return (int64_t)(i - off);
    return -1;
}

/* the members of the cache added to x again, in their order, then sorted: true, or false with x emptied */
static bool replay(const uint8_t *buf, const CacheHdr *h, ArcIndex *x)
{
    const char *names = (const char *)buf + sizeof *h + (uint64_t)h->count * sizeof(ArcItem);
    bool ok = true;
    for (uint32_t i = 0; ok && i < h->count; i++) {
        ArcItem it;
        mem_copy(&it, buf + sizeof *h + (uint64_t)i * sizeof(ArcItem), sizeof it);
        int64_t nl = arena_str(names, h->names_len, it.name_off);
        int64_t ll = it.link_off == UINT32_MAX ? 0 : arena_str(names, h->names_len, it.link_off);
        ok = nl > 0 && ll >= 0 && arc_idx_add(x, names + it.name_off, (size_t)nl, it.link_off == UINT32_MAX ? nullptr : names + it.link_off, (size_t)ll, &it) == 0
             && x->count == i + 1;                                         /* a name that normalises to nothing was never stored */
    }
    if (ok && arc_idx_finish(x) == 0) return true;
    arc_idx_free(x);
    arc_idx_init(x);
    return false;
}

int arc_cache_load(const char *path, int type, ArcSource *s, ArcIndex *x, ArcParseInfo *info)
{
    if (type <= 0 || !arc_decoder_of(type)) return 0;
    ArcCacheKey k;
    CacheHdr h;
    void *m;
    uint64_t mlen;
    int r = arc_cache_key(path, &k, &m, &mlen);
    if (r) return r;
    uint8_t *buf = nullptr;
    uint64_t n = read_slot(&k, &buf);
    bool hit = n && header_ok(buf, n, &k, type, &h) && replay(buf, &h, x);
    mem_free(buf);
    if (!hit) {
        os_munmap(m, (size_t)mlen);
        return 0;
    }
    mem_zero(s, sizeof *s);
    s->map = m;
    s->map_len = mlen;
    s->len = h.ulen;
    s->type = type;
    s->lazy_max = arc_lazy_budget(type);
    arc_points_load(&k, type, s);                                         /* the access points the first open left, if they still match */
    mem_zero(info, sizeof *info);
    info->damaged = h.damaged;
    info->skipped = h.skipped;
    info->unsupported = h.unsupported;
    info->encrypted = h.encrypted;
    info->overlap = h.overlap;
    info->comment_len = h.comment_len;
    info->end = h.end;
    info->comment_off = h.comment_off;
    return 1;
}

int arc_points_codec(int type)
{
    return type == ARC_TGZ || type == ARC_GZ ? ARC_PTS_GZIP : type == ARC_TXZ || type == ARC_XZ ? ARC_PTS_XZ : type == ARC_TBZ || type == ARC_BZ ? ARC_PTS_BZIP2
         : type == ARC_TZST || type == ARC_ZST ? ARC_PTS_ZSTD : 0;
}

/* the header matches the archive and the table is sound for a file of fsize bytes */
static bool points_ok(const ArcPtsHdr *h, const ArcPoint *pt, const ArcCacheKey *k, const ArcSource *s, uint64_t fsize)
{
    if (h->table_crc != crc_of(pt, (size_t)h->count * sizeof(ArcPoint))) return false;
    uint64_t last = 0, end = sizeof *h + (uint64_t)h->count * sizeof(ArcPoint);
    for (uint32_t i = 0; i < h->count; i++) {
        const ArcPoint *p = &pt[i];
        if (p->out <= last || p->out > s->len || p->in_bit / 8 >= (uint64_t)k->size || p->wlen > 32768 || p->wlen > p->out) return false;
        if ((h->codec == ARC_PTS_GZIP) != (p->wlen > 0)) return false;     /* only DEFLATE points carry history */
        if (p->win_off < end || p->win_off > fsize || p->wlen > fsize - p->win_off) return false;
        last = p->out;
    }
    return true;
}

void arc_points_load(const ArcCacheKey *k, int type, ArcSource *s)
{
    char path[PATH_MAX];
    int codec = arc_points_codec(type);
    if (!codec || !arc_cache_path(k, ".cpt", path, false)) return;
    intptr_t fd = os_openat(AT_FDCWD, path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0);
    if (os_is_err(fd)) return;
    ArcPtsHdr h;
    FileStat st;
    ArcPoint *pt = nullptr;
    bool ok = os_fstat((int)fd, &st) == 0 && (st.mode & S_IFMT) == S_IFREG && sys_read_retry((int)fd, &h, sizeof h) == (intptr_t)sizeof h;
    ok = ok && !os_mem_cmp_fast(h.magic, ARC_PTS_MAGIC, sizeof h.magic) && h.version == ARC_PTS_VERSION && h.header_crc == crc_of(&h, offsetof(ArcPtsHdr, header_crc));
    ok = ok && h.codec == (uint32_t)codec;
    ok = ok && h.dev == k->dev && h.ino == k->ino && h.size == k->size && h.mtime == k->mtime && h.nsec == k->nsec && h.head == k->head && h.tail == k->tail;
    ok = ok && h.count && h.count <= ARC_POINTS_MAX && (pt = mem_alloc(h.count * sizeof(ArcPoint))) != nullptr;
    ok = ok && sys_read_retry((int)fd, pt, h.count * sizeof(ArcPoint)) == (intptr_t)(h.count * sizeof(ArcPoint));
    if (!ok || !points_ok(&h, pt, k, s, (uint64_t)st.size)) {
        mem_free(pt);
        (void)os_close((int)fd);                                          /* fault-checked: read-only */
        return;
    }
    s->points = pt;
    s->npoints = h.count;
    s->points_fd = (int)fd;
}

bool arc_cache_writable(const char *path)
{
    ArcCacheKey k;
    void *m;
    uint64_t len;
    char probe[PATH_MAX];
    if (arc_cache_key(path, &k, &m, &len)) return false;
    os_munmap(m, (size_t)len);
    if (!arc_cache_path(&k, ".probe", probe, true)) return false;
    (void)os_unlinkat(AT_FDCWD, probe, 0);                                /* fault-checked: a stray probe */
    intptr_t fd = os_openat(AT_FDCWD, probe, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (os_is_err(fd)) return false;
    (void)os_close((int)fd);                                              /* fault-checked: empty, removed next */
    return os_unlinkat(AT_FDCWD, probe, 0) == 0;
}
