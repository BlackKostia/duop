/* src/fs/sftp_main.c - the built-in provider of sftp://: `duop-vfs-sftp LIST <uri>` and `READ <uri> <file>` (freestanding C23; duop_sftp.h).
 *
 * Runs in a process of its own and gives everything back by ending. An empty line goes out now and then while the server sends: a sign of life,
 * without which pkg_vfs_job.c ends the call. Requests go out in a bunch, so that a distant server costs a few round trips and not thousands. */
#include "duop_fs.h"
#include "duop_pal.h"
#include "duop_sftp.h"
#include "duop_string.h"
#include "duop_sys.h"

enum { READDIRS = 32, STATS = 64, READS = 64, CHUNK = 65536, CHUNK_MIN = 4096, NAME_CAP = 256, ENTRIES_MAX = 100000, ALIVE_MS = 500, LINKS_FIRST = 65536 };

typedef struct Read { uint64_t at; uint32_t id, want; } Read;          /* id 0: free */

static SftpConn g_conn;
static struct {
    char detail[24];
    int64_t alive;
    uint32_t hidden, shown;
    size_t text_n, links_n, links_cap;
    char *links;                                                       /* names of symbolic links as the server has them, each with its 0 */
    char text[65536];                                                  /* whole lines on their way to stdout */
} g;

static SftpWhy fail_errno(int64_t err)
{
    g.detail[u64_to_dec((uint64_t)-err, g.detail)] = 0;
    return SFTP_ERRNO;
}

static SftpWhy flush(void)
{
    intptr_t r = g.text_n ? sys_write_all(STDOUT_FD, g.text, g.text_n) : 0;
    g.text_n = 0;
    return r < 0 ? fail_errno(r) : SFTP_OK;
}

/* the next answer of the server, and a sign of life to Duop */
static SftpWhy next(uint8_t *type, uint32_t *id, SftpIn *in)
{
    SftpWhy why = sftp_answer(&g_conn, type, id, in);
    int64_t now = os_clock_ms();
    if (why || now - g.alive < ALIVE_MS) return why;
    g.alive = now;
    g.text[g.text_n++] = '\n';                                         /* put_line leaves room */
    return flush();
}

/* a STATUS that is no success, as a reason; SFTP_OK at the end of a file or folder */
static SftpWhy refused(SftpIn *in)
{
    uint32_t code = sftp_u32(in);
    SftpStr words = sftp_str(in);
    if (code == SSH_FX_EOF) return SFTP_OK;
    if (code == SSH_FX_NO_FILE) return fail_errno(-ENOENT);
    if (code == SSH_FX_DENIED) return fail_errno(-EACCES);
    size_t n = 0;
    for (; n < words.n && n < sizeof g_conn.said - 1; n++) g_conn.said[n] = words.p[n] < 32 || words.p[n] == 127 ? '?' : (char)words.p[n];
    g_conn.said[n] = 0;
    return SFTP_REFUSED;
}

/* waits for the one answer that is due: SFTP_OK with a body of the type wanted */
static SftpWhy expect(uint8_t want, SftpIn *in)
{
    uint8_t type;
    uint32_t id;
    SftpWhy why = next(&type, &id, in);
    if (why) return why;
    if (id != g_conn.last_id) return SFTP_PROTO;
    if (type == want) return SFTP_OK;
    if (type == SSH_FXP_STATUS) why = refused(in);
    return why ? why : SFTP_PROTO;
}

static SftpWhy get_handle(uint8_t type, const char *path, uint8_t handle[NAME_CAP], uint32_t *n)
{
    SftpIn in;
    (void)sftp_ask(&g_conn, type);
    sftp_put_str(&g_conn.out, path, str_len(path));
    if (type == SSH_FXP_OPEN) {
        sftp_put_u32(&g_conn.out, 1);                                  /* for reading, no attributes */
        sftp_put_u32(&g_conn.out, 0);
    }
    sftp_end(&g_conn.out);
    SftpWhy why = expect(SSH_FXP_HANDLE, &in);
    if (why) return why;
    SftpStr h = sftp_str(&in);
    if (!h.n || h.n > NAME_CAP) return SFTP_PROTO;                     /* the protocol allows 256 bytes */
    mem_copy(handle, h.p, h.n);
    *n = (uint32_t)h.n;
    return SFTP_OK;
}

