/* src/fs/arc_iso.c - the ISO 9660 reader of the archive layer (freestanding C23): disc images (.iso) as a read-only archive, members in place.
 *
 * The tree is read from the primary volume descriptor; names come from Rock Ridge (NM, with PX permissions, SL symlinks, TF times, CL / RE relocated folders) when the root says
 * SP, else from the Joliet descriptor (UCS-2) when there is one, else from the plain ISO names (";1" cut). The walk is iterative: a stack of folders to read and a set of the
 * extents already seen, so a forged image whose folders point at each other costs one visit each. A file in several extents is one member when they are contiguous (xorriso
 * writes files over 4 GiB that way), unsupported otherwise. Untrusted input: every extent and record is compared with what the image holds. */
#include "duop_arciso_int.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"

#define SECTOR 2048u
#define FIRST_VD 16u
#define VD_MAX 32u

uint32_t g_iso_dirs_max = 1u << 21;

typedef struct { uint64_t lba, size; uint32_t path_off; } Frame;

typedef struct {                    /* a file written in several extents: the records seen so far */
    bool active, bad;
    uint64_t lba, total, expect;
} Multi;

typedef struct {
    ArcIndex *x;
    ArcParseInfo *info;
    const uint8_t *d;
    uint64_t len, bs;
    bool joliet, rr;
    unsigned skip;                  /* bytes of every system-use area before the Rock Ridge entries (SP) */
    Frame *st;
    size_t nst, cst;
    char *paths;                    /* the folders still to read, as "a/b/" strings; NUL first so that the root is offset 0 */
    size_t npath, cpath;
    uint32_t *seen;                 /* open-addressing set of the extents read: lba + 1, 0 = free */
    size_t nseen, cseen;
    IsoRr *rrs;                     /* scratch, kept off the stack */
    char *base, *full;
} Iso;

static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* the block starts at or behind the end of the image (a block the image ends inside is there in part); lba < 2^32 and bs <= 4096: no wrap */
static bool past(const Iso *s, uint64_t lba) { return lba * s->bs >= s->len; }

/* ---- the set of folders seen ---- */
static size_t slot(const Iso *s, uint32_t key)
{
    size_t i = (size_t)(key * 2654435761u) & (s->cseen - 1);
    while (s->seen[i] && s->seen[i] != key) i = (i + 1) & (s->cseen - 1);
    return i;
}

static int seen_grow(Iso *s)
{
    size_t ncap = s->cseen ? s->cseen * 2 : 1024;
    uint32_t *nt = mem_alloc(ncap * sizeof *nt), *old = s->seen;
    size_t ocap = s->cseen;
    if (!nt) return -ENOMEM;
    mem_zero(nt, ncap * sizeof *nt);
    s->seen = nt;
    s->cseen = ncap;
    for (size_t i = 0; i < ocap; i++)
        if (old[i]) s->seen[slot(s, old[i])] = old[i];
    mem_free(old);
    return 0;
}

/* 1 when the extent is new (now in the set), 0 when it was seen, or -ENOMEM */
static int seen_add(Iso *s, uint64_t lba)
{
    if (lba >= UINT32_MAX - 1) return 0;
    if ((s->nseen + 1) * 2 > s->cseen && seen_grow(s)) return -ENOMEM;
    size_t i = slot(s, (uint32_t)lba + 1);
    if (s->seen[i]) return 0;
    s->seen[i] = (uint32_t)lba + 1;
    s->nseen++;
    return 1;
}

