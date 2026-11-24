/* src/fs/arc_ar.c - the parser of ar archives (.a, .ar, .deb; freestanding C23): members in place, listed like a tar's.
 *
 * An archive is "!<arch>\n" and members of a 60-byte header (name 16, mtime 12, uid 6, gid 6, mode 8 octal, size 10, "`\n") plus the data,
 * padded to an even offset. The names of both dialects are read: GNU ("name/", "//" holds the long names and "/N" points into it) and BSD
 * ("#1/N": the name is the first N bytes of the data). The symbol tables of every dialect ("/", "//", "/SYM64/", "__.SYMDEF*") are no members.
 * A .deb is an ar archive (debian-binary, control.tar.*, data.tar.*): nothing differs for it here. Thin archives keep their members
 * elsewhere: -EOPNOTSUPP. Input is untrusted: every length is compared with what remains, a size past the end clamps and flags the member.
 * The first header failing means "not an ar" (-EINVAL), a later one ends the parse with `damaged` set and the members before it kept. */
#include "duop_arcparse.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"

#define AR_MAGIC "!<arch>\n"
#define AR_HDR 60u

typedef struct {                    /* the "//" member: the long names, one per line ("name/\n") */
    const uint8_t *tab;
    uint64_t len;
} NameTab;

/* a decimal or octal number of base 10 / 8 in a header field, blanks around; false for another byte, an empty field or a value beyond 2^63 */
static bool field_num(const uint8_t *p, unsigned n, unsigned base, uint64_t *out)
{
    unsigned i = 0, e = n;
    while (i < n && p[i] == ' ') i++;
    while (e > i && p[e - 1] == ' ') e--;
    if (i == e) return false;
    uint64_t v = 0;
    for (; i < e; i++) {
        if (p[i] < '0' || p[i] >= '0' + base || v > (UINT64_MAX >> 1) / base) return false;
        v = v * base + (uint64_t)(p[i] - '0');
    }
    *out = v;
    return true;
}

static bool blank_from(const uint8_t *h, unsigned from)
{
    for (unsigned i = from; i < 16; i++)
        if (h[i] != ' ') return false;
    return true;
}

/* the symbol tables: "/" and "/SYM64/" (GNU, Windows), "__.SYMDEF..." as a short name (BSD) */
static bool is_symtab(const uint8_t *h)
{
    return (h[0] == '/' && blank_from(h, 1)) || (!__builtin_memcmp(h, "/SYM64/", 7) && blank_from(h, 7)) || !__builtin_memcmp(h, "__.SYMDEF", 9);
}

static bool is_table(const uint8_t *h) { return h[0] == '/' && h[1] == '/' && blank_from(h, 2); }

/* the name "/N" refers to: a line of the "//" table, its "/" ended; false when the table lacks it */
static bool table_name(const NameTab *t, uint64_t at, const uint8_t **nm, size_t *nl)
{
    if (at >= t->len) return false;
    const uint8_t *tab = t->tab + at;
    uint64_t tab_len = t->len - at, e = 0;
    while (e < tab_len && tab[e] != '\n') e++;
    if (e && tab[e - 1] == '/') e--;
    *nm = tab;
    *nl = e;
    return true;
}

/* the name in the 16-byte field of a plain header: up to the first '/', else without the blanks behind it */
static void short_name(const uint8_t *h, const uint8_t **nm, size_t *nl)
{
    size_t n;
    for (n = 0; n < 16 && h[n] != '/'; n++) {}
    if (n == 16)
        while (n && h[n - 1] == ' ') n--;
    *nm = h;
    *nl = n;
}

typedef struct {
    ArcIndex *x;
    ArcParseInfo *info;
    NameTab tab;
} ArP;

/* one member: its name (GNU, BSD or short), data and attributes into the index; 0, or the fatal -ENOMEM / -EFBIG */
static int ar_member(ArP *p, const uint8_t *h, const uint8_t *data, uint64_t doff, uint64_t size, bool torn)
{
    const uint8_t *nm;
    size_t nl;
    uint64_t nl_bsd = 0, v;
    if (is_table(h)) {
        if (!p->tab.tab) p->tab = (NameTab){data, size};
        return 0;
    }
    if (is_symtab(h)) return 0;
    if (!__builtin_memcmp(h, "#1/", 3)) {
        if (!field_num(h + 3, 13, 10, &nl_bsd) || nl_bsd > size) {
            p->info->damaged = 1;
            return 0;
        }
        nm = data;
        nl = (size_t)nl_bsd;
        while (nl && nm[nl - 1] == 0) nl--;
        size -= nl_bsd;
        if (nl >= 9 && !__builtin_memcmp(nm, "__.SYMDEF", 9)) return 0;
    } else if (h[0] == '/' && h[1] >= '0' && h[1] <= '9') {
        if (!field_num(h + 1, 15, 10, &v) || !table_name(&p->tab, v, &nm, &nl)) {
            p->info->skipped++;                                                 /* a reference to a table that is not there */
            return 0;
        }
    } else {
        short_name(h, &nm, &nl);
    }
    ArcItem pr = {0};
    pr.off = doff + nl_bsd;
    pr.size = pr.comp_size = size;
    if (torn) pr.flags |= ARC_F_TRUNCATED;
    pr.mtime = field_num(h + 16, 12, 10, &v) ? (int64_t)v : 0;
    pr.mode = field_num(h + 40, 8, 8, &v) ? (uint32_t)(v & 07777) : 0;
    int r = arc_idx_add(p->x, (const char *)nm, nl, nullptr, 0, &pr);
    if (r == -ENOMEM || r == -EFBIG) return r;
    if (r || !nl) p->info->skipped++;
    return 0;
}

int arc_ar_parse(ArcIndex *x, const uint8_t *data, uint64_t len, ArcParseInfo *info)
{
    mem_zero(info, sizeof *info);
    if (len < 8) return -EINVAL;
    if (!__builtin_memcmp(data, "!<thin>\n", 8)) return -EOPNOTSUPP;
    if (__builtin_memcmp(data, AR_MAGIC, 8)) return -EINVAL;
    ArP p = {x, info, {nullptr, 0}};
    uint64_t off = 8;
    for (bool first = true; off != len; first = false) {
        uint64_t size;
        const uint8_t *h = data + off;
        if (len - off < AR_HDR || h[58] != '`' || h[59] != '\n' || !field_num(h + 48, 10, 10, &size)) {
            if (first) return -EINVAL;
            info->damaged = 1;
            break;
        }
        uint64_t doff = off + AR_HDR, avail = len - doff;
        bool torn = size > avail;
        if (torn) {
            size = avail;
            info->damaged = 1;
        }
        int r = ar_member(&p, h, data + doff, doff, size, torn);
        if (r) return r;
        off = doff + size;
        if ((size & 1) && off < len) off++;                                      /* the padding byte */
    }
    info->end = off;
    return 0;
}

/* a file that begins like an archive: the magic and, when anything follows, a plausible first header (detection reads only the head) */
bool arc_ar_plausible(const uint8_t *h, size_t n)
{
    if (n < 8 || __builtin_memcmp(h, AR_MAGIC, 8)) return false;
    return n == 8 || (n >= 8 + AR_HDR && h[8 + 58] == '`' && h[8 + 59] == '\n');
}
