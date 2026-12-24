/* src/fs/sftp_client.c - single requests to an SFTP server and what its answers mean (freestanding C23; include/duop_sftp.h).
 *
 * Every function here asks one thing and waits for the answer. An answer that belongs to a request given up earlier (SftpConn.stray) is passed over. */
#include "duop_fs.h"
#include "duop_pal.h"
#include "duop_sftp.h"
#include "duop_string.h"

enum { READDIRS = 32 };

int g_sftp_errno;
SftpConn *g_sftp_last;

SftpWhy sftp_fail(intptr_t err)
{
    g_sftp_errno = (int)-err;
    return SFTP_ERRNO;
}

/* a STATUS as a reason: SFTP_OK for a success, and at the end of a file or folder (*end) */
SftpWhy sftp_status(SftpConn *c, SftpIn *in, bool *end)
{
    uint32_t code = sftp_u32(in);
    SftpStr words = sftp_str(in);
    *end = code == SSH_FX_EOF;
    if (code == SSH_FX_OK || code == SSH_FX_EOF) return SFTP_OK;
    if (code == SSH_FX_NO_FILE) return sftp_fail(-ENOENT);
    if (code == SSH_FX_DENIED) return sftp_fail(-EACCES);
    size_t n = 0;
    for (; n < words.n && n < sizeof c->said - 1; n++) c->said[n] = words.p[n] < 32 || words.p[n] == 127 ? '?' : (char)words.p[n];
    c->said[n] = 0;
    return SFTP_REFUSED;
}

/* a cancel or a failure still wants to end in order: what was sent before is answered first, on a slow line that takes its time. So the server may be
 * silent for CALM_MS, and all of it takes no more than CALM_ALL_MS */
enum { CALM_MS = 2000, CALM_ALL_MS = 20000 };
static int64_t g_calm_until, g_calm_end;
static bool calm_over(void)
{
    int64_t now = os_clock_ms();
    return now > g_calm_until || now > g_calm_end;
}

SftpWhy sftp_wait(SftpConn *c, uint8_t want, SftpIn *in)
{
    uint8_t type;
    uint32_t id;
    for (;;) {
        SftpWhy why = sftp_answer(c, &type, &id, in);
        if (why) {
            c->stray++;                                                /* after a cancel it still comes */
            return why;
        }
        if (c->stop == calm_over) g_calm_until = os_clock_ms() + CALM_MS;
        if (id == c->last_id) break;
        if (!c->stray) return SFTP_PROTO;
        c->stray--;
    }
    if (type == want && want != SSH_FXP_STATUS) return SFTP_OK;
    if (type != SSH_FXP_STATUS) return SFTP_PROTO;
    bool end;
    SftpWhy why = sftp_status(c, in, &end);
    return why ? why : want == SSH_FXP_STATUS && !end ? SFTP_OK : SFTP_PROTO;
}

void sftp_line(char *out, size_t cap, SftpWhy why, uint64_t detail)
{
    char num[24];
    bool words = why == SFTP_ENDED || why == SFTP_REFUSED || why == SFTP_LOGIN;
    (void)str_copy(out, "sftp:", cap);
    num[u64_to_dec(why, num)] = 0;
    (void)str_cat(out, num, cap);
    (void)str_cat(out, ":", cap);
    num[u64_to_dec(why == SFTP_ERRNO ? (uint64_t)g_sftp_errno : detail, num)] = 0;
    (void)str_cat(out, words ? g_sftp_last->said : num, cap);
}

void sftp_calm(SftpConn *c)
{
    if (c->stop == calm_over) return;
    g_calm_until = os_clock_ms() + CALM_MS;
    g_calm_end = os_clock_ms() + CALM_ALL_MS;
    c->stop = calm_over;
}

SftpWhy sftp_open(SftpConn *c, uint8_t type, const char *path, bool create, SftpHandle *h)
{
    SftpIn in;
    (void)sftp_ask(c, type);
    sftp_put_str(&c->out, path, str_len(path));
    if (type == SSH_FXP_OPEN) {
        sftp_put_u32(&c->out, create ? 0x2A : 1);                      /* write, create, only a new one : read */
        sftp_put_u32(&c->out, create ? SFTP_HAS_MODE : 0);
        if (create) sftp_put_u32(&c->out, 0600);
    }
    sftp_end(&c->out);
    SftpWhy why = sftp_wait(c, SSH_FXP_HANDLE, &in);
    if (why) return why;
    SftpStr s = sftp_str(&in);
    if (!s.n || s.n > sizeof h->b) return SFTP_PROTO;                  /* the protocol allows 256 bytes */
    mem_copy(h->b, s.p, s.n);
    h->n = (uint32_t)s.n;
    return SFTP_OK;
}

void sftp_ask_handle(SftpConn *c, uint8_t type, const SftpHandle *h)
{
    (void)sftp_ask(c, type);
    sftp_put_str(&c->out, h->b, h->n);
}

/* nobody waits for the answer */
void sftp_close(SftpConn *c, const SftpHandle *h)
{
    sftp_ask_handle(c, SSH_FXP_CLOSE, h);
    sftp_end(&c->out);
    c->stray++;
}