/* ---- the folders still to read ---- */
static int push(Iso *s, uint64_t lba, uint64_t size, const char *path)
{
    size_t n = str_len(path) + 1;
    if (s->nst == s->cst) {
        Frame *nf = mem_realloc(s->st, (s->cst ? s->cst * 2 : 64) * sizeof *nf);
        if (!nf) return -ENOMEM;
        s->st = nf;
        s->cst = s->cst ? s->cst * 2 : 64;
    }
    if (s->npath + n > s->cpath) {
        size_t nc = (s->cpath ? s->cpath * 2 : 4096);
        while (nc < s->npath + n) nc *= 2;
        char *np = mem_realloc(s->paths, nc);
        if (!np) return -ENOMEM;
        s->paths = np;
        s->cpath = nc;
    }
    __builtin_memcpy(s->paths + s->npath, path, n);
    s->st[s->nst++] = (Frame){lba, size, (uint32_t)s->npath};
    s->npath += n;
    return 0;
}

/* ---- one directory record ---- */
static const uint8_t *system_use(const Iso *s, const uint8_t *r, size_t reclen, size_t *n)
{
    size_t at = 33 + (size_t)r[32] + !(r[32] & 1);
    if (at >= reclen) {
        *n = 0;
        return r;
    }
    *n = reclen - at;
    if (*n <= s->skip) {
        *n = 0;
        return r;
    }
    *n -= s->skip;
    return r + at + s->skip;
}

/* the name of the record: Rock Ridge, else Joliet, else plain; 0 when it has none or cannot be used */
static size_t record_name(Iso *s, const uint8_t *r, const IsoRr *rr, char *out)
{
    if (s->rr && rr->has_name) {
        if (rr->too_long || !rr->name_len) return 0;
        __builtin_memcpy(out, rr->name, rr->name_len + 1);
        return rr->name_len;
    }
    return s->joliet ? iso_name_ucs2(r + 33, r[32], out, ISO_NAME_MAX) : iso_name_plain(r + 33, r[32], out, ISO_NAME_MAX);
}

static bool bad_name(const char *n, size_t len)
{
    for (size_t i = 0; i < len; i++)
        if (n[i] == '/') return true;
    return false;
}

/* the size and extent of a relocated folder: the "." record at the start of its extent */
static bool child_extent(const Iso *s, uint64_t lba, uint64_t *size)
{
    if (past(s, lba)) return false;
    const uint8_t *r = s->d + lba * s->bs;
    if (s->len - lba * s->bs < 34 || r[0] < 34) return false;
    *size = le32(r + 10);
    return true;
}

/* the member behind a record: its item (a file, a symlink, a special file); 0 or the fatal error of the index */
static int add_file(Iso *s, const char *path, uint64_t lba, uint64_t size, int64_t mtime, const IsoRr *rr)
{
    ArcItem pr = {0};
    uint32_t type = rr->has_mode ? rr->mode & 0170000 : 0100000;
    pr.mtime = rr->has_time ? rr->mtime : mtime;
    pr.mode = rr->has_mode ? rr->mode & 07777 : 0;
    const char *link = nullptr;
    size_t ll = 0;
    if (type == 0120000 && rr->has_link) {
        pr.flags |= ARC_F_SYMLINK;
        link = rr->link;
        ll = rr->link_len;
    } else {
        if (type != 0100000 && type != 0120000) pr.flags |= ARC_F_SPECIAL;
        pr.size = pr.comp_size = pr.flags & ARC_F_SPECIAL ? 0 : size;
        if (!size) {                                                              /* an empty file's extent may be anything */
            pr.off = 0;
        } else if (past(s, lba)) {                                                /* the data lies beyond the end of the image */
            pr.off = 0;
            pr.size = pr.comp_size = 0;
            pr.flags |= ARC_F_TRUNCATED;
            s->info->damaged = 1;
        } else {
            pr.off = lba * s->bs;
            if (pr.size > s->len - pr.off) {
                pr.size = pr.comp_size = s->len - pr.off;
                pr.flags |= ARC_F_TRUNCATED;
                s->info->damaged = 1;
            }
        }
    }
    int r = arc_idx_add(s->x, path, str_len(path), link, ll, &pr);
    if (r == -ENOMEM || r == -EFBIG) return r;
    if (r) s->info->skipped++;
    return 0;
}

