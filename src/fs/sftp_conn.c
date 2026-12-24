/* src/fs/sftp_conn.c - `ssh -s host sftp` and the packets on their way (freestanding C23; include/duop_sftp.h).
 *
 * ssh never asks (BatchMode): a host has to work with a key or an agent and be known already. Requests wait in a buffer of ours, so that neither
 * side ever stands with full hands before the other: we go on reading while ssh takes no more. */
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_sftp.h"
#include "duop_string.h"
#include "duop_sys.h"

enum { IN_CAP = SFTP_PACKET_MAX + 262144, OUT_CAP = 1 << 20, LAST_WORDS_MS = 500 };

static void opt(SftpArgs *a, const char *value)
{
    a->a[a->n++] = "-o";
    a->a[a->n++] = value;
}

/* the next folder comes over the same connection: a socket in the folder of sftp_env, when ssh takes its name as it is */
static void share(SftpArgs *a, char **envp, bool login)
{
    const char *run = env_getenv(envp, "DUOP_SFTP_RUN");
    if (!run) run = env_getenv(envp, "XDG_RUNTIME_DIR");
    if (!run || run[0] != '/' || !run[1] || str_len(run) > 41) return;
    for (const char *p = run; *p; p++)
        if (!((uint8_t)(*p - '0') <= 9 || (uint8_t)((*p | 32) - 'a') < 26 || str_chr("/._-", *p))) return;
    (void)str_copy(a->control, "ControlPath=", sizeof a->control);
    (void)str_cat(a->control, run, sizeof a->control);
    (void)str_cat(a->control, "/duop-%C", sizeof a->control);
    opt(a, "ControlMaster=auto");
    opt(a, login ? "ControlPersist=900" : "ControlPersist=60");        /* nobody types a password every minute */
    opt(a, a->control);
}

void sftp_args(SftpArgs *a, const SftpUri *to, char **envp, bool login)
{
    a->n = 0;
    a->control[0] = 0;
    a->a[a->n++] = "ssh";
    a->a[a->n++] = "-T";
    if (login) a->a[a->n++] = "-n";                                    /* questions are asked on the terminal, not on stdin */
    opt(a, login ? "BatchMode=no" : "BatchMode=yes");
    opt(a, login ? "ConnectTimeout=30" : "ConnectTimeout=8");
    opt(a, "ServerAliveInterval=5");
    opt(a, "ClearAllForwardings=yes");
    opt(a, "ForwardAgent=no");
    opt(a, "ForwardX11=no");
    opt(a, "PermitLocalCommand=no");
    share(a, envp, login);
    if (to->user[0]) {
        a->a[a->n++] = "-l";
        a->a[a->n++] = to->user;
    }
    if (to->port[0]) {
        a->a[a->n++] = "-p";
        a->a[a->n++] = to->port;
    }
    a->a[a->n++] = "-s";
    a->a[a->n++] = "--";
    a->a[a->n++] = to->host;
    a->a[a->n++] = "sftp";
    a->a[a->n] = nullptr;
}

[[gnu::noinline]] static int launch(const char *exe, const SftpArgs *a, char **envp, const int fds[3])
{
    int pid = (int)os_fork();
    if (pid) return pid;
    os_mark_child_forked();
    os_sig_reset_pipe();
    if (os_dup2(fds[0], STDIN_FD) >= 0 && os_dup2(fds[1], STDOUT_FD) >= 0 && os_dup2(fds[2], STDERR_FD) >= 0)
        (void)os_execve(exe, (char *const *)(uintptr_t)a->a, envp);
    os_exit(127);
}

/* ssh gave up where it would have asked: such a line stays, whatever a jump host or a second ssh says after it */
static void judge(SftpConn *c)
{
    c->login = c->login || str_contains_ci(c->said, "permission denied") || str_contains_ci(c->said, "host key verification failed")
        || str_contains_ci(c->said, "too many authentication failures");
}

/* the last line ssh prints is the reason when there is one; false once it prints no more */
static bool take_words(SftpConn *c)
{
    char part[512];
    intptr_t n = os_read(c->words, part, sizeof part);
    if (n == -EAGAIN || n == -EINTR) return true;
    if (n <= 0) return false;
    for (intptr_t i = 0; i < n && !c->login; i++) {
        uint8_t b = (uint8_t)part[i];
        if (b == '\n') {
            c->said_all = true;
            judge(c);
            continue;
        }
        if (b == '\r') continue;
        if (c->said_all) c->said_n = 0;
        c->said_all = false;
        if (c->said_n < sizeof c->said - 1) c->said[c->said_n++] = b < 32 || b == 127 ? '?' : (char)b;
        c->said[c->said_n] = 0;
    }
    return true;
}

static SftpWhy ended(SftpConn *c)
{
    int64_t until = os_clock_ms() + LAST_WORDS_MS;
    for (int64_t left; c->words >= 0 && (left = until - os_clock_ms()) > 0;) {
        int r = os_poll_in(c->words, (int)left);
        if (r == 0 || (r > 0 && !take_words(c))) break;
    }
    return SFTP_ENDED;
}

size_t sftp_room(const SftpConn *c) { return c->out.cap - (c->out.len - c->out_at); }

/* what ssh takes now; the rest waits */
static intptr_t send_some(SftpConn *c)
{
    while (c->out_at < c->out.len) {
        intptr_t n = os_write(c->to, c->out.p + c->out_at, c->out.len - c->out_at);
        if (n == -EINTR) continue;
        if (n <= 0) return n;
        c->out_at += (size_t)n;
    }
    c->out_at = c->out.len = 0;
    return 0;
}

