/* src/app/cli_arc.c - the archive commands of the command line: duop l|t|x|a without the terminal UI (freestanding C23; include/duop_cli.h).
 *
 *   duop l ARCHIVE                        one line per member in name order: type and permissions, size, local date, name (-> link target)
 *   duop t ARCHIVE...                     every member decoded and checked, nothing written
 *   duop x ARCHIVE [FOLDER [MEMBER...]]   unpack (the current folder by default); a file that is already there is kept, never replaced
 *          [--password-fd N]              l, x, t: the password of an encrypted archive is the first line of descriptor N, else a terminal is asked
 *   duop a ARCHIVE [-C FOLDER] [-0..-9] [--exclude PATTERN]... NAME...   pack; the extension picks the format
 *
 * The same engines as the UI (arc_unpack / arc_test / arc_pack) with the same safety rules. x, t and a run in a forked child that reports
 * into a shared page, exactly like the TaskWorker: Ctrl+C in the terminal makes the parent ask the child to cancel, and the engines then
 * remove their temporary files, so an interrupted run leaves nothing half-done (exit 130). Exit status: 0 done, 1 done but members were
 * skipped, kept or damaged, 2 failed, 64 wrong usage. Messages are LangStrings slots with %1..%9 filled in. */
#include "duop_arc.h"
#include "duop_arcidx.h"
#include "duop_arcvfs.h"
#include "duop_arcpack.h"
#include "duop_arcunpack.h"
#include "duop_cli.h"
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_secret.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "duop_tui.h"
#include "duop_tz.h"
#include "i18n_slots.h"

enum { EX_OK = 0, EX_PARTIAL = 1, EX_FAIL = 2, EX_USAGE = 64, EX_INT = 130, OUT_CAP = 65536 };

typedef struct CliRun {                /* the page a forked run fills (MAP_SHARED) */
    TaskShared shm;
    intptr_t rc;
    ArcUnpackReport ur;
    ArcPackReport pr;
} CliRun;

typedef struct CliJob {
    char cmd;                          /* 'x', 't', 'a' */
    const char *archive, *dst;
    const char *names;                 /* unpack: "\0member\0..."; pack: "base\0name\0..." */
    uint32_t count, level;
    int format;
    const char *exclude;               /* "pattern\0...\0" or NULL */
} CliJob;

static void put(int fd, const char *s) { (void)sys_write_all(fd, s, str_len(s)); }

static const char *dec(char *b, uint64_t v)
{
    b[u64_to_dec(v, b)] = 0;
    return b;
}

typedef struct { uint64_t cp, len; } Utf8Dec;
Utf8Dec utf8_decode(const char *s);
int utf8_char_width(uint32_t cp);

/* a sign nobody sees that turns the text around or hides in it: "photo_<sign>gpj.exe". Accents and the joiners of letters and emoji are no such signs */
static bool hidden(uint32_t cp)
{
    return utf8_char_width(cp) == 0 && !(cp >= 0x300 && cp <= 0x36F) && !(cp >= 0xFE00 && cp <= 0xFE0F) && cp != 0x200C && cp != 0x200D;
}

/* s for a terminal: a name out of an archive can hold control characters, which would be obeyed there. Its length */
static size_t shown(char *out, size_t cap, const char *s)
{
    size_t n = 0;
    for (Utf8Dec d; (d = utf8_decode(s)).len && n + d.len < cap; s += d.len) {
        uint8_t c = (uint8_t)*s;                                       /* alone for a byte that is no UTF-8 */
        uint64_t v = d.len == 1 ? c : d.cp;
        if (v < 0x20 || (v >= 0x7F && v < 0xA0) || hidden((uint32_t)v)) {
            out[n++] = '?';
            continue;
        }
        mem_copy(out + n, s, d.len);
        n += d.len;
    }
    out[n] = 0;
    return n;
}

/* a message slot with %1..%9 replaced by arg[], and a newline */
void cli_say(int fd, uint32_t slot, const char *const *arg, int n)
{
    char out[2048];
    size_t k = 0;
    for (const char *t = i18n_get()->s[slot]; *t && k + 1 < sizeof out; t++) {
        int a = t[0] == '%' && t[1] >= '1' && t[1] <= '9' ? t[1] - '1' : -1;
        if (a < 0 || a >= n) {
            out[k++] = *t;
            continue;
        }
        for (const char *v = arg[a]; *v && k + 1 < sizeof out; v++) out[k++] = *v;
        t++;
    }
    out[k++] = '\n';
    (void)sys_write_all(fd, out, k);
}