/* a folder: its item, and the extent to read (unless it was read through another name) */
static int add_dir(Iso *s, const char *path, uint64_t lba, uint64_t size, int64_t mtime, const IsoRr *rr)
{
    ArcItem pr = {0};
    pr.flags = ARC_F_DIR;
    pr.mtime = rr->has_time ? rr->mtime : mtime;
    pr.mode = rr->has_mode ? rr->mode & 07777 : 0;
    int r = arc_idx_add(s->x, path, str_len(path), nullptr, 0, &pr);
    if (r == -ENOMEM || r == -EFBIG) return r;
    if (r) {
        s->info->skipped++;
        return 0;
    }
    if (s->nseen >= g_iso_dirs_max) return -EFBIG;
    r = seen_add(s, lba);
    return r > 0 ? push(s, lba, size, path) : r;
}

static uint64_t blocks(const Iso *s, uint64_t n) { return (n + s->bs - 1) / s->bs; }

/* one record of the folder whose path is s->base */
static int record(Iso *s, const uint8_t *r, size_t reclen, Multi *me)
{
    if (r[32] + 33u > reclen) {
        s->info->damaged = 1;
        return 0;
    }
    if (r[32] == 1 && r[33] <= 1) return 0;                                       /* "." and ".." */
    size_t sn;
    const uint8_t *su = system_use(s, r, reclen, &sn);
    IsoRr *rr = s->rrs;
    mem_zero(rr, sizeof *rr);
    if (s->rr && sn) iso_rr_scan(s->d, s->len, s->bs, su, sn, rr);
    if (rr->has_re) return 0;                                                     /* shown where its CL placeholder stands */
    uint64_t lba = le32(r + 2), size = le32(r + 10);
    if (r[25] & 0x80 || me->active) {                                             /* a file of several extents: wait for the last */
        if (!me->active) *me = (Multi){true, false, lba, 0, lba};
        if (lba != me->expect) me->bad = true;
        me->total += size;
        me->expect = lba + blocks(s, size);
        if (r[25] & 0x80) return 0;
        lba = me->lba;
        size = me->total;
        if (me->bad) {
            s->info->unsupported++;
            me->active = false;
            return 0;
        }
        me->active = false;
    }
    size_t base = str_len(s->base);
    __builtin_memcpy(s->full, s->base, base + 1);
    size_t nl = record_name(s, r, rr, s->full + base);
    if (!nl || bad_name(s->full + base, nl) || base + nl + 2 >= PATH_MAX || (r[26] | r[27])) {      /* no usable name, too long, or interleaved (unit size / gap) */
        if (r[26] | r[27]) s->info->unsupported++;
        else s->info->skipped++;
        return 0;
    }
    int64_t mtime = iso_date7(r + 18);
    if ((r[25] & 2) || rr->has_cl) {
        uint64_t dsize = size;
        if (rr->has_cl && !child_extent(s, rr->cl_lba, &dsize)) {
            s->info->damaged = 1;
            return 0;
        }
        s->full[base + nl] = '/';
        s->full[base + nl + 1] = 0;
        return add_dir(s, s->full, rr->has_cl ? rr->cl_lba : lba, dsize, mtime, rr);
    }
    return add_file(s, s->full, lba, size, mtime, rr);
}

/* every record of one folder (an extent of f->size bytes; records never cross a sector) */
static int walk_dir(Iso *s, const Frame *f)
{
    (void)str_copy(s->base, s->paths + f->path_off, PATH_MAX);
    s->npath = f->path_off;                                                       /* the stack is LIFO: the popped folder's path was the last one */
    if (past(s, f->lba)) {
        s->info->damaged = 1;
        return 0;
    }
    uint64_t at = f->lba * s->bs, size = f->size;
    if (size > s->len - at) {
        size = s->len - at;
        s->info->damaged = 1;
    }
    const uint8_t *e = s->d + at;
    Multi me = {false, false, 0, 0, 0};
    for (uint64_t pos = 0; pos < size;) {
        uint8_t reclen = e[pos];
        if (!reclen) {                                                            /* the rest of the sector is padding */
            pos = (pos / SECTOR + 1) * SECTOR;
            continue;
        }
        if (reclen < 34 || reclen > size - pos || reclen > SECTOR - pos % SECTOR) {
            s->info->damaged = 1;
            break;
        }
        int r = record(s, e + pos, reclen, &me);
        if (r) return r;
        pos += reclen;
    }
    return 0;
}