/* waits until there is more to read: SFTP_OK, or why there never will be */
static SftpWhy receive(SftpConn *c)
{
    if (c->in_at) {
        mem_move(c->in, c->in + c->in_at, c->in_len - c->in_at);
        c->in_len -= c->in_at;
        c->in_at = 0;
    }
    for (;;) {
        intptr_t w = send_some(c);
        if (w < 0 && w != -EAGAIN) return ended(c);
        intptr_t n = os_read(c->from, c->in + c->in_len, IN_CAP - c->in_len);
        if (n > 0) {
            c->in_len += (size_t)n;
            return SFTP_OK;
        }
        if (n != -EINTR && n != -EAGAIN) return ended(c);
        if (c->stop && c->stop()) return SFTP_CANCELLED;
        const int fds[2] = {c->from, c->words};
        int r = os_poll_many(fds, 2, c->out.len ? 1 : c->stop ? 100 : -1);
        if (r < 0 && r != -EINTR) return ended(c);
        if (r > 0 && (r & 2) && !take_words(c)) {                      /* closed: poll would report it for ever */
            (void)os_close(c->words);
            c->words = -1;
        }
    }
}

SftpWhy sftp_answer(SftpConn *c, uint8_t *type, uint32_t *id, SftpIn *body)
{
    g_sftp_last = c;
    for (;;) {
        int n = sftp_frame(c->in + c->in_at, c->in_len - c->in_at, body);
        if (n < 0) return SFTP_PROTO;
        if (n > 0) {
            c->in_at += (size_t)n;
            break;
        }
        SftpWhy why = receive(c);
        if (why) return why;
    }
    *type = sftp_u8(body);
    *id = sftp_u32(body);
    if (body->bad || (*type != SSH_FXP_VERSION && *id - 1 >= c->last_id)) return SFTP_PROTO;
    return c->heard ? c->heard() : SFTP_OK;
}

uint32_t sftp_ask(SftpConn *c, uint8_t type)
{
    if (c->out_at && c->out.cap - c->out.len < OUT_CAP / 4) {
        c->out.len -= c->out_at;
        mem_move(c->out.p, c->out.p + c->out_at, c->out.len);
        c->out_at = 0;
    }
    sftp_begin(&c->out, type, ++c->last_id);
    return c->last_id;
}

/* the extensions a server names with its version: name and version, one after the other */
static void able(SftpConn *c, SftpIn *in)
{
    while (!in->bad && in->left) {
        SftpStr name = sftp_str(in), version = sftp_str(in);
        if (in->bad || version.n != 1 || version.p[0] != '1') continue;
        if (name.n == sizeof SFTP_REPLACE - 1 && !os_mem_cmp_fast(name.p, SFTP_REPLACE, name.n)) c->can_replace = true;
        if (name.n == sizeof SFTP_FLUSH - 1 && !os_mem_cmp_fast(name.p, SFTP_FLUSH, name.n)) c->can_flush = true;
    }
}

SftpWhy sftp_connect(SftpConn *c, const SftpUri *to, char **envp)
{
    static char exe[PATH_MAX];
    static SftpArgs args;
    int in[2], out[2], err[2];
    g_sftp_last = c;
    (void)str_copy(c->place, to->user, sizeof c->place);
    (void)str_cat(c->place, "@", sizeof c->place);
    (void)str_cat(c->place, to->host, sizeof c->place);
    (void)str_cat(c->place, ":", sizeof c->place);
    (void)str_cat(c->place, to->port, sizeof c->place);
    if (!proc_find(envp, "ssh", exe)) return SFTP_NO_SSH;
    c->in = mem_alloc(IN_CAP);
    c->out.p = mem_alloc(OUT_CAP);
    c->out.cap = OUT_CAP;
    if (!c->in || !c->out.p || os_pipe_cloexec(in) < 0 || os_pipe_cloexec(out) < 0 || os_pipe_cloexec(err) < 0) return sftp_fail(-ENOMEM);
    sftp_args(&args, to, envp, false);
    if (launch(exe, &args, envp, (const int[]){in[0], out[1], err[1]}) < 0) return sftp_fail(-ENOMEM);
    (void)os_close(in[0]);
    (void)os_close(out[1]);
    (void)os_close(err[1]);
    (void)os_fcntl(out[0], F_SETPIPE_SZ, 1 << 20);                      /* ssh hands over a whole packet at once; without it all works, slower */
    (void)os_fcntl(in[1], F_SETPIPE_SZ, 1 << 20);
    c->to = in[1];
    c->from = out[0];
    c->words = err[0];
    if (os_set_nonblock(c->to) < 0 || os_set_nonblock(c->from) < 0 || os_set_nonblock(c->words) < 0) return sftp_fail(-ENOMEM);
    uint8_t type;
    uint32_t version;
    SftpIn body;
    sftp_begin(&c->out, SSH_FXP_INIT, 3);                              /* where others have their number it has the version */
    sftp_end(&c->out);
    SftpWhy why = sftp_answer(c, &type, &version, &body);
    if (why == SFTP_ENDED) judge(c);
    if (why) return why == SFTP_ENDED && c->login && args.control[0] ? SFTP_LOGIN : why;
    if (type != SSH_FXP_VERSION || version < 3) return SFTP_PROTO;
    able(c, &body);
    return SFTP_OK;
}