/* the words for an error: of the archive as a whole, or of one member */
static const char *why(int64_t err, bool member)
{
    const LangStrings *ls = i18n_get();
    if (member && (err == -EOPNOTSUPP || err == -EACCES)) return ls->s[LS_arc_member_unsupported];
    if (err == -EINVAL || err == -EBADMSG) return ls->s[member ? LS_arc_member_bad : LS_arc_not_archive];
    return fs_errno_message((int)err);
}

static void fail(const char *what, intptr_t err)
{
    put(STDERR_FD, "duop: ");
    put(STDERR_FD, what);
    put(STDERR_FD, ": ");
    bool format = err == -EOPNOTSUPP && arc_detect_file(what) == ARC_UNSUPPORTED;
    put(STDERR_FD, format ? i18n_get()->s[LS_arc_format_unsupported] : why(err, err == -EOPNOTSUPP));
    put(STDERR_FD, "\n");
}

/* ---- l ---- */
typedef struct ListOut { char *buf; size_t n; } ListOut;

static void out_flush(ListOut *o)
{
    (void)sys_write_all(STDOUT_FD, o->buf, o->n);
    o->n = 0;
}

static void out_name(ListOut *o, const char *s) { o->n += shown(o->buf + o->n, OUT_CAP - o->n, s); }

static void out_str(ListOut *o, const char *s) { o->n += str_copy(o->buf + o->n, s, OUT_CAP - o->n); }

static int list_one(void *ctx, const ArcIndex *x, const ArcItem *it)
{
    ListOut *o = ctx;
    if (o->n > OUT_CAP - 2 * PATH_MAX - 96) out_flush(o);
    char perm[16], size[24], date[24];
    format_perms(it->mode & 07777, perm);
    perm[0] = it->flags & ARC_F_DIR ? 'd' : it->flags & ARC_F_SYMLINK ? 'l' : it->flags & ARC_F_HARDLINK ? 'h' : it->flags & ARC_F_SPECIAL ? 'c' : '-';
    size_t sl = u64_to_dec(it->size, size);
    format_datetime_raw(it->mtime + tz_offset_at(it->mtime), date);
    out_str(o, perm);
    for (size_t pad = sl < 12 ? 13 - sl : 1; pad--;) out_str(o, " ");
    size[sl] = 0;
    out_str(o, size);
    out_str(o, " ");
    out_str(o, date);
    out_str(o, " ");
    out_name(o, arc_item_name(x, it));
    const char *link = arc_item_link(x, it);
    if (link) {
        out_str(o, " -> ");
        out_name(o, link);
    }
    out_str(o, "\n");
    return 0;
}

/* asks on the terminal, after a wrong password saying so: 0, -EINVAL (nothing typed), -ECANCELED, another error (no terminal) */
static int ask_password(const char *archive, bool again)
{
    if (again) put(STDERR_FD, i18n_get()->s[LS_err_key]);
    if (again) put(STDERR_FD, "\n");
    return cli_password_ask(archive);
}

static int cmd_list(const char *archive)
{
    ListOut o = {mem_alloc(OUT_CAP), 0};
    if (!o.buf) return EX_FAIL;
    ArcUnpackReport r;
    size_t n;
    bool given = secret_get(&n);
    intptr_t rc = arc_list(archive, list_one, &o, &r);
    for (int tries = 0; !given && tries < 3 && (rc == -ENOKEY || rc == -EKEYREJECTED); tries++) {   /* the names are encrypted: nothing was listed */
        int p = ask_password(archive, tries > 0);
        if (p == -EINVAL) continue;                                    /* an empty line */
        if (p == -ECANCELED) rc = p;
        if (p) break;
        rc = arc_list(archive, list_one, &o, &r);
    }
    out_flush(&o);
    mem_free(o.buf);
    if (rc == -ECANCELED) cli_say(STDERR_FD, LS_cli_arc_cancelled, nullptr, 0);
    else if (rc) fail(archive, rc);
    return rc == -ECANCELED ? EX_INT : rc ? EX_FAIL : r.damaged || r.skipped ? EX_PARTIAL : EX_OK;
}

