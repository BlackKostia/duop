/* src/fs/arc_cpio.c - the cpio parser of the archive layer (freestanding C23): .cpio files, the payload of an rpm, an initramfs. Members in place.
 *
 * The header formats are arc_cpio_hdr.c's. Here: the member walk, names (up to the NUL inside the name field), symlink targets (the data of the member), folders
 * and special files, "TRAILER!!!" and what follows it - zero padding and another archive (an initramfs is several), anything else ignored, a compressed part
 * counted as unsupported. A hard-link group (newc: every link but the last has no data) is listed as members that all have the data of the last link; a group
 * whose data never comes is a set of empty files. Input is untrusted: sizes clamp to the data present and flag the member, the first header failing is "not a cpio"
 * (-EINVAL) and a later one ends the parse with `damaged` set. */
#include "duop_arccpio_int.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"

#define PEND_MAX 1024u              /* hard links waiting for the member that holds their data */

typedef struct {
    const uint8_t *name;
    size_t nl;
    uint64_t dev, ino;
    ArcItem proto;
} Pend;

typedef struct {
    ArcIndex *x;
    ArcParseInfo *info;
    Pend *pend;
    uint32_t npend;
} CpP;

static int add_item(CpP *p, const uint8_t *name, size_t nl, const uint8_t *link, size_t ll, const ArcItem *proto)
{
    int r = arc_idx_add(p->x, (const char *)name, nl, (const char *)link, ll, proto);
    if (r == -ENOMEM || r == -EFBIG) return r;
    if (r) p->info->skipped++;
    return 0;
}

/* the links of group (dev, ino) that waited get the data at off (size bytes): all of them when !match (the end: no member held the data) */
static int release(CpP *p, bool match, uint64_t dev, uint64_t ino, uint64_t off, uint64_t size)
{
    uint32_t keep = 0;
    for (uint32_t i = 0; i < p->npend; i++) {
        Pend *e = &p->pend[i];
        if (match && (e->dev != dev || e->ino != ino)) {
            p->pend[keep++] = *e;
            continue;
        }
        e->proto.off = off;
        e->proto.size = e->proto.comp_size = size;
        int r = add_item(p, e->name, e->nl, nullptr, 0, &e->proto);
        if (r) return r;
    }
    p->npend = keep;
    return 0;
}

static bool compressed_start(const uint8_t *h, uint64_t n)
{
    return (n >= 3 && h[0] == 0x1F && h[1] == 0x8B && h[2] == 8) || (n >= 6 && !__builtin_memcmp(h, "\xFD" "7zXZ", 6)) || (n >= 4 && !__builtin_memcmp(h, "\x28\xB5\x2F\xFD", 4)) ||
           (n >= 3 && !__builtin_memcmp(h, "BZh", 3)) || (n >= 4 && !__builtin_memcmp(h, "\x04\x22\x4D\x18", 4));
}

/* waits for the member that holds the data of a link with none: false when the table is full or cannot be had */
static bool park(CpP *p, const uint8_t *name, size_t nl, const CpioHdr *c, const ArcItem *proto)
{
    if (!p->pend) p->pend = mem_alloc(PEND_MAX * sizeof *p->pend);
    if (!p->pend || p->npend == PEND_MAX) return false;
    p->pend[p->npend++] = (Pend){name, nl, c->dev, c->ino, *proto};
    return true;
}

/* one member behind its header (name already checked): its item, or a parked link; 0 or the fatal error */
static int member(CpP *p, const uint8_t *data, uint64_t doff, uint64_t size, bool torn, const uint8_t *name, size_t nl, const CpioHdr *c)
{
    uint32_t type = c->mode & 0170000;
    ArcItem pr = {0};
    pr.off = doff;
    pr.size = pr.comp_size = size;
    pr.mtime = c->mtime;
    pr.mode = c->mode & 07777;
    if (torn) pr.flags |= ARC_F_TRUNCATED;
    const uint8_t *link = nullptr;
    size_t ll = 0;
    if (type == 040000) {
        pr.flags |= ARC_F_DIR;
        pr.size = pr.comp_size = 0;
    } else if (type == 0120000) {
        pr.flags |= ARC_F_SYMLINK;
        link = data + doff;
        while (ll < size && link[ll]) ll++;
        pr.size = pr.comp_size = 0;
    } else if (type != 0100000) {
        pr.flags |= ARC_F_SPECIAL;
        pr.size = pr.comp_size = 0;
    } else if (c->nlink > 1 && !size && park(p, name, nl, c, &pr)) {
        return 0;
    }
    int r = add_item(p, name, nl, link, ll, &pr);
    if (!r && type == 0100000 && size && p->npend) r = release(p, true, c->dev, c->ino, doff, size);
    return r;
}

/* the member whose header is at data + off: its name and data offsets checked; `next` is where the next header starts. 0, ONE_END (the trailer), ONE_DAMAGED, or a fatal -errno */
enum { ONE_END = 1, ONE_DAMAGED = 2 };
static int one(CpP *p, const uint8_t *data, uint64_t len, uint64_t off, uint64_t base, const CpioHdr *c, uint64_t *next)
{
    uint64_t nm_off = off + c->hdr;
    if (c->namesize > len - nm_off) return ONE_DAMAGED;
    const uint8_t *nm = data + nm_off;
    size_t nl = 0;
    while (nl < c->namesize && nm[nl]) nl++;
    if (nl == c->namesize) return ONE_DAMAGED;                                /* no NUL: the name is cut or forged */
    uint64_t doff = nm_off + c->namesize;
    doff += (c->align - (doff - base) % c->align) % c->align;
    if (doff > len) return ONE_DAMAGED;
    uint64_t avail = len - doff, size = c->filesize;
    bool torn = size > avail;
    if (torn) {
        size = avail;
        p->info->damaged = 1;
    }
    *next = doff + size;
    *next += (c->align - (*next - base) % c->align) % c->align;
    if (*next > len) *next = len;
    if (nl == 10 && !__builtin_memcmp(nm, "TRAILER!!!", 10)) return ONE_END;
    return member(p, data, doff, size, torn, nm, nl, c);
}

int arc_cpio_parse(ArcIndex *x, const uint8_t *data, uint64_t len, ArcParseInfo *info)
{
    mem_zero(info, sizeof *info);
    if (!len) return -EINVAL;
    CpP p = {x, info, nullptr, 0};
    uint64_t off = 0, base = 0;
    bool first = true, between = false;
    int rc = 0;
    while (off < len) {
        if (between) {                                                        /* zero padding behind a trailer, then maybe another archive */
            while (off < len && !data[off]) off++;
            if (off == len) break;
            base = off;
        }
        CpioHdr c;
        int hr = arc_cpio_header(data + off, len - off, &c);
        if (hr) {
            if (first) rc = hr;
            else if (hr == -EOPNOTSUPP || (between && compressed_start(data + off, len - off))) info->unsupported++;
            else if (!between) info->damaged = 1;                             /* junk behind the end of an archive is ignored */
            break;
        }
        uint64_t next = len;
        int r = one(&p, data, len, off, base, &c, &next);
        if (r < 0) {
            rc = r;
            break;
        }
        if (r == ONE_DAMAGED) {
            info->damaged = 1;
            break;
        }
        first = false;
        between = r == ONE_END;
        off = next;
    }
    if (!rc) rc = release(&p, false, 0, 0, 0, 0);                             /* links whose data never came: empty files */
    mem_free(p.pend);
    info->end = off;
    return rc;
}
