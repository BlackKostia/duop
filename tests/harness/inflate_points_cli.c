/* Freestanding harness for the access points of a gzip stream (src/fs/inflate_stream.c inflate_stream_points / inflate_resume, src/fs/gzip_dec.c
 * gzip_decode_points / gzip_resume). stdin = the gzip stream; argv[1] = the mode, argv[2] = a number:
 *   all            decode with the point hook: "P in=<bit> out=<pos> w=<crc32 of the window> n=<its length>" per point, then "D rc=<r> in=<consumed> out=<produced> h=<crc32>";
 *                  then every point is resumed to the end: "R k=<n> rc=<r> out=<produced> h=<crc32>"
 *   max <m>        as all, but each resume with max_out m
 *   cut <n>        points of the whole stream, each resume on the first n bytes only
 *   plain          gzip_decode alone: "D ..." (the hook must not change what decoding gives) */
#include "script_cli.h"
#include "duop_codec.h"
#include "duop_hash.h"
#include "duop_inflate.h"
#include "duop_pal.h"

#define MAXP 600
static uint8_t g_in[64u << 20];
static uint8_t g_win[MAXP][32768];
static CodecAt g_at[MAXP];
static uint32_t g_np;

typedef struct { uint32_t crc; uint64_t n; } Sum;

static intptr_t sum_write(void *ctx, const uint8_t *buf, size_t len)
{
    Sum *s = ctx;
    s->crc = crc32_update(s->crc, buf, len);
    s->n += len;
    return 0;
}

static void on_point(void *ctx, const CodecPoint *cp)
{
    (void)ctx;
    uint64_t in_bit = cp->in_bit, out = cp->out;
    const uint8_t *ring = cp->ring;
    uint32_t end = cp->end, w = cp->valid;
    uint32_t k = g_np < MAXP ? g_np++ : MAXP - 1;
    for (uint32_t i = 0; i < w; i++) g_win[k][i] = ring[(end - w + i) & 0xFFFF];
    g_at[k].in_bit = in_bit;
    g_at[k].out = out;
    g_at[k].win = g_win[k];
    g_at[k].wlen = w;
    sc_put("P in="); sc_num((int64_t)in_bit); sc_put(" out="); sc_num((int64_t)out);
    sc_put(" w="); sc_num((int64_t)~crc32_update(0xFFFFFFFFu, g_win[k], w)); sc_put(" n="); sc_num(w); sc_put("\n");
}

static uint64_t num(const char *p)
{
    uint64_t v = 0;
    while (p && *p >= '0' && *p <= '9') v = v * 10 + (uint64_t)(*p++ - '0');
    return v;
}

static void line(const char *tag, intptr_t rc, const CodecResult *r, const Sum *s, bool consumed)
{
    sc_put(tag); sc_put(" rc="); sc_num(rc);
    if (consumed) { sc_put(" in="); sc_num(rc ? -1 : (int64_t)r->consumed); }
    sc_put(" out="); sc_num((int64_t)r->produced); sc_put(" h="); sc_num((int64_t)~s->crc); sc_put("\n");
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)envp; (void)auxv;
    if (argc < 2) return 2;
    size_t n = 0;
    for (;;) {
        intptr_t r = os_read(0, g_in + n, sizeof g_in - n);
        if (r <= 0) break;
        n += (size_t)r;
    }
    const char *mode = argv[1];
    uint64_t arg = argc > 2 ? num(argv[2]) : 0;
    Sum s = {0xFFFFFFFFu, 0};
    CodecSink sink = {sum_write, &s};
    CodecResult res;
    if (!str_cmp(mode, "plain")) {
        intptr_t rc = gzip_decode(g_in, n, CODEC_UNLIMITED, &sink, &res);
        line("D", rc, &res, &s, true);
        sc_flush();
        return 0;
    }
    CodecPoints pts = {on_point, nullptr};
    intptr_t rc = gzip_decode_points(g_in, n, CODEC_UNLIMITED, &sink, &res, &pts);
    line("D", rc, &res, &s, true);
    uint64_t len = !str_cmp(mode, "cut") ? (arg < n ? arg : n) : n;
    uint64_t cap = !str_cmp(mode, "max") ? arg : CODEC_UNLIMITED;
    for (uint32_t k = 0; k < g_np; k++) {
        Sum t = {0xFFFFFFFFu, 0};
        CodecSink ts = {sum_write, &t};
        CodecResult tr;
        intptr_t r = gzip_resume(g_in, len, &g_at[k], cap, &ts, &tr);
        sc_put("R k="); sc_num(k);
        line("", r, &tr, &t, false);
    }
    sc_flush();
    return 0;
}