/* ---- x, t, a: in a forked child ---- */
static intptr_t job_run(CliRun *run, const CliJob *j)
{
    if (j->cmd == 'x') {
        ArcUnpackOpts o = {CONFLICT_ACT_SKIP, 0, 0, ARC_BOMB_FLOOR, ARC_BOMB_RATIO};
        return arc_unpack(j->archive, j->dst, j->names, j->count, &o, &run->ur);
    }
    if (j->cmd == 't') return arc_test(j->archive, &run->ur);
    ArcPackOpts po = {(uint32_t)j->format, j->level, 0, 0, 0, j->exclude, nullptr, nullptr};
    return arc_pack(j->archive, j->names, j->count, &po, &run->pr);
}

/* the job in a child that reports into run; Ctrl+C here asks it to cancel. The result, -EIO when the child died of a signal */
static intptr_t run_forked(CliRun *run, const CliJob *j)
{
    int wake[2] = {-1, -1};
    bool have_pipe = os_pipe_cloexec(wake) == 0;
    int ppid = (int)os_getpid();
    intptr_t pid = os_fork();
    if (pid == 0) {
        os_mark_child_forked();
        os_uring_atfork_reset();
        secret_after_fork();
        os_signals_worker_mode();
        g_fs_progress = &run->shm;
        g_task_parent_pid = ppid;
        run->rc = job_run(run, j);
        os_exit(0);
    }
    int status = 0;
    if (pid < 0) {
        run->rc = job_run(run, j);                                     /* no fork: here, and Ctrl+C simply ends the process */
    } else {
        for (;;) {
            intptr_t w = os_wait4((int)pid, &status, WNOHANG, nullptr);
            if (w == pid || (w < 0 && w != -EINTR)) break;
            if (g_sigterm && !__atomic_load_n(&run->shm.cancel, __ATOMIC_RELAXED)) {
                __atomic_store_n(&run->shm.cancel, 1, __ATOMIC_RELAXED);
                (void)os_kill((int)pid, SIGTERM);                          /* breaks a blocking read; the engine sees the cancel */
            }
            if (have_pipe) (void)os_poll_in(wake[0], 50);
        }
    }
    if (have_pipe) {
        (void)os_close(wake[0]);
        (void)os_close(wake[1]);
    }
    return (status & 0x7f) ? -EIO : run->rc;
}

static void say_skipped(uint64_t n, const char *name, int64_t err)
{
    char b[24], clean[1024];
    const char *a[3] = {dec(b, n), shown(clean, sizeof clean, name) ? clean : "-", why(err, true)};
    cli_say(STDOUT_FD, LS_cli_arc_skipped, a, 3);
}

/* the report of a finished x / t / a: the exit status */
static int report(const CliJob *j, const CliRun *run)
{
    char b[4][24];
    const ArcUnpackReport *u = &run->ur;
    const ArcPackReport *p = &run->pr;
    if (j->cmd == 'a') {
        format_size((int64_t)p->bytes_in, b[3]);
        char out[24];
        format_size((int64_t)p->bytes_out, out);
        const char *a[6] = {j->archive, dec(b[0], p->files), dec(b[1], p->dirs), dec(b[2], p->links), b[3], out};
        cli_say(STDOUT_FD, LS_cli_arc_created, a, 6);
        if (p->excluded) cli_say(STDOUT_FD, LS_cli_arc_excluded, (const char *const[]){dec(b[0], p->excluded)}, 1);
        if (p->skipped) say_skipped(p->skipped, p->first_name, p->first_error);
        return p->skipped || p->changed ? EX_PARTIAL : EX_OK;
    }
    format_size((int64_t)u->bytes, b[3]);
    if (j->cmd == 'x') {
        const char *a[5] = {j->dst, dec(b[0], u->files), dec(b[1], u->dirs), dec(b[2], u->links), b[3]};
        cli_say(STDOUT_FD, LS_cli_arc_unpacked, a, 5);
        if (u->kept) cli_say(STDOUT_FD, LS_cli_arc_kept, (const char *const[]){dec(b[0], u->kept)}, 1);
    } else if (u->skipped) {
        const char *a[3] = {j->archive, dec(b[0], u->skipped), dec(b[1], u->files + u->skipped)};
        cli_say(STDOUT_FD, LS_cli_arc_test_bad, a, 3);
    } else {
        const char *a[3] = {j->archive, dec(b[0], u->files), b[3]};
        cli_say(STDOUT_FD, LS_cli_arc_tested, a, 3);
    }
    if (u->skipped) say_skipped(u->skipped, u->first_name, u->first_error);
    if (u->damaged) cli_say(STDOUT_FD, LS_cli_arc_damaged, nullptr, 0);
    return u->skipped || u->kept || u->damaged ? EX_PARTIAL : EX_OK;
}

