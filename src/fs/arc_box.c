/* src/fs/arc_box.c - the members of an archive decoded by a child without rights (freestanding C23; include/duop_arcbox.h).
 *
 * The child is started for the first member that needs a decoder, sees the archive through the mapping it inherits and may write into its answer
 * pipe only (and into a nameless scratch file for a large encrypted member). It is asked with a whole ArcItem and answers with pieces of data and
 * a result. What it says is bounded here: never more bytes than the member has, a result that is none is -EIO. */
#include "duop_arcbox.h"
#include "duop_arccrypt.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_secret.h"
#include "duop_sys.h"

enum { ASK_DATA, ASK_PASSWORD, ASK_OWNER, MORE = 1, PIECE = 1 << 16, GAP_MS = 200, SILENCE_MAX_MS = 600000 };

typedef struct Ask { uint64_t kind; ArcItem item; } Ask;
typedef struct Said { int32_t rc; uint32_t n; } Said;                       /* n bytes follow; rc MORE: and then there is more to hear, else the result */
typedef struct Piece { Said head; uint8_t b[PIECE]; } Piece;

/* ---- the child ---- */
typedef struct Mouth { int out; Piece *p; int64_t said; } Mouth;

static intptr_t say(Mouth *o, int rc)
{
    o->p->head.rc = rc;
    size_t n = sizeof(Said) + o->p->head.n;
    intptr_t r = sys_write_all(o->out, o->p, n);
    o->p->head.n = 0;
    o->said = os_clock_ms();
    return r < 0 ? r : 0;
}

static intptr_t speak(void *ctx, const uint8_t *buf, size_t len)
{
    Mouth *o = ctx;
    while (len) {
        uint32_t at = o->p->head.n;
        size_t k = len < PIECE - at ? len : PIECE - at;
        __builtin_memcpy(o->p->b + at, buf, k);
        o->p->head.n += (uint32_t)k;
        buf += k;
        len -= k;
        intptr_t r = o->p->head.n == PIECE ? say(o, MORE) : 0;
        if (r) return r;
    }
    return 0;
}

/* a long silence (a check over all the data, a member far inside the stream) is broken now and then */
static intptr_t alive(void *ctx, uint64_t n)
{
    Mouth *o = ctx;
    (void)n;
    return os_clock_ms() - o->said > 1000 ? say(o, MORE) : 0;
}

static intptr_t answer(const ArcSource *s, const Ask *a, Mouth *o)
{
    if (a->kind == ASK_PASSWORD) {
        ZipLock l;
        intptr_t r = zip_lock_open(s, &a->item, &l);
        zip_lock_close(&l);
        return r;
    }
    if (a->kind == ASK_OWNER) {
        ArcOwner who = {0};
        arc_tar_owner(s->data, &a->item, &who);
        return speak(o, (const uint8_t *)&who, sizeof who);
    }
    CodecSink sink = {speak, o};
    ArcXfer x = {alive, o, nullptr, 0, 0, 0, &sink};
    return arc_extract_here(s, &a->item, -1, &x);
}

typedef struct Birth { const ArcSource *s; int in, scratch; } Birth;

static void serve(void *ctx, int out)
{
    const Birth *b = ctx;
    Mouth o = {out, mem_alloc(sizeof(Piece)), os_clock_ms()};
    Ask a;
    if (!o.p) return;
    o.p->head.n = 0;
    g_zip_scratch = b->scratch;
    while (sys_read_retry(b->in, &a, sizeof a) == (intptr_t)sizeof a) {     /* written in one piece, as pipes do with so little */
        TryFrame f;
        volatile intptr_t rc = -EIO;
        o.said = os_clock_ms();
        if (os_try_begin(&f) == 0) {                                        /* the archive may be cut short under its mapping */
            rc = answer(b->s, &a, &o);
            os_try_end(&f);
        }
        if (say(&o, (int)rc)) return;                                       /* with what is left to say */
    }
}

/* ---- this side ---- */
static struct {
    const void *map;
    int owner, ask, ask_in;                                                 /* owner: the process whose child it is, 0: there is none */
    bool scratch;
    Isolated p;
    size_t at, have;                                                        /* what was read and not used yet: buf[at, have) */
    uint8_t *buf;                                                           /* EAR bytes, kept until the archive is closed */
} g_box;
enum { EAR = 2 * sizeof(Piece) };

void arc_box_end(const ArcSource *s)
{
    if (!g_box.owner || g_box.owner != (int)os_getpid() || (s && s->map != g_box.map)) return;
    (void)os_close(g_box.ask);
    (void)os_close(g_box.ask_in);
    isolated_end(&g_box.p);
    mem_free(g_box.buf);
    g_box.buf = nullptr;
    g_box.owner = 0;
}

