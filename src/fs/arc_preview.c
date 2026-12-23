/* src/fs/arc_preview.c - the text the F9 preview pane shows for an archive file (freestanding C23).
 *
 * It runs in the preview helper process (preview_helper.c), so the UI never waits for it and a hung or slow one is replaced after
 * PV_STUCK_MS. The kind is decided by contents (arc_detect.c); a zip or an uncompressed tar is only mapped and indexed (no data is
 * decompressed), a compressed tar or single file is unpacked for at most PV_UNPACK_MAX bytes - the listing of a bigger one is the
 * listing of its beginning and says so. The text is: one info line (kind, files, folders, packed -> unpacked and the ratio), a line of
 * facts (zip methods, encrypted members, damage), the zip comment, then the members in name order with their sizes. Names come from
 * an untrusted archive: control bytes are replaced, so no escape sequence or line break reaches the pane. */
#include "duop_arcvfs.h"
#include "duop_pal.h"
#include "duop_preview.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_tui.h"
#include "i18n_slots.h"

#define PV_UNPACK_MAX (8u << 20)             /* what a compressed archive may unpack to for its preview */
#define PV_NAME_MAX 240                      /* longer names are cut */
#define PV_COMMENT_MAX 240
#define PV_TAIL 48                           /* room kept for the "more entries" line */

typedef struct {
    char *p;
    int cap, len;
    bool full;
} Out;

static void put_n(Out *o, const char *s, size_t n)
{
    if ((size_t)(o->cap - o->len) < n) {
        o->full = true;
        return;
    }
    __builtin_memcpy(o->p + o->len, s, n);
    o->len += (int)n;
}

static void put(Out *o, const char *s) { put_n(o, s, str_len(s)); }

static void put_dec(Out *o, uint64_t v)
{
    char t[24];
    put_n(o, t, u64_to_dec(v, t));
}

/* bytes of an untrusted name: control bytes become '?', at most max of them */
static void put_name(Out *o, const char *s, size_t max)
{
    size_t n = str_len(s);
    for (size_t i = 0; i < n && i < max; i++) {
        char c = (uint8_t)s[i] < 0x20 || s[i] == 0x7F ? '?' : s[i];
        put_n(o, &c, 1);
    }
    if (n > max) put(o, "…");
}

static void put_size(Out *o, uint64_t v, int width)
{
    char t[24];
    size_t n = format_size((int64_t)(v > (uint64_t)INT64_MAX ? (uint64_t)INT64_MAX : v), t);
    for (size_t i = n; i < (size_t)width; i++) put_n(o, " ", 1);
    put_n(o, t, n);
}

/* the format as the info line names it: an ar archive that holds debian-binary is a .deb */
static const char *kind_name(int type, const ArcIndex *x)
{
    switch (type) {
    case ARC_TAR: return "TAR";
    case ARC_TGZ: return "TAR.GZ";
    case ARC_ZIP: return "ZIP";
    case ARC_GZ: return "GZIP";
    case ARC_TZST: return "TAR.ZST";
    case ARC_ZST: return "ZSTD";
    case ARC_TXZ: return "TAR.XZ";
    case ARC_XZ: return "XZ";
    case ARC_TBZ: return "TAR.BZ2";
    case ARC_TLZ: return "TAR.LZMA";
    case ARC_LZMA: return "LZMA";
    case ARC_CPIO:
    case ARC_CPIOZ: return "CPIO";
    case ARC_RPM: return "RPM";
    case ARC_ISO: return "ISO";
    case ARC_7Z: return "7Z";
    case ARC_AR: return arc_idx_find(x, "debian-binary") ? "DEB" : "AR";
    default: return "BZIP2";
    }
}

typedef struct {
    uint64_t files, dirs, unpacked, packed, encrypted;
    uint32_t methods;                         /* bit i: zip method known[i] used */
    bool other_method;
} Stats;

static const struct { uint16_t id; const char *name; } known_methods[] = {
    {0, "stored"}, {8, "deflate"}, {9, "deflate64"}, {12, "bzip2"}, {14, "lzma"}, {93, "zstd"}, {95, "xz"},
};
#define NKNOWN ((int)(sizeof known_methods / sizeof known_methods[0]))

static void collect(const ArcIndex *x, Stats *st, bool zip)
{
    for (uint32_t j = 0; j < x->unique; j++) {
        const ArcItem *it = &x->items[x->order[j]];
        if (it->flags & ARC_F_UNSAFE) continue;
        if (it->flags & ARC_F_DIR) {
            st->dirs++;
            continue;
        }
        st->files++;
        if (!(it->flags & (ARC_F_SYMLINK | ARC_F_HARDLINK))) st->unpacked += it->size;
        if (it->flags & ARC_F_ENCRYPTED) st->encrypted++;
        if (!zip) continue;
        bool known = false;
        for (int k = 0; k < NKNOWN; k++)
            if (it->method == known_methods[k].id) {
                st->methods |= 1u << k;
                known = true;
            }
        if (!known) st->other_method = true;
    }
}