/* ---- LIST ---- */

static SftpWhy put_line(const char *name, SftpAttrs a, bool dir)
{
    SftpWhy why = g.text_n + NAME_CAP + 64 > sizeof g.text ? flush() : SFTP_OK;
    if (why) return why;
    size_t n = str_len(name);
    char *p = g.text + g.text_n;
    mem_copy(p, name, n);
    p += n;
    *p++ = '\t';
    p += u64_to_dec(a.size > INT64_MAX ? 0 : a.size, p);
    *p++ = '\t';
    p += u64_to_dec(a.mtime, p);
    if (dir) {
        *p++ = '\t';
        *p++ = 'd';
    }
    *p++ = '\n';
    g.text_n = (size_t)(p - g.text);
    return SFTP_OK;
}

static SftpWhy keep_link(SftpStr name)
{
    size_t n = name.n + 1;
    if (n > g.links_cap - g.links_n) {
        size_t cap = g.links_cap ? g.links_cap * 2 : LINKS_FIRST;
        char *more = mem_realloc(g.links, cap);
        if (!more) return fail_errno(-ENOMEM);
        g.links = more;
        g.links_cap = cap;
    }
    mem_copy(g.links + g.links_n, name.p, name.n);
    g.links_n += n;
    g.links[g.links_n - 1] = 0;
    return SFTP_OK;
}

static SftpWhy take_names(SftpIn *in)
{
    for (uint32_t left = sftp_u32(in); left; left--) {
        char name[NAME_CAP];
        SftpStr raw = sftp_str(in), text = sftp_str(in);
        SftpAttrs a = sftp_attrs(in);
        if (in->bad) return SFTP_PROTO;
        if (raw.n && raw.n < 3 && raw.p[0] == '.' && raw.p[raw.n - 1] == '.') continue;
        if (g.shown >= ENTRIES_MAX || !sftp_name_encode(raw.p, raw.n, name, sizeof name)) {
            if (++g.hidden > 10 * ENTRIES_MAX) return SFTP_PROTO;      /* a folder without an end */
            continue;
        }
        g.shown++;
        bool dir = a.mode ? (a.mode & S_IFMT) == S_IFDIR : text.n && text.p[0] == 'd';
        SftpWhy why = (a.mode & S_IFMT) == S_IFLNK ? keep_link(raw) : put_line(name, a, dir);
        if (why) return why;
    }
    return SFTP_OK;
}

/* a link shows as what it leads to, or as itself */
static SftpWhy follow_links(const char *folder)
{
    struct { uint32_t id; const char *name; } open[STATS] = {};
    size_t at = 0;
    uint32_t busy = 0;
    static char full[PATH_MAX];
    char name[NAME_CAP];
    while (busy || at < g.links_n) {
        for (uint32_t i = 0; i < STATS && at < g.links_n; i++) {
            if (open[i].id) continue;
            const char *raw = g.links + at;
            at += str_len(raw) + 1;
            if (path_join(full, folder, raw, PATH_MAX) < 0) {
                g.hidden++;
                continue;
            }
            open[i].id = sftp_ask(&g_conn, SSH_FXP_STAT);
            open[i].name = raw;
            busy++;
            sftp_put_str(&g_conn.out, full, str_len(full));
            sftp_end(&g_conn.out);
        }
        if (!busy) break;
        uint8_t type;
        uint32_t id, i = 0;
        SftpIn in;
        SftpWhy why = next(&type, &id, &in);
        if (why) return why;
        while (i < STATS && open[i].id != id) i++;
        if (i == STATS) return SFTP_PROTO;
        SftpAttrs a = type == SSH_FXP_ATTRS ? sftp_attrs(&in) : (SftpAttrs){};
        if (in.bad) return SFTP_PROTO;
        (void)sftp_name_encode((const uint8_t *)open[i].name, str_len(open[i].name), name, sizeof name);
        why = put_line(name, a, (a.mode & S_IFMT) == S_IFDIR);
        if (why) return why;
        open[i].id = 0;
        busy--;
    }
    return SFTP_OK;
}

