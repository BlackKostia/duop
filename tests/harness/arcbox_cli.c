/* Freestanding harness of src/fs/arc_box.c and arc_job.c: this side against a child that was taken over. The parser and the decoder are replaced by ones that lie.
 *   argv: <mode> <a file it must not reach> */
#include "script_cli.h"
#include "duop_arcbox.h"
#include "duop_arccrypt.h"
#include "duop_pal.h"

enum { SIZE = 100000 };
static char g_mode;
static const char *g_other;
static uint64_t g_got;
static uint8_t g_data[4096];

ArcDecodeFn arc_decoder_of(int type) { (void)type; return nullptr; }
intptr_t zip_lock_open(const ArcSource *s, const ArcItem *it, ZipLock *l) { (void)s; (void)it; (void)l; return -ENOKEY; }
void zip_lock_close(ZipLock *l) { (void)l; }
int g_zip_scratch = -1;
void arc_tar_owner(const uint8_t *d, const ArcItem *it, ArcOwner *o) { (void)d; (void)it; __builtin_memset(o, 'u', sizeof *o); }   /* names without an end */
intptr_t arc_temp_open(const char *a, uint64_t n) { (void)a; (void)n; return -EIO; }
ArcTarStream *arc_tar_stream_new(ArcIndex *x, ArcParseInfo *i) { (void)x; (void)i; return nullptr; }
int arc_tar_stream_feed(ArcTarStream *t, const uint8_t *p, size_t n) { (void)t; (void)p; (void)n; return 0; }
int arc_tar_stream_end(ArcTarStream *t) { (void)t; return 0; }
void arc_oci_mark(ArcIndex *x) { (void)x; }
bool arc_points_room(ArcPoints *c, bool h) { (void)c; (void)h; return false; }
uint8_t *arc_points_history(const ArcPoints *c, uint32_t i) { (void)c; (void)i; return nullptr; }
void arc_points_free(ArcPoints *c) { (void)c; }
void arc_points_store(const char *p, const void *s, uint64_t n, ArcPoints *c) { (void)p; (void)s; (void)n; (void)c; }
intptr_t arc_points_collect(const void *s, uint64_t n, uint64_t m, const CodecSink *k, CodecResult *r, ArcPoints *c) { (void)s; (void)n; (void)m; (void)k; (void)r; (void)c; return 0; }

intptr_t arc_xfer_put(ArcXfer *x, int fd, const uint8_t *buf, size_t len)
{
    (void)fd;
    if (x && x->buf) { __builtin_memcpy(x->buf + x->len, buf, len); x->len += len; }
    g_got += len;
    if (g_mode == 'w') return x->sink_err = -28;                       /* the destination is full */
    return 0;
}

static void raw(int fd, int32_t rc, uint32_t n)
{
    uint32_t h[2] = {(uint32_t)rc, n};
    (void)sys_write_all(fd, h, sizeof h);
}

intptr_t arc_extract_here(const ArcSource *s, const ArcItem *it, int fd, ArcXfer *x)
{
    (void)s; (void)fd;
    int out = *(int *)x->ctx;                                          /* the answer pipe: where a taken-over decoder can write what it likes */
    static volatile int *volatile nowhere;
    intptr_t r = 0;
    bool honest = !it->mode;
    if (!honest && g_mode == 'd') *nowhere = 1;
    if (!honest && g_mode == 'k') os_exit(0);
    if (!honest && g_mode == 'p') raw(out, 7, 0);                      /* no such result */
    if (!honest && g_mode == 'l') raw(out, 1, 0x7FFFFFFF);             /* a piece longer than any */
    if (!honest && g_mode == 'f') raw(out, -5000, 0);
    if (!honest && g_mode == 'o') return os_openat(AT_FDCWD, g_other, O_RDONLY, 0) >= 0 ? -1 : -EACCES;
    uint64_t n = honest || g_mode != 'm' ? it->size : it->size + 1;    /* m: more than the member has */
    if (!honest && g_mode == 's') n--;                                 /* s: less, and "all is well" */
    while (n && !r) {
        size_t k = n < sizeof g_data ? (size_t)n : sizeof g_data;
        r = x->out->write(x->out->ctx, g_data, k);
        n -= k;
    }
    return r;
}

/* the index of a taken-over parser: I names outside the arena, J no end of a name, K a member without a name, L a huge count, C a comment outside the data, G good */
int arc_parse_here(const ArcSource *s, const char *path, ArcIndex *x, ArcParseInfo *info)
{
    (void)path;
    ArcItem p = {.size = 5};
    int r = arc_idx_add(x, "one", 3, nullptr, 0, &p);
    if (!r) r = arc_idx_add(x, "two", 3, "target", 6, &p);
    if (r) return r;
    if (g_mode == 'I') x->items[1].name_off = 0x7FFFFFF0;
    if (g_mode == 'J') x->names[x->names_len - 1] = 'x';
    if (g_mode == 'K') x->names[0] = 0;
    if (g_mode == 'L') x->count = UINT32_MAX;
    info->comment_len = 4;
    info->comment_off = g_mode == 'C' ? s->len - 2 : 0;
    return 0;
}

static void member_modes(const ArcSource *s)
{
    ArcItem it = {.size = SIZE, .mode = 1}, good = {.size = SIZE};
    ArcXfer x = {0};
    intptr_t r = arc_box_extract(s, &it, -1, &x);
    sc_put("rc="); sc_num(r); sc_put(" n="); sc_num((int64_t)g_got);
    bool full = g_mode == 'w';
    g_mode = 'n';
    g_got = 0;
    r = arc_box_extract(s, &good, -1, &x);
    sc_put(" again="); sc_num(full || (!r && g_got == SIZE));
    ArcOwner o;
    bool ok = arc_box_owner(s, &good, &o);
    sc_put(" owner="); sc_num(ok ? (int64_t)str_len(o.uname) : -1);
    sc_put(" password="); sc_num(arc_box_password(s, &good));
    arc_box_end(s);
}

static void index_modes(const ArcSource *s)
{
    ArcIndex x;
    ArcParseInfo info = {0};
    arc_idx_init(&x);
    ArcJob j = {.path = g_other, .type = ARC_ZIP, .fd = -1, .src = s, .x = &x, .info = &info};
    intptr_t r = arc_job_run(&j);
    sc_put("rc="); sc_num(r);
    if (!r) r = arc_idx_finish(&x);
    sc_put(" files="); sc_num(r ? 0 : x.unique); sc_put(" comment="); sc_num(info.comment_len);
}

int duop_main(int argc, char **argv, char **envp, const uintptr_t *auxv)
{
    (void)auxv;
    g_envp = envp;
    if (argc < 3) return 2;
    os_fault_guard_install();
    g_mode = argv[1][0];
    g_other = argv[2];
    static uint8_t bytes[64];
    ArcSource s = {.data = bytes, .len = sizeof bytes, .map = bytes, .map_len = sizeof bytes, .type = ARC_ZIP};
    if (g_mode >= 'a') member_modes(&s);
    else index_modes(&s);
    sc_put("\n");
    sc_flush();
    return 0;
}
