/* Freestanding harness for the archive parsers (src/fs/arc_tar.c, arc_zip.c). Script on stdin:
 *   S <path>   (WITH_7Z) a .7z: arc_7z_decode, then arc_7z_index; each line ends with " data=<CRC-32 of the member's decoded bytes>"
 *   D <n>      (WITH_ISO) at most n folders per ISO image (g_iso_dirs_max)
 *   T <path>   parse a tar with arc_tar_parse          Z <path>   parse a zip with arc_zip_parse          A <path>   an ar with arc_ar_parse          C <path>   a cpio with arc_cpio_parse          I <path>   an ISO 9660 image with arc_iso_parse          O <path>   a tar with arc_tar_parse + arc_oci_mark (layer whiteouts)
 * The file is copied to the END of a mapping with a PROT_NONE page on both sides, so a read before or behind it faults; the parser runs
 * under the fault guard. Output: "<kind> rc=<r> n=<unique> dmg=<damaged> skip=<skipped> uns=<unsupported> enc=<encrypted> ov=<overlap>" or "<kind> fault",
 * then one line per distinct name in order: "<hexname> <flags> <size> <comp_size> <off> <mtime> <mode> <method> <crc> <hexlink|->". */
#include "script_cli.h"
#include "duop_arcidx.h"
#include "duop_arcparse.h"
#include "duop_pal.h"

static void put_hex(const char *s)
{
    for (; *s; s++) {
        char t[3] = {"0123456789abcdef"[(uint8_t)*s >> 4], "0123456789abcdef"[(uint8_t)*s & 15], 0};
        sc_put(t);
    }
}

static void dump(const ArcIndex *x)
{
    for (uint32_t i = 0; i < x->unique; i++) {
        const ArcItem *it = &x->items[x->order[i]];
        put_hex(arc_item_name(x, it));
        sc_put(" "); sc_num(it->flags); sc_put(" "); sc_num((int64_t)it->size); sc_put(" "); sc_num((int64_t)it->comp_size);
        sc_put(" "); sc_num((int64_t)it->off); sc_put(" "); sc_num(it->mtime); sc_put(" "); sc_num(it->mode);
        sc_put(" "); sc_num(it->method); sc_put(" "); sc_num(it->crc32); sc_put(" ");
        const char *l = arc_item_link(x, it);
        if (l) put_hex(l); else sc_put("-");
        sc_put("\n");
    }
}

static intptr_t do_parse(char kind, ArcIndex *x, const uint8_t *d, size_t n, ArcParseInfo *info)
{
#ifdef WITH_TAR
    if (kind == 'T') return arc_tar_parse(x, d, n, info);
#endif
#ifdef WITH_ZIP
    if (kind == 'Z') return arc_zip_parse(x, d, n, info);
#endif
#ifdef WITH_ISO
    if (kind == 'I') return arc_iso_parse(x, d, n, info);
#endif
#ifdef WITH_OCI
    if (kind == 'O') {
        intptr_t r = arc_tar_parse(x, d, n, info);
        if (r == 0) arc_oci_mark(x);
        return r;
    }
#endif
#ifdef WITH_CPIO
    if (kind == 'C') return arc_cpio_parse(x, d, n, info);
#endif
#ifdef WITH_AR
    if (kind == 'A') return arc_ar_parse(x, d, n, info);
#endif
    (void)kind; (void)x; (void)d; (void)n; (void)info;
    return -EOPNOTSUPP;
}

#ifdef WITH_7Z
#include "duop_hash.h"
#include "duop_oop.h"
/* S <path>: a .7z - every decodable folder through arc_7z_decode into a growing buffer, then arc_7z_index over the archive and that data.
 * Output: "S rc=<index rc> dec=<decode rc> len=<decoded bytes> n= dmg= skip= uns= enc= ov=", then the dump with, per line, " data=<crc32 of the
 * member's bytes in the decoded data, or ->" appended */
typedef struct Grow { uint8_t *p; uint64_t n, cap; } Grow;
static intptr_t grow_write(void *ctx, const uint8_t *buf, size_t len)
{
    Grow *g = ctx;
    if (g->n + len > g->cap) {
        uint64_t cap = g->cap ? g->cap * 2 : 65536;
        while (cap < g->n + len) cap *= 2;
        uint8_t *q = mem_realloc(g->p, (size_t)cap);
        if (!q) return -ENOMEM;
        g->p = q;
        g->cap = cap;
    }
    __builtin_memcpy(g->p + g->n, buf, len);
    g->n += len;
    return 0;
}