/* "a · b · c": appends one part, with the separator before every part but the first */
static void part(Out *o, bool *first, const char *s)
{
    if (!*first) put(o, " · ");
    *first = false;
    put(o, s);
}

static void emit_info(Out *o, int type, const ArcIndex *x, const Stats *st, const LangStrings *ls)
{
    put(o, kind_name(type, x));
    put(o, " · ");
    put(o, ls->s[LS_arc_pv_files]);
    put_dec(o, st->files);
    put(o, " · ");
    put(o, ls->s[LS_arc_pv_dirs]);
    put_dec(o, st->dirs);
    if (!st->unpacked) {
        put(o, "\n");
        return;
    }
    put(o, " · ");
    put_size(o, st->packed, 0);
    put(o, " → ");
    put_size(o, st->unpacked, 0);
    uint64_t r10 = !st->packed ? 0 : st->unpacked / st->packed >= (1ull << 40) ? ~0ull / 10 : st->unpacked * 10 / st->packed;
    if (r10 >= 10) {                                                          /* a ratio below 1 is only the archive's own overhead */
        put(o, " (");
        put_dec(o, r10 / 10);
        put(o, ".");
        put_dec(o, r10 % 10);
        put(o, "×)");
    }
    put(o, "\n");
}

static void emit_facts(Out *o, const Stats *st, const ArcParseInfo *info, bool partial, const LangStrings *ls)
{
    Out line = {o->p + o->len, o->cap - o->len, 0, false};
    bool first = true, first_method = true;
    for (int k = 0; k <= NKNOWN; k++) {                                       /* the zip methods, "a, b, c" as one part */
        const char *name = k < NKNOWN ? known_methods[k].name : "?";
        if (!(k < NKNOWN ? (st->methods >> k) & 1u : st->other_method)) continue;
        if (first_method) part(&line, &first, name);
        else {
            put(&line, ", ");
            put(&line, name);
        }
        first_method = false;
    }
    if (st->encrypted) {
        part(&line, &first, ls->s[LS_arc_pv_enc]);
        put_dec(&line, st->encrypted);
    }
    if (info->damaged && !partial) part(&line, &first, ls->s[LS_arc_pv_damaged]);
    if (partial) part(&line, &first, ls->s[LS_arc_pv_partial]);
    if (first || line.full) return;
    put_n(&line, "\n", 1);
    o->len += line.len;
}

static void emit_comment(Out *o, const uint8_t *data, const ArcParseInfo *info, const LangStrings *ls)
{
    if (!info->comment_len) return;
    put(o, ls->s[LS_arc_pv_comment]);
    uint32_t n = info->comment_len < PV_COMMENT_MAX ? info->comment_len : PV_COMMENT_MAX;
    for (uint32_t i = 0; i < n; i++) {
        char c = (char)data[info->comment_off + i];
        if ((uint8_t)c < 0x20 || c == 0x7F) c = ' ';
        put_n(o, &c, 1);
    }
    put(o, "\n");
}

static void emit_entries(Out *o, const ArcIndex *x, const LangStrings *ls)
{
    uint32_t j = 0, left = 0;
    for (; j < x->unique; j++) {
        const ArcItem *it = &x->items[x->order[j]];
        if (it->flags & ARC_F_UNSAFE) continue;
        if (o->cap - o->len < (int)(PV_TAIL + 2 * PV_NAME_MAX)) break;
        if (it->flags & (ARC_F_DIR | ARC_F_SYMLINK)) put(o, "         ");                /* the size column: folders and links have none */
        else {
            put_size(o, it->size, 8);
            put(o, " ");
        }
        put(o, " ");
        put_name(o, arc_item_name(x, it), PV_NAME_MAX);
        const char *link = arc_item_link(x, it);
        if (link && (it->flags & ARC_F_SYMLINK)) {
            put(o, " -> ");
            put_name(o, link, PV_NAME_MAX);
        }
        put(o, "\n");
    }
    for (; j < x->unique; j++)
        if (!(x->items[x->order[j]].flags & ARC_F_UNSAFE)) left++;
    if (left) {
        put(o, ls->s[LS_arc_pv_more]);
        put_dec(o, left);
        put(o, "\n");
    }
}

typedef struct {
    ArcSource src;
    uint8_t *buf;                             /* the unpacked beginning of a compressed archive */
    uint64_t packed;
    bool partial;
} Source;

typedef struct {
    uint8_t *buf;
    uint64_t cap, len;
} MemSink;

