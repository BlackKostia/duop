/* Freestanding harness for the persistent archive index (src/fs/arc_cache.c) and lazy extraction (src/fs/arc_extract.c on a lazy ArcSource).
 * Script on stdin, one command per line ($XDG_CACHE_HOME of the environment decides where the cache lives):
 *   O <path>    open as the virtual folder does (full decode), index, store: "O r=<index rc> s=<store result> n=<members>"
 *   L <path>    arc_cache_load: "L r=<1 hit / 0 miss / -errno> n=<members> lazy=<0/1> len=<unpacked> dmg=<damaged>" and, on a hit, the listing
 *   F <path>    the listing of a fresh full open (what L must equal)
 *   C <bytes>   g_arc_lazy_cap (0: the per-codec budgets)          B <type>   "B <budget of ARC_* type>"
 *   I <path>    the worker's streaming open (arc_open_index: the index left in the cache): "I r=<rc> done=<bytes>"      K <bytes>  cancel once that much is decoded
 *   S <bytes>   g_arc_point_step      P <path>   decode a gzip / xz / bzip2 archive as the background open does (arc_points_decode: points stored): "P r=<rc> out=<bytes>"
 * A listing is one "I <name> <flags> <size> <off> <mtime> <mode> <link>" per member in name order, then for a regular member
 * "X r=<extract rc> n=<bytes> crc=<crc32>" (streamed through a CRC sink: no file is written). */
#include "script_cli.h"
#include "duop_arccache.h"
#include "duop_arcvfs.h"
#include "duop_hash.h"
#include "duop_pal.h"
#include "duop_sys.h"

typedef struct { uint32_t crc; uint64_t n; } Sum;

static TaskShared g_shm;
static uint64_t g_cancel_at;
int fs_progress_cancelled(void) { return g_cancel_at && g_shm.done_bytes >= g_cancel_at; }   /* task.c's, for arc_open_index */

static intptr_t sum_write(void *ctx, const uint8_t *buf, size_t len)
{
    Sum *s = ctx;
    s->crc = crc32_update(s->crc, buf, len);
    s->n += len;
    return 0;
}

static uint64_t num(const char *p)
{
    uint64_t v = 0;
    while (*p >= '0' && *p <= '9') v = v * 10 + (uint64_t)(*p++ - '0');
    return v;
}

static void listing(const ArcSource *s, const ArcIndex *x)
{
    for (uint32_t k = 0; k < x->unique; k++) {
        const ArcItem *it = &x->items[x->order[k]];
        const char *link = arc_item_link(x, it);
        sc_put("I "); sc_esc(arc_item_name(x, it)); sc_put(" "); sc_num(it->flags); sc_put(" "); sc_num((int64_t)it->size);
        sc_put(" "); sc_num((int64_t)it->off); sc_put(" "); sc_num(it->mtime); sc_put(" "); sc_num(it->mode); sc_put(" ");
        sc_esc(link ? link : "-"); sc_put("\n");
        if (it->flags & (ARC_F_DIR | ARC_F_SYMLINK | ARC_F_HARDLINK | ARC_F_SPECIAL | ARC_F_UNSAFE)) continue;
        Sum sum = {0xFFFFFFFFu, 0};
        CodecSink out = {sum_write, &sum};
        ArcXfer xf = {0};
        xf.out = &out;
        intptr_t r = arc_extract_to(s, it, -1, &xf);
        sc_put("X r="); sc_num(r); sc_put(" n="); sc_num((int64_t)sum.n); sc_put(" crc="); sc_num((int64_t)~sum.crc); sc_put("\n");
    }
}

/* the full open of the virtual folder: 0 and the index, or the error */
static int full_open(const char *path, ArcSource *s, ArcIndex *x, ArcParseInfo *info)
{
    int type = arc_detect_file(path);
    arc_idx_init(x);
    mem_zero(info, sizeof *info);
    int r = type > 0 && type != ARC_UNSUPPORTED ? arc_source_open(s, path, type) : -EINVAL;
    if (!r) r = arc_parse_source(s, path, x, info);
    if (!r) r = arc_idx_finish(x);
    return r;
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)auxv;
    g_envp = envp;
    char *script = sc_read_all();
    for (char *line; (line = sc_next_line(&script));) {
        char cmd = line[0];
        const char *arg = line[1] ? line + 2 : "";
        ArcSource s;
        ArcIndex x;
        ArcParseInfo info;
        mem_zero(&s, sizeof s);
        if (cmd == 'O' || cmd == 'F') {
            int r = full_open(arg, &s, &x, &info);
            if (cmd == 'O') {
                int st = r ? 0 : arc_cache_store(arg, &s, &x, &info);
                sc_put("O r="); sc_num(r); sc_put(" s="); sc_num(st); sc_put(" n="); sc_num(x.count); sc_put("\n");
            } else {
                sc_put("F r="); sc_num(r); sc_put(" n="); sc_num(x.count); sc_put(" len="); sc_num((int64_t)s.len); sc_put(" dmg="); sc_num(info.damaged); sc_put("\n");
                if (!r) listing(&s, &x);
            }
            arc_idx_free(&x);
            arc_source_close(&s);
        } else if (cmd == 'L') {
            arc_idx_init(&x);
            mem_zero(&info, sizeof info);
            int r = arc_cache_load(arg, arc_detect_file(arg), &s, &x, &info);
            sc_put("L r="); sc_num(r); sc_put(" n="); sc_num(r > 0 ? x.count : 0); sc_put(" lazy="); sc_num(s.lazy_max != 0); sc_put(" len="); sc_num((int64_t)s.len);
            sc_put(" dmg="); sc_num(info.damaged); sc_put("\n");
            if (r > 0) listing(&s, &x);
            arc_idx_free(&x);
            arc_source_close(&s);
        } else if (cmd == 'P') {
            uint64_t len = 0;
            int err = 0;
            void *m = arc_map_file(arg, &len, &err);
            Sum sum = {0xFFFFFFFFu, 0};
            CodecSink out = {sum_write, &sum};
            CodecResult res = {0, 0};
            intptr_t r = m ? arc_points_decode(arg, m, len, CODEC_UNLIMITED, &out, &res) : err;
            if (m) os_munmap(m, (size_t)len);
            sc_put("P r="); sc_num(r); sc_put(" out="); sc_num((int64_t)res.produced); sc_put("\n");
        } else if (cmd == 'I') {
            g_shm.done_bytes = 0;
            intptr_t r = arc_open_index(arg, arc_detect_file(arg), &g_shm);
            sc_put("I r="); sc_num(r); sc_put(" done="); sc_num((int64_t)g_shm.done_bytes); sc_put("\n");
        } else if (cmd == 'K') {
            g_cancel_at = num(arg);
        } else if (cmd == 'S') {
            g_arc_point_step = num(arg);
        } else if (cmd == 'C') {
            g_arc_lazy_cap = num(arg);
        } else if (cmd == 'B') {
            sc_put("B "); sc_num((int64_t)arc_lazy_budget((int)num(arg))); sc_put("\n");
        }
    }
    sc_flush();
    return 0;
}