static void parse_7z(const uint8_t *d, size_t n)
{
    static ArcIndex x;
    arc_idx_init(&x);
    ArcParseInfo info = {0};
    Grow g = {nullptr, 0, 0};
    CodecSink sink = {grow_write, &g};
    CodecResult res;
    volatile intptr_t drc = 0, rc = 0;
    TryFrame f;
    if (os_try_begin(&f) == 0) {
        drc = arc_7z_decode(d, n, 1ull << 32, &sink, &res);
        rc = arc_7z_index(&x, d, n, g.p, g.n, &info);
        os_try_end(&f);
    } else {
        sc_put("S fault\n");
        arc_idx_free(&x);
        mem_free(g.p);
        return;
    }
    (void)arc_idx_finish(&x);
    sc_put("S rc="); sc_num(rc); sc_put(" dec="); sc_num(drc); sc_put(" len="); sc_num((int64_t)g.n); sc_put(" n="); sc_num(x.unique);
    sc_put(" dmg="); sc_num(info.damaged); sc_put(" skip="); sc_num(info.skipped); sc_put(" uns="); sc_num(info.unsupported);
    sc_put(" enc="); sc_num(info.encrypted); sc_put(" ov=0\n");
    for (uint32_t i = 0; i < x.unique; i++) {
        const ArcItem *it = &x.items[x.order[i]];
        put_hex(arc_item_name(&x, it));
        sc_put(" "); sc_num(it->flags); sc_put(" "); sc_num((int64_t)it->size); sc_put(" "); sc_num((int64_t)it->comp_size);
        sc_put(" "); sc_num((int64_t)it->off); sc_put(" "); sc_num(it->mtime); sc_put(" "); sc_num(it->mode);
        sc_put(" "); sc_num(it->method); sc_put(" "); sc_num(it->crc32); sc_put(" ");
        const char *l = arc_item_link(&x, it);
        if (l) put_hex(l); else sc_put("-");
        sc_put(" data=");
        if (it->off <= g.n && it->size <= g.n - it->off && !(it->flags & ARC_F_DIR)) sc_num(~crc32_update(0xFFFFFFFFu, g.p + it->off, (size_t)it->size));
        else sc_put("-");
        sc_put("\n");
    }
    arc_idx_free(&x);
    mem_free(g.p);
}
#endif

static void parse_file(char kind, const char *path)
{
    intptr_t fd = os_openat(AT_FDCWD, path, O_RDONLY | O_CLOEXEC, 0);
    FileStat st;
    if (os_is_err(fd) || os_fstat((int)fd, &st) < 0) { sc_put("open failed\n"); return; }
    size_t len = (size_t)st.size, total = (len + 4095) & ~(size_t)4095;
    intptr_t m = os_mmap(nullptr, total + 8192, PROT_RW, MAP_PRIVATE_ANON, -1, 0);
    if (os_is_err(m) || os_is_err(os_mmap((void *)m, 4096, 0, MAP_PRIVATE_ANON | MAP_FIXED, -1, 0)) ||
        os_is_err(os_mmap((void *)(m + 4096 + (intptr_t)total), 4096, 0, MAP_PRIVATE_ANON | MAP_FIXED, -1, 0))) { sc_put("map failed\n"); return; }
    uint8_t *data = (uint8_t *)m + 4096 + total - len;
    for (size_t got = 0; got < len;) {
        intptr_t r = os_read((int)fd, data + got, len - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    (void)os_close((int)fd);
#ifdef WITH_7Z
    if (kind == 'S') {
        parse_7z(data, len);
        (void)os_munmap_raw((void *)m, total + 8192);
        return;
    }
#endif
    static ArcIndex x;
    arc_idx_init(&x);
    ArcParseInfo info = {0};
    volatile intptr_t rc = 0;
    TryFrame f;
    if (os_try_begin(&f) == 0) {
        rc = do_parse(kind, &x, data, len, &info);
        os_try_end(&f);
    } else {
        char fl[2] = {kind, 0};
        sc_put(fl); sc_put(" fault\n");
        arc_idx_free(&x);
        (void)os_munmap_raw((void *)m, total + 8192);
        return;
    }
    (void)arc_idx_finish(&x);
    char head[2] = {kind, 0};
    sc_put(head); sc_put(" rc="); sc_num(rc); sc_put(" n="); sc_num(x.unique); sc_put(" dmg="); sc_num(info.damaged);
    sc_put(" skip="); sc_num(info.skipped); sc_put(" uns="); sc_num(info.unsupported); sc_put(" enc="); sc_num(info.encrypted); sc_put(" ov="); sc_num(info.overlap);
#ifdef WITH_ISO
    if (kind == 'I') { sc_put(" pl="); sc_num(len >= 0x8008 && arc_iso_plausible(data + 0x8000, len - 0x8000)); }      /* what arc_detect asks of sector 16 */
#endif
    sc_put("\n");
    dump(&x);
    arc_idx_free(&x);
    (void)os_munmap_raw((void *)m, total + 8192);
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)envp; (void)auxv;
    char *script = sc_read_all();
    for (char *line; (line = sc_next_line(&script));)
#ifdef WITH_ISO
        if (line[0] == 'D' && line[1] == ' ') {
            uint64_t v = 0;
            (void)sc_dec(line + 2, &v);
            g_iso_dirs_max = (uint32_t)v;
        } else
#endif
        if ((line[0] == 'T' || line[0] == 'Z' || line[0] == 'A' || line[0] == 'C' || line[0] == 'O' || line[0] == 'I' || line[0] == 'S') && line[1] == ' ') parse_file(line[0], line + 2);
    sc_flush();
    return 0;
}