/* the volume descriptors from sector 16: the primary one and Joliet's, NULL when there is no primary one */
static const uint8_t *find_descriptors(const uint8_t *d, uint64_t len, const uint8_t **joliet)
{
    const uint8_t *pvd = nullptr;
    *joliet = nullptr;
    for (unsigned i = FIRST_VD; i < FIRST_VD + VD_MAX && (uint64_t)(i + 1) * SECTOR <= len; i++) {
        const uint8_t *v = d + (uint64_t)i * SECTOR;
        if (__builtin_memcmp(v + 1, "CD001", 5) || v[6] != 1) break;
        if (v[0] == 255) break;
        if (v[0] == 1 && !pvd) pvd = v;
        if (v[0] == 2 && v[88] == '%' && v[89] == '/' && (v[90] == '@' || v[90] == 'C' || v[90] == 'E') && !*joliet) *joliet = v;
    }
    return pvd;
}

static void release(Iso *s)
{
    mem_free(s->st);
    mem_free(s->paths);
    mem_free(s->seen);
    mem_free(s->rrs);
    mem_free(s->base);
}

/* the root folder of a descriptor: pushes it; rr: Rock Ridge is announced by SP in the system use area of the root's own "." record */
static int start(Iso *s, const uint8_t *vd, const uint8_t *joliet)
{
    const uint8_t *root = vd + 156;
    uint64_t lba = le32(root + 2), size = le32(root + 10);
    if (past(s, lba)) return -EINVAL;
    const uint8_t *dot = s->d + lba * s->bs;
    size_t sn;
    if (dot[0] >= 34 && dot[0] <= s->len - lba * s->bs) {
        const uint8_t *su = system_use(s, dot, dot[0], &sn);
        s->rr = iso_rr_has_sp(su, sn, &s->skip);
    }
    if (!s->rr && joliet) {
        s->joliet = true;
        root = joliet + 156;
        lba = le32(root + 2);
        size = le32(root + 10);
    }
    if (seen_add(s, lba) < 0) return -ENOMEM;
    return push(s, lba, size, "");
}

int arc_iso_parse(ArcIndex *x, const uint8_t *data, uint64_t len, ArcParseInfo *info)
{
    mem_zero(info, sizeof *info);
    const uint8_t *joliet, *pvd = find_descriptors(data, len, &joliet);
    if (!pvd) return -EINVAL;
    Iso s = {0};
    s.x = x;
    s.info = info;
    s.d = data;
    s.len = len;
    s.bs = (uint64_t)pvd[128] | (uint64_t)pvd[129] << 8;
    if (s.bs < 512 || s.bs > 4096 || (s.bs & (s.bs - 1))) return -EINVAL;
    s.rrs = mem_alloc(sizeof *s.rrs);
    s.base = mem_alloc(2 * PATH_MAX + ISO_NAME_MAX);                              /* the folder's path, and the path of a member: a name of ISO_NAME_MAX bytes may follow the folder */
    if (!s.rrs || !s.base) {
        release(&s);
        return -ENOMEM;
    }
    s.full = s.base + PATH_MAX;
    int rc = start(&s, pvd, joliet);
    while (!rc && s.nst) {
        Frame f = s.st[--s.nst];
        rc = walk_dir(&s, &f);
    }
    release(&s);
    info->end = len;
    return rc;
}

bool arc_iso_plausible(const uint8_t *vd, size_t n)
{
    return n >= 8 && vd[0] == 1 && !__builtin_memcmp(vd + 1, "CD001", 5) && vd[6] == 1;
}