static SftpWhy list(const SftpUri *uri)
{
    uint8_t handle[NAME_CAP], type;
    uint32_t n, busy = 0, id;
    SftpWhy why = get_handle(SSH_FXP_OPENDIR, uri->path, handle, &n);
    for (bool end = false; !why && (busy || !end);) {
        for (; !end && busy < READDIRS; busy++) {
            (void)sftp_ask(&g_conn, SSH_FXP_READDIR);
            sftp_put_str(&g_conn.out, handle, n);
            sftp_end(&g_conn.out);
        }
        SftpIn in;
        why = next(&type, &id, &in);
        if (why) break;
        busy--;
        if (type == SSH_FXP_NAME) why = take_names(&in);
        else if (type != SSH_FXP_STATUS) why = SFTP_PROTO;
        else if (!(why = refused(&in))) end = true;
    }
    return why ? why : follow_links(uri->path);
}

/* `sftp://` itself: the names in ~/.ssh/config that are no patterns */
static SftpWhy list_hosts(char **envp)
{
    static char text[1 << 18];
    static char path[PATH_MAX];
    const char *home = env_getenv(envp, "HOME");
    size_t len = 0, seen = 0;                                          /* the hosts so far are in g.text, one line each */
    if (!home || path_join(path, home, ".ssh/config", PATH_MAX) < 0 || fs_read_file_head(path, text, sizeof text - 1, &len) < 0) return SFTP_OK;
    text[len] = 0;
    for (char *p = text; *p;) {
        while (*p == ' ' || *p == '\t') p++;
        char *word = p;
        while (*p && !str_chr(" \t=\r\n", *p)) p++;
        bool host = p - word == 4 && *p != '\n';
        for (int i = 0; host && i < 4; i++) host = (word[i] | 32) == "host"[i];
        while (*p && *p != '\n') {
            while (*p && str_chr(" \t=\r", *p)) p++;
            word = p;
            while (*p && !str_chr(" \t=\r\n", *p)) p++;
            char stop = *p, line[NAME_CAP + 8];
            *p = 0;
            if (host && p > word && p - word < NAME_CAP && sftp_host_ok(word)) {
                (void)str_copy(line, word, sizeof line);
                (void)str_cat(line, "\t0\t0\td\n", sizeof line);
                g.text[g.text_n] = 0;
                for (seen = 0; seen < g.text_n && !str_starts_with(g.text + seen, line); seen++)
                    while (g.text[seen] != '\n') seen++;
                if (seen >= g.text_n && g.text_n + sizeof line < sizeof g.text) g.text_n += str_copy(g.text + g.text_n, line, sizeof line);
            }
            *p = stop;
        }
        if (*p) p++;
    }
    return SFTP_OK;
}

/* ---- READ ---- */

typedef struct Fetch {
    Read reads[READS];
    uint8_t handle[NAME_CAP];
    uint32_t handle_n, busy, chunk;                                    /* chunk: as much as the server gives at once, as far as we know */
    int32_t fd;
    uint64_t size, ask_at, written, end, max;                          /* size: what the server said; end: what it is, once known */
    uint64_t file_at;                                                  /* where the next write lands */
} Fetch;

static void ask_read(Fetch *f, Read *r)
{
    r->id = sftp_ask(&g_conn, SSH_FXP_READ);
    sftp_put_str(&g_conn.out, f->handle, f->handle_n);
    sftp_put_u64(&g_conn.out, r->at);
    sftp_put_u32(&g_conn.out, r->want);
    sftp_end(&g_conn.out);
}

/* many at once up to the size the server gave, then one after the other until it says that there is no more */
static void ask_more(Fetch *f)
{
    for (int i = 0; i < READS && f->end == UINT64_MAX && (!f->busy || f->ask_at < f->size); i++) {
        if (f->reads[i].id) continue;
        f->reads[i] = (Read){f->ask_at, 0, f->chunk};
        ask_read(f, &f->reads[i]);
        f->ask_at += f->chunk;
        f->busy++;
    }
}

