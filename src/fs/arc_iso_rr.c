/* src/fs/arc_iso_rr.c - the Rock Ridge (SUSP) entries of an ISO 9660 directory record (freestanding C23): the real name (NM), the permissions and type (PX), the symlink
 * target (SL), the modification time (TF), relocated folders (CL / RE) and the continuation areas (CE) the entries spill into. Untrusted: every entry is bounds-checked, a
 * continuation chain is cut after a few hops, names and targets longer than ISO_NAME_MAX are flagged. */
#include "duop_arciso_int.h"
#include "duop_pal.h"

#define CE_HOPS 8

static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

bool iso_rr_has_sp(const uint8_t *su, size_t n, unsigned *skip)
{
    if (n < 7 || su[0] != 'S' || su[1] != 'P' || su[2] != 7 || su[3] != 1 || su[4] != 0xBE || su[5] != 0xEF) return false;
    *skip = su[6];
    return true;
}

static void add_name(IsoRr *rr, const uint8_t *p, size_t n)
{
    if (rr->name_len + n >= ISO_NAME_MAX) {
        rr->too_long = true;
        return;
    }
    __builtin_memcpy(rr->name + rr->name_len, p, n);
    rr->name_len += n;
    rr->name[rr->name_len] = 0;
}

/* NM: flags (1 continues, 2 "." and 4 ".." are no names), then a piece of the name */
static void entry_nm(IsoRr *rr, const uint8_t *e, size_t len)
{
    if (len < 5 || (e[4] & 6)) return;
    rr->has_name = true;
    add_name(rr, e + 5, len - 5);
}

static void link_put(IsoRr *rr, const char *s, size_t n)
{
    if (rr->link_len + n >= ISO_NAME_MAX) {
        rr->too_long = true;
        return;
    }
    __builtin_memcpy(rr->link + rr->link_len, s, n);
    rr->link_len += n;
    rr->link[rr->link_len] = 0;
}

/* SL: components (flags, length, bytes): "." / ".." / "/" and names, joined by "/" */
static void entry_sl(IsoRr *rr, const uint8_t *e, size_t len)
{
    rr->has_link = true;
    for (size_t i = 5; i + 2 <= len;) {
        uint8_t f = e[i], l = e[i + 1];
        if (i + 2 + l > len) return;
        if (!rr->link_cont && rr->link_len && rr->link[rr->link_len - 1] != '/') link_put(rr, "/", 1);     /* a component that does not continue the last one */
        if (f & 8) link_put(rr, "/", 1);
        else if (f & 4) link_put(rr, "..", 2);
        else if (f & 2) link_put(rr, ".", 1);
        else link_put(rr, (const char *)e + i + 2, l);
        rr->link_cont = f & 1;
        i += 2 + (size_t)l;
    }
}

/* TF: the modification time (flag bit 1), in the 7-byte form; the entries before it are in the order of the flags */
static void entry_tf(IsoRr *rr, const uint8_t *e, size_t len)
{
    if (len < 5 || (e[4] & 0x80) || !(e[4] & 2)) return;
    size_t skip = (size_t)(e[4] & 1) * 7;
    if (5 + skip + 7 > len) return;
    rr->mtime = iso_date7(e + 5 + skip);
    rr->has_time = true;
}

typedef struct { uint64_t lba, off, len; bool has; } Ce;

static void scan_area(const uint8_t *su, size_t n, IsoRr *rr, Ce *ce)
{
    for (size_t i = 0; i + 4 <= n;) {
        const uint8_t *e = su + i;
        size_t len = e[2];
        if (len < 4 || len > n - i) return;
        if (e[0] == 'N' && e[1] == 'M') entry_nm(rr, e, len);
        else if (e[0] == 'S' && e[1] == 'L') entry_sl(rr, e, len);
        else if (e[0] == 'T' && e[1] == 'F') entry_tf(rr, e, len);
        else if (e[0] == 'P' && e[1] == 'X' && len >= 12) {
            rr->mode = le32(e + 4);
            rr->has_mode = true;
        } else if (e[0] == 'C' && e[1] == 'L' && len >= 12) {
            rr->cl_lba = le32(e + 4);
            rr->has_cl = true;
        } else if (e[0] == 'R' && e[1] == 'E') rr->has_re = true;
        else if (e[0] == 'C' && e[1] == 'E' && len >= 28) *ce = (Ce){le32(e + 4), le32(e + 12), le32(e + 20), true};
        else if (e[0] == 'S' && e[1] == 'T') return;
        i += len;
    }
}

void iso_rr_scan(const uint8_t *data, uint64_t len, uint64_t bs, const uint8_t *su, size_t n, IsoRr *rr)
{
    Ce ce = {0, 0, 0, false};
    scan_area(su, n, rr, &ce);
    for (int hop = 0; ce.has && hop < CE_HOPS; hop++) {
        uint64_t at = ce.lba * bs + ce.off;                                                    /* lba < 2^32 and bs < 2^13: no wrap */
        if (ce.lba >= len / bs || at > len || ce.len > len - at) return;
        Ce next = {0, 0, 0, false};
        scan_area(data + at, (size_t)ce.len, rr, &next);
        ce = next;
    }
}