static intptr_t mem_write(void *ctx, const uint8_t *b, size_t n)
{
    MemSink *s = ctx;
    if (n > s->cap - s->len) return -EFBIG;
    __builtin_memcpy(s->buf + s->len, b, n);
    s->len += n;
    return 0;
}

/* the bytes to index: the mapped file of a zip / tar, the unpacked beginning of a compressed one. 0 or -errno */
static int load_source(Source *s, const char *path, int type)
{
    ArcDecodeFn decode = arc_decoder_of(type);
    if (!decode) {
        int r = arc_source_open_max(&s->src, path, type, 0);
        s->packed = s->src.len;
        return r;
    }
    uint64_t len = 0;
    int err = 0;
    void *m = arc_map_file(path, &len, &err);
    if (!m) return err;
    s->packed = len;
    s->buf = mem_alloc(PV_UNPACK_MAX);
    if (!s->buf) {
        os_munmap(m, (size_t)len);
        return -ENOMEM;
    }
    MemSink sink = {s->buf, PV_UNPACK_MAX, 0};
    CodecSink cs = {mem_write, &sink};
    CodecResult res;
    TryFrame f;
    volatile intptr_t rc = -EIO;
    if (os_try_begin(&f) == 0) {                                              /* the file may be cut short under the mapping */
        rc = decode(m, len, PV_UNPACK_MAX, &cs, &res);
        os_try_end(&f);
    }
    os_munmap(m, (size_t)len);
    s->partial = rc == -EFBIG;                                                /* the cap was reached: this is the beginning */
    if (rc < 0 && rc != -EFBIG) return (int)rc;
    s->src.type = type;
    s->src.data = s->buf;
    s->src.len = sink.len;
    return 0;
}

static void free_source(Source *s)
{
    arc_source_close(&s->src);
    mem_free(s->buf);
}

typedef struct {
    Source src;
    ArcIndex x;
    ArcParseInfo info;
    Stats st;
    int type;
} Arc;

/* the archive at path read and counted (a is zeroed by the caller): 0, or -1 when it is no readable archive. arc_unload follows in every case */
static int arc_load(Arc *a, const char *path)
{
    a->type = arc_detect_file(path);
    if (a->type <= 0 || a->type == ARC_UNSUPPORTED) return -1;
    arc_idx_init(&a->x);
    if (load_source(&a->src, path, a->type) != 0) return -1;
    TryFrame f;
    volatile int rc = -EIO;
    if (os_try_begin(&f) == 0) {                                              /* a corrupt archive must not take the helper down */
        rc = arc_parse_source(&a->src.src, path, &a->x, &a->info);
        os_try_end(&f);
    }
    if (rc != 0 || arc_idx_finish(&a->x) != 0) return -1;
    a->st.packed = a->src.packed;
    collect(&a->x, &a->st, a->type == ARC_ZIP);
    return 0;
}

static void arc_unload(Arc *a)
{
    arc_idx_free(&a->x);
    free_source(&a->src);
}

int arc_preview_try(const char *path, char *out, int max_len)
{
    if (max_len < 512) return -1;
    Arc *a = mem_alloc(sizeof *a);
    if (!a) return -1;
    mem_zero(a, sizeof *a);
    int n = -1;
    if (arc_load(a, path) == 0) {
        const LangStrings *ls = i18n_get();
        Out o = {out, max_len, 0, false};
        emit_info(&o, a->type, &a->x, &a->st, ls);
        emit_facts(&o, &a->st, &a->info, a->src.partial, ls);
        emit_comment(&o, a->src.src.data, &a->info, ls);
        put(&o, "\n");
        emit_entries(&o, &a->x, ls);
        n = o.len;
    }
    arc_unload(a);
    mem_free(a);
    return n;
}

/* the newline that ends a line of the preview cut off */
static void end_line(const Out *o) { o->p[o->len > 0 ? o->len - 1 : 0] = 0; }

/* the info line, the line of facts and the zip comment, each one line without a line break (the Properties dialog): 1, or 0 when path is no readable archive */
int arc_summary_try(const char *path, ArcSummary *s)
{
    Arc *a = mem_alloc(sizeof *a);
    if (!a) return 0;
    mem_zero(a, sizeof *a);
    int ok = 0;
    if (arc_load(a, path) == 0) {
        const LangStrings *ls = i18n_get();
        Out oi = {s->info, sizeof s->info - 1, 0, false}, of = {s->facts, sizeof s->facts - 1, 0, false}, oc = {s->comment, sizeof s->comment - 1, 0, false};
        emit_info(&oi, a->type, &a->x, &a->st, ls);
        emit_facts(&of, &a->st, &a->info, a->src.partial, ls);
        emit_comment(&oc, a->src.src.data, &a->info, ls);
        end_line(&oi);
        end_line(&of);
        end_line(&oc);
        ok = 1;
    }
    arc_unload(a);
    mem_free(a);
    return ok;
}