/* runs j; an encrypted archive asks for its password on the terminal, three times at most. Without a terminal its encrypted members are left out */
static intptr_t run_asking(CliRun *run, const CliJob *j)
{
    size_t n;
    bool given = j->cmd != 'a' && secret_get(&n);
    g_secret_ask = j->cmd != 'a';
    intptr_t rc = run_forked(run, j);
    for (int tries = 0; !given && tries < 3 && (rc == -ENOKEY || rc == -EKEYREJECTED); tries++) {
        int p = ask_password(j->archive, tries > 0);
        if (p == -ECANCELED) return p;
        if (p == -EINVAL) continue;                                    /* an empty line */
        if (p) g_secret_ask = false;
        mem_zero(run, sizeof *run);
        rc = run_forked(run, j);
        if (p) break;
    }
    if (!given) secret_forget();                                       /* the next archive has its own */
    return rc;
}

static int run_job(const CliJob *j)
{
    CliRun *run = (CliRun *)os_mmap(nullptr, sizeof(CliRun), PROT_READ | PROT_WRITE, MAP_SHARED_ANON, -1, 0);
    if (os_is_err((intptr_t)run)) return EX_FAIL;
    intptr_t rc = run_asking(run, j);
    int ex = EX_OK;
    if (rc == -ECANCELED || (rc && g_sigterm)) {
        cli_say(STDERR_FD, LS_cli_arc_cancelled, nullptr, 0);
        ex = EX_INT;
    } else if (rc == -EEXIST && j->cmd == 'a') {
        put(STDERR_FD, "duop: ");
        put(STDERR_FD, j->archive);
        put(STDERR_FD, ": ");
        cli_say(STDERR_FD, LS_pack_exists, nullptr, 0);
        ex = EX_FAIL;
    } else if (rc) {
        fail(j->archive, rc);
        ex = EX_FAIL;
    } else {
        ex = report(j, run);
    }
    (void)os_munmap(run, sizeof(CliRun));
    return ex;
}

/* ---- the command line ---- */
typedef struct CliArc {
    char cmd;
    const char **pos;                  /* the positional arguments (archive first) */
    uint32_t npos, level;
    const char *base;
    char *exclude;                     /* "pattern\0...\0" */
    size_t exl;
    const char *pass_fd;               /* --password-fd */
    bool help;
    const char *bad;                   /* the first wrong option */
} CliArc;

/* argv[2...]: options and positionals; --lang is taken here as well */
static void parse(CliArc *c, int argc, char **argv)
{
    bool opts = true;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i], *next = i + 1 < argc ? argv[i + 1] : nullptr;
        if (!opts || a[0] != '-' || !a[1]) c->pos[c->npos++] = a;
        else if (!str_cmp(a, "--")) opts = false;
        else if (!str_cmp(a, "-h") || !str_cmp(a, "--help")) c->help = true;
        else if ((!str_cmp(a, "--lang") || !str_cmp(a, "-l")) && next) i++;
        else if (str_starts_with(a, "--lang=")) continue;
        else if (c->cmd != 'a' && str_starts_with(a, "--password-fd=")) c->pass_fd = a + 14;
        else if (c->cmd != 'a' && !str_cmp(a, "--password-fd") && next) c->pass_fd = argv[++i];
        else if (c->cmd == 'a' && a[1] >= '0' && a[1] <= '9' && !a[2]) c->level = (uint32_t)(a[1] - '0');
        else if (c->cmd == 'a' && !str_cmp(a, "-C") && next) c->base = argv[++i];
        else if (c->cmd == 'a' && (!str_cmp(a, "--exclude") || str_starts_with(a, "--exclude=")) && (a[9] || next)) {
            const char *pat = a[9] ? a + 10 : argv[++i];
            c->exl += str_copy(c->exclude + c->exl, pat, PATH_MAX) + 1;
        } else if (!c->bad) c->bad = a;
    }
}

/* a name to pack, relative and without "..": appended to out as is (minus "./" in front and '/' at the end); false when it is not allowed */
static bool pack_name(const char *s, char *out, size_t *n)
{
    while (s[0] == '.' && s[1] == '/') s += 2;
    size_t l = str_len(s);
    while (l > 1 && s[l - 1] == '/') l--;
    if (!l || s[0] == '/') return false;
    for (size_t i = 0; i < l; i++)
        if (s[i] == '.' && s[i + 1] == '.' && (!i || s[i - 1] == '/') && (i + 2 >= l || s[i + 2] == '/')) return false;
    __builtin_memcpy(out + *n, s, l);
    out[*n + l] = 0;
    *n += l + 1;
    return true;
}