static SftpWhy take_data(Fetch *f, Read *r, SftpIn *in)
{
    SftpStr data = sftp_str(in);
    if (!data.n || data.n > r->want) return SFTP_PROTO;
    if (r->at + data.n > f->max) {
        g.detail[u64_to_dec(f->max >> 20, g.detail)] = 0;
        return SFTP_TOO_BIG;
    }
    intptr_t e = r->at == f->file_at ? 0 : os_lseek(f->fd, (int64_t)r->at, 0);
    if (e >= 0) e = sys_write_all(f->fd, data.p, data.n);
    if (e < 0) return fail_errno(e);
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

static SftpWhy copy_all(Fetch *f)
{
    while (f->end == UINT64_MAX || f->busy) {
        ask_more(f);
        uint8_t type;
        uint32_t id, i = 0;
        SftpIn in;
        SftpWhy why = next(&type, &id, &in);
        if (why) return why;
        while (i < READS && f->reads[i].id != id) i++;
        if (i == READS) return SFTP_PROTO;
        Read *r = &f->reads[i];
        if (type == SSH_FXP_DATA) {
            why = take_data(f, r, &in);
            if (why) return why;
            continue;
        }
        if (type != SSH_FXP_STATUS) return SFTP_PROTO;
        why = refused(&in);
        if (why) return why;
        if (r->at < f->end) f->end = r->at;
        r->id = 0;
        f->busy--;
    }
    return f->written > f->end ? SFTP_CHANGED : SFTP_OK;               /* bytes after an end: the file changed meanwhile */
}

static SftpWhy fetch(const SftpUri *uri, const char *to, char **envp)
{
    static Fetch f;
    SftpIn in;
    (void)sftp_ask(&g_conn, SSH_FXP_STAT);
    sftp_put_str(&g_conn.out, uri->path, str_len(uri->path));
    sftp_end(&g_conn.out);
    SftpWhy why = expect(SSH_FXP_ATTRS, &in);
    if (why) return why;
    SftpAttrs a = sftp_attrs(&in);
    if (in.bad) return SFTP_PROTO;
    if (a.mode && (a.mode & S_IFMT) != S_IFREG) return SFTP_NOT_FILE;  /* reading a pipe or a device might never end */
    why = get_handle(SSH_FXP_OPEN, uri->path, f.handle, &f.handle_n);
    if (why) return why;
    const char *p = env_getenv(envp, "DUOP_VFS_MAX_MB");
    uint64_t mb = 0;
    for (; p && (uint8_t)(*p - '0') <= 9 && mb < 1 << 20; p++) mb = mb * 10 + (uint64_t)(*p - '0');
    f.max = (mb ? mb : 256) << 20;
    f.size = a.size;
    f.chunk = CHUNK;
    f.end = UINT64_MAX;
    intptr_t fd = os_openat(AT_FDCWD, to, O_WRONLY | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0);
    if (fd < 0) return fail_errno(fd);
    f.fd = (int32_t)fd;
    why = copy_all(&f);
    intptr_t e = os_close(f.fd);                                       /* a full disk may be reported only here */
    return !why && e < 0 ? fail_errno(e) : why;
}

int sftp_main(int argc, char **argv, char **envp)
{
    static SftpUri uri;
    bool read = argc == 4 && !str_cmp(argv[1], "READ");
    if (argc == 5 && !str_cmp(argv[1], "LOGIN")) return sftp_uri_parse(argv[2], &uri) && uri.host[0] ? sftp_login_main(&uri, envp, argv[3], argv[4]) : 1;
    if (!read && !(argc == 3 && !str_cmp(argv[1], "LIST"))) return 2;
    SftpWhy why = SFTP_ADDRESS;
    g.alive = os_clock_ms();
    if (sftp_uri_parse(argv[2], &uri) && (uri.host[0] || (!read && !uri.path[1]))) {
        if (!uri.host[0]) why = list_hosts(envp);
        else if (!(why = sftp_connect(&g_conn, &uri, envp))) why = read ? fetch(&uri, argv[3], envp) : list(&uri);
        if (!why) why = flush();
    }
    if (!why && !g.hidden) return 0;
    char line[320] = "sftp:";
    bool said = why == SFTP_ENDED || why == SFTP_REFUSED || why == SFTP_LOGIN;
    if (!why) g.detail[u64_to_dec(g.hidden, g.detail)] = 0;
    line[5 + u64_to_dec(why ? why : SFTP_HIDDEN, line + 5)] = 0;
    (void)str_cat(line, ":", sizeof line);
    (void)str_cat(line, said ? g_conn.said : g.detail, sizeof line);
    (void)str_cat(line, "\n", sizeof line);
    (void)sys_write_all(STDERR_FD, line, str_len(line));
    return why ? 1 : 0;
}
