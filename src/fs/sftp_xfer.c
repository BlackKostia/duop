/* src/fs/sftp_xfer.c - the bytes of one file, from a server and to it (freestanding C23; include/duop_sftp.h).
 *
 * Requests go out in a bunch, so that a distant server costs a few round trips and not thousands. What comes back in another order is put where it
 * belongs. A file that was written is flushed on the server before anybody is told that it is there. */
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_sftp.h"
#include "duop_string.h"
#include "duop_sys.h"

enum { READS = 64, CHUNK = 65536, CHUNK_MIN = 4096, WRITES = 64, WCHUNK = 32768 };      /* 32 KiB: what every server has to take */

typedef struct Read { uint64_t at; uint32_t id, want; } Read;          /* id 0: free */

typedef struct Fetch {
    Read reads[READS];
    SftpConn *c;
    SftpHandle h;
    uint32_t busy, chunk;                                              /* chunk: as much as the server gives at once, as far as we know */
    int32_t fd;
    bool tail;                                                         /* only up to size */
    bool compare;                                                      /* fd has the bytes already: they must be the same */
    uint64_t size, ask_at, written, end, max;                          /* size: what the server said; end: what it is, once known */
    uint64_t file_at;                                                  /* where the next write lands */
} Fetch;

static void ask_read(Fetch *f, Read *r)
{
    r->id = f->c->last_id + 1;
    sftp_ask_handle(f->c, SSH_FXP_READ, &f->h);
    sftp_put_u64(&f->c->out, r->at);
    sftp_put_u32(&f->c->out, r->want);
    sftp_end(&f->c->out);
}

/* many at once up to the size the server gave, then one after the other until it says that there is no more */
static void ask_more(Fetch *f)
{
    for (int i = 0; i < READS && (f->tail ? f->ask_at < f->end : f->end == UINT64_MAX && (!f->busy || f->ask_at < f->size)); i++) {
        if (f->reads[i].id) continue;
        uint64_t most = f->tail ? f->end - f->ask_at : UINT64_MAX;
        f->reads[i] = (Read){f->ask_at, 0, f->chunk < most ? f->chunk : (uint32_t)most};
        f->ask_at += f->reads[i].want;
        ask_read(f, &f->reads[i]);
        f->busy++;
    }
}

/* reads up to n bytes: how many, or -errno */
static intptr_t read_full(int fd, uint8_t *to, size_t n)
{
    size_t got = 0;
    while (got < n) {
        intptr_t r = sys_read_retry(fd, to + got, n - got);
        if (r < 0) return r;
        if (!r) break;
        got += (size_t)r;
    }
    return (intptr_t)got;
}

static SftpWhy same_bytes(Fetch *f, SftpStr data)
{
    static uint8_t mine[8192];
    for (size_t at = 0; at < data.n;) {
        size_t n = data.n - at < sizeof mine ? data.n - at : sizeof mine;
        intptr_t r = read_full(f->fd, mine, n);
        if (r < 0) return sftp_fail(r);
        if ((size_t)r != n || os_mem_cmp_fast(mine, data.p + at, n)) return sftp_fail(-EBADMSG);
        at += n;
    }
    return SFTP_OK;
}

static SftpWhy take_data(Fetch *f, Read *r, SftpIn *in)
{
    SftpStr data = sftp_str(in);
    if (!data.n || data.n > r->want) return SFTP_PROTO;
    if (r->at + data.n > f->max) return SFTP_TOO_BIG;
    intptr_t e = r->at == f->file_at ? 0 : os_lseek(f->fd, (int64_t)r->at, 0);
    if (e < 0) return sftp_fail(e);
    if (f->compare) {
        SftpWhy why = same_bytes(f, data);
        if (why) return why;
    } else {
        e = sys_write_all(f->fd, data.p, data.n);
        if (e < 0) return sftp_fail(e);
        fs_progress_bytes(data.n);
    }
    r->at += data.n;
    r->want -= (uint32_t)data.n;
    f->file_at = r->at;
    if (r->at > f->written) f->written = r->at;
    if (r->want) {                                                     /* a short answer is no end: the rest once more, and less in the next requests */
        if (data.n < f->chunk) f->chunk = data.n > CHUNK_MIN ? (uint32_t)data.n : CHUNK_MIN;
        ask_read(f, r);
    } else {
        r->id = 0;
        f->busy--;
    }
    return SFTP_OK;
}

static SftpWhy fetch_all(Fetch *f)
{
    while (f->end == UINT64_MAX || f->busy || (f->tail && f->ask_at < f->end)) {
        ask_more(f);
        uint8_t type;
        uint32_t id, i = 0;
        SftpIn in;
        SftpWhy why = sftp_answer(f->c, &type, &id, &in);
        if (why) return why;
        while (i < READS && f->reads[i].id != id) i++;
        if (i == READS) {
            if (!f->c->stray) return SFTP_PROTO;
            f->c->stray--;
            continue;
        }
        Read *r = &f->reads[i];
        if (type == SSH_FXP_DATA) {
            why = take_data(f, r, &in);
            if (why) return why;
            continue;
        }
        if (type != SSH_FXP_STATUS) return SFTP_PROTO;
        bool end;
        why = sftp_status(f->c, &in, &end);
        if (why || !end) return why ? why : SFTP_PROTO;
        if (r->at < f->end) f->end = r->at;
        r->id = 0;
        f->busy--;
    }
    return f->written > f->end ? SFTP_CHANGED : SFTP_OK;               /* bytes after an end: the file changed meanwhile */
}