static int cmd_pack(CliArc *c, CliJob *j, char *names)
{
    j->format = arc_pack_format(c->pos[0]);
    if (j->format < 0) {
        cli_say(STDERR_FD, LS_pack_format, nullptr, 0);
        return EX_USAGE;
    }
    size_t n = str_copy(names, c->base ? c->base : ".", PATH_MAX) + 1;
    for (uint32_t i = 1; i < c->npos; i++)
        if (!pack_name(c->pos[i], names, &n)) {
            cli_say(STDERR_FD, LS_cli_arc_bad_name, &c->pos[i], 1);
            return EX_USAGE;
        }
    j->names = names;
    j->count = c->npos - 1;
    j->level = c->level;
    j->exclude = c->exl ? c->exclude : nullptr;
    return run_job(j);
}

/* --password-fd: the first line of the descriptor becomes the password */
static bool password_given(const char *s)
{
    int fd = 0;
    for (const char *p = s; *p; p++) {
        if (*p < '0' || *p > '9' || fd > 99999) return false;
        fd = fd * 10 + *p - '0';
    }
    return *s && cli_password_fd(fd) == 0;
}

static int dispatch(CliArc *c, char *names)
{
    if (c->pass_fd && !password_given(c->pass_fd)) {
        const char *what = "--password-fd";
        cli_say(STDERR_FD, LS_cli_arc_bad_option, &what, 1);
        return EX_USAGE;
    }
    CliJob j = {c->cmd, c->pos[0], nullptr, nullptr, 0, 6, 0, nullptr};
    if (c->cmd == 'l') return cmd_list(c->pos[0]);
    if (c->cmd == 'a') return cmd_pack(c, &j, names);
    if (c->cmd == 'x') {
        j.dst = c->npos > 1 ? c->pos[1] : ".";
        size_t n = 1;                                                   /* "" (the archive root), then the members */
        names[0] = 0;
        for (uint32_t i = 2; i < c->npos; i++) n += str_copy(names + n, c->pos[i], PATH_MAX) + 1;
        j.names = names;
        j.count = c->npos > 2 ? c->npos - 2 : 0;
        return run_job(&j);
    }
    int worst = EX_OK;
    for (uint32_t i = 0; i < c->npos; i++) {                            /* t: every archive named */
        j.archive = c->pos[i];
        int ex = run_job(&j);
        worst = ex > worst ? ex : worst;
        if (ex == EX_INT) break;
    }
    return worst;
}

int cli_arc_main(int argc, char **argv, char **envp)
{
    int lang = -1;
    for (int i = 1; i < argc; i++) {
        if ((!str_cmp(argv[i], "--lang") || !str_cmp(argv[i], "-l")) && i + 1 < argc) lang = i18n_find(argv[i + 1]);
        else if (str_starts_with(argv[i], "--lang=")) lang = i18n_find(argv[i] + 7);
    }
    (void)i18n_set_lang(lang >= 0 ? lang : i18n_detect_env(envp));
    if (!str_cmp(argv[1], "--check-config")) return cli_config_check(envp);
    if (!str_cmp(argv[1], "ssh")) return cli_ssh_main(argc, argv);
    size_t room = 0;
    for (int i = 0; i < argc; i++) room += str_len(argv[i]) + 2;
    CliArc c = {argv[1][0], mem_alloc((size_t)argc * sizeof(char *)), 0, 6, nullptr, mem_alloc(room + 2), 0, nullptr, false, nullptr};
    char *names = mem_alloc(room + PATH_MAX + 2);
    int ex = EX_FAIL;
    if (c.pos && c.exclude && names) {
        parse(&c, argc, argv);
        bool need = c.cmd == 'a' ? c.npos >= 2 : c.cmd == 'l' ? c.npos == 1 : c.npos >= 1;
        if (c.help) {
            cli_say(STDOUT_FD, LS_cli_arc_usage, nullptr, 0);
            ex = EX_OK;
        } else if (c.bad || !need) {
            const char *what = c.bad ? c.bad : argv[1];
            cli_say(STDERR_FD, LS_cli_arc_bad_option, &what, 1);
            ex = EX_USAGE;
        } else {
            signals_install();                                          /* Ctrl+C -> g_sigterm: the child is asked to cancel */
            ex = dispatch(&c, names);
        }
    }
    mem_free(c.pos);
    mem_free(c.exclude);
    mem_free(names);
    return ex;
}