SftpWhy sftp_stat(SftpConn *c, const char *path, bool follow, SftpAttrs *a)
{
    SftpIn in;
    (void)sftp_ask(c, follow ? SSH_FXP_STAT : SSH_FXP_LSTAT);
    sftp_put_str(&c->out, path, str_len(path));
    sftp_end(&c->out);
    SftpWhy why = sftp_wait(c, SSH_FXP_ATTRS, &in);
    if (why) return why;
    *a = sftp_attrs(&in);
    return in.bad ? SFTP_PROTO : SFTP_OK;
}

SftpWhy sftp_do(SftpConn *c, uint8_t type, const char *path, const char *second)
{
    SftpIn in;
    (void)sftp_ask(c, type);
    if (type == SSH_FXP_EXTENDED) sftp_put_str(&c->out, SFTP_REPLACE, sizeof SFTP_REPLACE - 1);
    sftp_put_str(&c->out, path, str_len(path));
    if (second) sftp_put_str(&c->out, second, str_len(second));
    sftp_end(&c->out);
    return sftp_wait(c, SSH_FXP_STATUS, &in);
}

void sftp_put_attrs(SftpOut *out, uint32_t mode, uint32_t mtime)
{
    sftp_put_u32(out, SFTP_HAS_MODE | SFTP_HAS_TIMES);
    sftp_put_u32(out, mode);
    sftp_put_u32(out, mtime);
    sftp_put_u32(out, mtime);
}

SftpWhy sftp_mkdir(SftpConn *c, const char *path, uint32_t mode)
{
    SftpIn in;
    (void)sftp_ask(c, SSH_FXP_MKDIR);
    sftp_put_str(&c->out, path, str_len(path));
    sftp_put_u32(&c->out, SFTP_HAS_MODE);
    sftp_put_u32(&c->out, mode);
    sftp_end(&c->out);
    return sftp_wait(c, SSH_FXP_STATUS, &in);
}

SftpWhy sftp_set(SftpConn *c, const char *path, uint32_t has, uint32_t a, uint32_t b, uint32_t d)
{
    SftpIn in;
    (void)sftp_ask(c, SSH_FXP_SETSTAT);
    sftp_put_str(&c->out, path, str_len(path));
    sftp_put_u32(&c->out, has);
    sftp_put_u32(&c->out, a);
    if (has != SFTP_HAS_MODE) sftp_put_u32(&c->out, b);
    if (has == (SFTP_HAS_MODE | SFTP_HAS_TIMES)) sftp_put_u32(&c->out, d);
    sftp_end(&c->out);
    return sftp_wait(c, SSH_FXP_STATUS, &in);
}

SftpWhy sftp_name_of(SftpConn *c, uint8_t type, const char *path, char *out, size_t cap)
{
    SftpIn in;
    (void)sftp_ask(c, type);
    sftp_put_str(&c->out, path, str_len(path));
    sftp_end(&c->out);
    SftpWhy why = sftp_wait(c, SSH_FXP_NAME, &in);
    if (why) return why;
    uint32_t count = sftp_u32(&in);
    SftpStr s = sftp_str(&in);
    if (in.bad || count != 1 || !s.n || s.n >= cap) return SFTP_PROTO;
    for (size_t i = 0; i < s.n; i++)
        if (!(out[i] = (char)s.p[i])) return SFTP_PROTO;
    out[s.n] = 0;
    return SFTP_OK;
}

SftpWhy sftp_each(SftpConn *c, const char *path, SftpWhy (*take)(void *ctx, SftpStr name, SftpStr text, SftpAttrs a), void *ctx)
{
    SftpHandle h;
    uint32_t busy = 0;
    SftpWhy why = sftp_open(c, SSH_FXP_OPENDIR, path, false, &h);
    if (why) return why;
    uint32_t first = c->last_id + 1;
    for (bool end = false; !why && (busy || !end);) {
        for (; !end && busy < READDIRS; busy++) {
            sftp_ask_handle(c, SSH_FXP_READDIR, &h);
            sftp_end(&c->out);
        }
        uint8_t type;
        uint32_t id;
        SftpIn in;
        why = sftp_answer(c, &type, &id, &in);
        if (why) break;
        if (id < first) {                                              /* of a request before these */
            if (!c->stray) return SFTP_PROTO;
            c->stray--;
            continue;
        }
        busy--;
        if (type == SSH_FXP_NAME) {
            for (uint32_t left = sftp_u32(&in); left && !why; left--) {
                SftpStr name = sftp_str(&in), text = sftp_str(&in);
                SftpAttrs a = sftp_attrs(&in);
                why = in.bad ? SFTP_PROTO : take(ctx, name, text, a);
            }
        } else if (type != SSH_FXP_STATUS) {
            why = SFTP_PROTO;
        } else {
            bool over;
            why = sftp_status(c, &in, &over);
            if (!why && !over) why = SFTP_PROTO;
            end = end || over;
        }
    }
    c->stray += busy;
    sftp_close(c, &h);
    return why;
}
