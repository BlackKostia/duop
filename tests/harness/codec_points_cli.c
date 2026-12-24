/* Freestanding harness for the access points of xz, bzip2 and zstd (src/fs/xz_dec.c xz_decode_points / xz_resume, src/fs/bzip2_dec.c bzip2_decode_points /
 * bzip2_resume, src/fs/zstd_dec.c likewise). stdin = the stream; argv[1] = "xz", "bz2" or "zst", argv[2] = the mode, argv[3] = a number:
 *   all       decode with the point hook: "P in=<bit> out=<pos> aux=<aux>" per point, then "D rc=<r> in=<consumed> out=<produced> h=<crc32>";
 *             then every point resumed to the end: "R k=<n> rc=<r> out=<produced> h=<crc32>"
 *   max <m>   as all, each resume with max_out m          cut <n>   each resume on the first n bytes only
 *   aux <d>   each resume with aux + d (a point that lies)  bit <d>   each resume with in_bit + d
 *   plain     the plain decoder alone: "D ..." (the hook must not change what decoding gives) */
#include "script_cli.h"
#include "duop_bzip2.h"
#include "duop_codec.h"
#include "duop_hash.h"
#include "duop_pal.h"
#include "duop_xz.h"
#include "duop_zstd.h"

typedef struct {
    const char *name;
    intptr_t (*decode)(const void *, uint64_t, uint64_t, const CodecSink *, CodecResult *);
    intptr_t (*points)(const void *, uint64_t, uint64_t, const CodecSink *, CodecResult *, const CodecPoints *);
    intptr_t (*resume)(const void *, uint64_t, const CodecAt *, uint64_t, const CodecSink *, CodecResult *);
} Codec;
static const Codec codecs[] = {{"xz", xz_decode, xz_decode_points, xz_resume}, {"bz2", bzip2_decode, bzip2_decode_points, bzip2_resume},
                               {"zst", zstd_decode, zstd_decode_points, zstd_resume}};

#define MAXP 4000
static uint8_t g_in[64u << 20];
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
    uint32_t k = g_np < MAXP ? g_np++ : MAXP - 1;
    g_at[k] = (CodecAt){cp->in_bit, cp->out, nullptr, 0, cp->aux};
    sc_put("P in="); sc_num((int64_t)cp->in_bit); sc_put(" out="); sc_num((int64_t)cp->out); sc_put(" aux="); sc_num(cp->aux);
    sc_put(cp->ring ? " ring\n" : "\n");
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
    if (argc < 3) return 2;
    size_t n = 0;
    for (;;) {
        intptr_t r = os_read(0, g_in + n, sizeof g_in - n);
        if (r <= 0) break;
        n += (size_t)r;
    }
    const Codec *cd = codecs;
    while (str_cmp(argv[1], cd->name)) if (++cd == codecs + sizeof codecs / sizeof *codecs) return 2;
    const char *mode = argv[2];
    uint64_t arg = argc > 3 ? num(argv[3]) : 0;
    Sum s = {0xFFFFFFFFu, 0};
    CodecSink sink = {sum_write, &s};
    CodecResult res;
    if (!str_cmp(mode, "plain")) {
        intptr_t rc = cd->decode(g_in, n, CODEC_UNLIMITED, &sink, &res);
        line("D", rc, &res, &s, true);
        sc_flush();
        return 0;
    }
    CodecPoints pts = {on_point, nullptr};
    intptr_t rc = cd->points(g_in, n, CODEC_UNLIMITED, &sink, &res, &pts);
    line("D", rc, &res, &s, true);
    uint64_t len = !str_cmp(mode, "cut") ? (arg < n ? arg : n) : n;
    uint64_t cap = !str_cmp(mode, "max") ? arg : CODEC_UNLIMITED;
    for (uint32_t k = 0; k < g_np; k++) {
        if (!str_cmp(mode, "aux")) g_at[k].aux += (uint32_t)arg;
        if (!str_cmp(mode, "bit")) g_at[k].in_bit += arg;
        Sum t = {0xFFFFFFFFu, 0};
        CodecSink ts = {sum_write, &t};
        CodecResult tr;
        intptr_t r = cd->resume(g_in, len, &g_at[k], cap, &ts, &tr);
        sc_put("R k="); sc_num(k);
        line("", r, &tr, &t, false);
    }
    sc_flush();
    return 0;
}