static intptr_t start(const ArcSource *s, bool scratch, uint64_t need)
{
    int fds[2];
    if (!g_box.buf && !(g_box.buf = mem_alloc(EAR))) return -ENOMEM;
    intptr_t r = scratch ? arc_temp_open("/", need) : -1;
    if (scratch && r < 0) return r;
    Birth b = {s, -1, (int)r};
    r = os_pipe_cloexec(fds);
    if (r >= 0) {
        b.in = fds[0];
        IsolateKeep k = {nullptr, {-1, b.scratch, -1}, {b.in, s->points ? s->points_fd : -1}};
        r = isolated_start_keep(&g_box.p, &k, serve, &b);
        if (r < 0) {
            (void)os_close(fds[0]);
            (void)os_close(fds[1]);
        }
    }
    if (b.scratch >= 0) (void)os_close(b.scratch);
    if (r < 0) return r;
    g_box.map = s->map;
    g_box.owner = (int)os_getpid();
    g_box.ask = fds[1];
    g_box.ask_in = fds[0];                                                  /* kept open here too: a write to a dead child is no SIGPIPE */
    g_box.scratch = scratch;
    g_box.at = g_box.have = 0;
    return 0;
}

static intptr_t ask(const ArcSource *s, uint64_t kind, const ArcItem *it)
{
    bool big = (it->flags & ARC_F_ENCRYPTED) && it->comp_size > ZIP_PLAIN_MEM;
    if (g_box.owner && (g_box.owner != (int)os_getpid() || g_box.map != s->map || (big && !g_box.scratch))) {
        arc_box_end(nullptr);
        g_box.owner = 0;                                                    /* a parent's child is not ours to end */
    }
    intptr_t r = g_box.owner ? 0 : start(s, big, it->comp_size);
    if (r) return r;
    Ask a = {kind, *it};
    r = sys_write_all(g_box.ask, &a, sizeof a);
    return r < 0 ? r : 0;
}

/* n bytes of the answer are in buf + at; x is asked for a cancel while nothing comes. 0, -EIO (dead or silent) or what x says */
static intptr_t hear(size_t n, ArcXfer *x)
{
    if (g_box.have - g_box.at < n && g_box.at) {
        mem_move(g_box.buf, g_box.buf + g_box.at, g_box.have - g_box.at);
        g_box.have -= g_box.at;
        g_box.at = 0;
    }
    for (int waited = 0; g_box.have - g_box.at < n;) {
        int ready = os_poll_in(g_box.p.fd, GAP_MS);
        if (ready < 0 && ready != -EINTR) return ready;
        if (ready > 0) {
            intptr_t r = sys_read_retry(g_box.p.fd, g_box.buf + g_box.have, EAR - g_box.have);
            if (r <= 0) return -EIO;
            g_box.have += (size_t)r;
            continue;
        }
        intptr_t r = x && x->progress ? x->progress(x->ctx, 0) : 0;
        if (r < 0) return x->sink_err = r;
        if ((waited += GAP_MS) > SILENCE_MAX_MS) return -EIO;
    }
    return 0;
}

/* the answer: exactly size bytes through put, then the result */
static intptr_t collect(ArcXfer *x, int fd, uint64_t size)
{
    uint64_t n = 0;
    Said h = {MORE, 0};
    intptr_t r = 0;
    while (!r && h.rc == MORE && !(r = hear(sizeof h, x))) {
        mem_copy(&h, g_box.buf + g_box.at, sizeof h);
        g_box.at += sizeof h;
        if (h.n > PIECE || (h.rc != MORE && (h.rc > 0 || h.rc < -4095))) r = -EIO;
        else if (h.n > size - n) r = -EBADMSG;
        else if (h.n && !(r = hear(h.n, x))) {
            r = arc_xfer_put(x, fd, g_box.buf + g_box.at, h.n);
            g_box.at += h.n;
            n += h.n;
        }
    }
    if (r) arc_box_end(nullptr);                                            /* it is in the middle of something */
    else r = h.rc ? h.rc : n != size ? -EBADMSG : 0;
    return r;
}

intptr_t arc_box_extract(const ArcSource *s, const ArcItem *it, int fd, ArcXfer *x)
{
    intptr_t r = ask(s, ASK_DATA, it);
    return r ? r : collect(x, fd, it->size);
}

intptr_t arc_box_password(const ArcSource *s, const ArcItem *it)
{
    intptr_t r = ask(s, ASK_PASSWORD, it);
    return r ? r : collect(nullptr, -1, 0);
}

bool arc_box_owner(const ArcSource *s, const ArcItem *it, ArcOwner *o)
{
    ArcXfer x = {nullptr, nullptr, (uint8_t *)o, sizeof *o, 0, 0, nullptr};
    if (ask(s, ASK_OWNER, it) || collect(&x, -1, sizeof *o)) return false;
    o->uname[ARC_OWNER_MAX - 1] = o->gname[ARC_OWNER_MAX - 1] = 0;
    return true;
}
