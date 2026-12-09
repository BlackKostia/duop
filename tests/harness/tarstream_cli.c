/* Freestanding harness: arc_tar_parse against arc_tar_stream_* (src/fs/arc_tar.c) on the same bytes. stdin = records [u32 seed][u32 len][len bytes];
 * the stream is fed in pieces whose sizes come from the seed (0: all at once; 1: one byte at a time; else pseudo-random 1 .. 70000).
 * Per record two blocks, "A" (arc_tar_parse) and "S" (the stream): "<tag> r=<rc> n=<count> d=<damaged> s=<skipped> u=<unsupported> end=<end>" and one
 * "I <name> <flags> <off> <size> <mtime> <mode> <link>" per member in the order added. The test requires them equal. */
#include "script_cli.h"
#include "duop_arcparse.h"
#include "duop_pal.h"

static uint8_t g_in[96u << 20];

static void dump(const char *tag, int r, const ArcIndex *x, const ArcParseInfo *info)
{
    sc_put(tag); sc_put(" r="); sc_num(r); sc_put(" n="); sc_num(x->count); sc_put(" d="); sc_num(info->damaged); sc_put(" s="); sc_num(info->skipped);
    sc_put(" u="); sc_num(info->unsupported); sc_put(" end="); sc_num((int64_t)info->end); sc_put("\n");
    for (uint32_t i = 0; i < x->count; i++) {
        const ArcItem *it = &x->items[i];
        const char *link = arc_item_link(x, it);
        sc_put("I "); sc_esc(arc_item_name(x, it)); sc_put(" "); sc_num(it->flags); sc_put(" "); sc_num((int64_t)it->off); sc_put(" ");
        sc_num((int64_t)it->size); sc_put(" "); sc_num(it->mtime); sc_put(" "); sc_num(it->mode); sc_put(" "); sc_esc(link ? link : "-"); sc_put("\n");
    }
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)argc; (void)argv; (void)envp; (void)auxv;
    size_t n = 0;
    for (;;) {
        intptr_t r = os_read(0, g_in + n, sizeof g_in - n);
        if (r <= 0) break;
        n += (size_t)r;
    }
    for (size_t off = 0; off + 8 <= n;) {
        uint32_t seed = load_le32(g_in + off), len = load_le32(g_in + off + 4);
        if (len > n - off - 8) return 2;
        const uint8_t *d = g_in + off + 8;
        ArcIndex a, b;
        ArcParseInfo ia, ib;
        arc_idx_init(&a);
        arc_idx_init(&b);
        int ra = arc_tar_parse(&a, d, len, &ia);
        dump("A", ra, &a, &ia);
        ArcTarStream *t = arc_tar_stream_new(&b, &ib);
        int rb = t ? 0 : -ENOMEM;
        uint32_t rnd = seed * 2654435761u + 1;
        for (size_t pos = 0; t && pos < len && !rb;) {
            size_t k = seed == 0 ? len - pos : seed == 1 ? 1 : (rnd = rnd * 1103515245u + 12345u, 1 + (rnd >> 8) % 70000);
            if (k > len - pos) k = len - pos;
            rb = arc_tar_stream_feed(t, d + pos, k);
            pos += k;
        }
        if (t) rb = arc_tar_stream_end(t);                                     /* the feed error comes back here too */
        dump("S", rb, &b, &ib);
        arc_idx_free(&a);
        arc_idx_free(&b);
        off += 8 + len;
    }
    sc_flush();
    return 0;
}