SftpWhy sftp_get(SftpConn *c, const char *path, int fd, SftpGet how, uint64_t *at, uint64_t size, uint64_t max)
{
    static Fetch f;
    mem_zero(&f, sizeof f);
    f.c = c;
    f.fd = fd;
    f.compare = how != SFTP_WRITE;
    f.tail = how == SFTP_TAIL;
    f.size = size;
    f.max = max;
    f.chunk = CHUNK;
    f.end = f.tail ? size : UINT64_MAX;
    f.ask_at = f.file_at = at ? *at : 0;
    intptr_t e = os_lseek(fd, (int64_t)f.file_at, 0);
    if (e < 0) return sftp_fail(e);
    SftpWhy why = sftp_open(c, SSH_FXP_OPEN, path, SFTP_READ, &f.h);
    if (why) return why;
    why = fetch_all(&f);
    if (at) {
        *at = f.ask_at;
        for (int i = 0; i < READS; i++)
            if (f.reads[i].id && f.reads[i].at < *at) *at = f.reads[i].at;
    }
    c->stray += f.busy;
    sftp_close(c, &f.h);
    if (!why && f.compare && f.end != size) return sftp_fail(-EBADMSG);
    return why;
}

/* ---- to the server ---- */

/* a WRITE with the next bytes of fd, read to where they are sent from: how many, 0 at the end, or -errno */
static intptr_t ask_write(SftpConn *c, const SftpHandle *h, int fd, uint64_t at)
{
    sftp_ask_handle(c, SSH_FXP_WRITE, h);
    sftp_put_u64(&c->out, at);
    size_t where = c->out.len;
    sftp_put_u32(&c->out, 0);
    intptr_t n = c->out.bad ? -ENOMEM : read_full(fd, c->out.p + c->out.len, WCHUNK);
    if (n <= 0) {                                                      /* no such request */
        c->out.len = c->out.start;
        c->last_id--;
        return n;
    }
    c->out.len = where;
    sftp_put_u32(&c->out, (uint32_t)n);
    c->out.len += (size_t)n;
    sftp_end(&c->out);
    return n;
}

/* rights and times, the flush and the end of the file: 3 answers are due, or 2 without a flush */
static uint32_t ask_finish(SftpConn *c, const SftpHandle *h, SftpAttrs a)
{
    sftp_ask_handle(c, SSH_FXP_FSETSTAT, h);
    sftp_put_attrs(&c->out, a.mode & 0777, a.mtime);
    sftp_end(&c->out);
    if (c->can_flush) {
        (void)sftp_ask(c, SSH_FXP_EXTENDED);
        sftp_put_str(&c->out, SFTP_FLUSH, sizeof SFTP_FLUSH - 1);
        sftp_put_str(&c->out, h->b, h->n);
        sftp_end(&c->out);
    }
    sftp_ask_handle(c, SSH_FXP_CLOSE, h);
    sftp_end(&c->out);
    return c->can_flush ? 3 : 2;
}

SftpWhy sftp_put(SftpConn *c, int fd, const char *path, SftpAttrs a, uint64_t *done)
{
    SftpHandle h;
    SftpIn in;
    uint64_t at = *done, there = 0;                                    /* there: a bit for each WRITE behind *done that was answered */
    intptr_t e = os_lseek(fd, (int64_t)at, 0);
    if (e < 0) return sftp_fail(e);
    SftpWhy why = sftp_open(c, SSH_FXP_OPEN, path, at ? SFTP_OLD : SFTP_NEW, &h);
    if (why) return why;
    uint32_t first = c->last_id + 1, next = first, attrs_id = 0, busy = 0;
    while (!why && (busy || !attrs_id)) {
        while (!attrs_id && busy < WRITES && sftp_room(c) > 2 * WCHUNK) {
            intptr_t n = ask_write(c, &h, fd, at);
            if (n < 0) {
                why = sftp_fail(n);
                break;
            }
            if (!n) {
                attrs_id = c->last_id + 1;
                busy += ask_finish(c, &h, a);
                break;
            }
            at += (uint64_t)n;
            busy++;
            fs_progress_bytes((uint64_t)n);
        }
        if (why) break;
        uint8_t type;
        uint32_t id;
        why = sftp_answer(c, &type, &id, &in);
        if (why) break;                                                /* a cancel: the answers still come */
        if (id < first) {
            if (!c->stray) return SFTP_PROTO;
            c->stray--;
            continue;
        }
        busy--;
        bool end;
        why = type == SSH_FXP_STATUS ? sftp_status(c, &in, &end) : SFTP_PROTO;
        if (!why && end) why = SFTP_PROTO;
        if (why && why != SFTP_PROTO && id == attrs_id) {              /* the bytes are there, rights or times are not */
            why = SFTP_OK;
            if (!g_copy_meta_err) g_copy_meta_err = EPERM;
        }
        if (why || (attrs_id && id >= attrs_id) || id - next >= 64) continue;
        for (there |= 1ull << (id - next); there & 1; there >>= 1, next++) *done += WCHUNK;
    }
    if (!why || *done > at) *done = at;                                /* the last one was shorter */
    c->stray += busy;
    if (!attrs_id) sftp_close(c, &h);
    return why;
}
