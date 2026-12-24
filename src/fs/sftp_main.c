/* src/fs/sftp_main.c - the built-in provider of sftp://: `duop-vfs-sftp LIST <uri>` and `READ <uri> <file>` (freestanding C23; duop_sftp.h).
 *
 * Runs in a process of its own and gives everything back by ending. An empty line goes out now and then while the server sends: a sign of life,
 * without which pkg_vfs_job.c ends the call. Requests go out in a bunch, so that a distant server costs a few round trips and not thousands. */
#include "duop_fs.h"
#include "duop_pal.h"
#include "duop_sftp.h"
#include "duop_string.h"
#include "duop_sys.h"

enum { STATS = 64, NAME_CAP = 256, ENTRIES_MAX = 100000, ALIVE_MS = 500, LINKS_FIRST = 65536 };

static SftpConn g_conn;
static struct {
    int64_t alive;
    uint32_t hidden, shown;
    size_t text_n, links_n, links_cap;
    char *links;                                                       /* names of symbolic links as the server has them, each with its 0 */
    char text[65536];                                                  /* whole lines on their way to stdout */
} g;

static SftpWhy flush(void)
{
    intptr_t r = g.text_n ? sys_write_all(STDOUT_FD, g.text, g.text_n) : 0;
    g.text_n = 0;
    return r < 0 ? sftp_fail(r) : SFTP_OK;
}

/* the server sends: a sign of life to Duop */
static SftpWhy alive(void)
{
    int64_t now = os_clock_ms();
    if (now - g.alive < ALIVE_MS) return SFTP_OK;
    g.alive = now;
    g.text[g.text_n++] = '\n';                                         /* put_line leaves room */
    return flush();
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
    if (a.mode) {
        *p++ = '\t';
        *p++ = dir ? 'd' : 'f';
        *p++ = '\t';
        p += u64_to_dec(a.mode & 07777, p);
    } else if (dir) {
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
        if (!more) return sftp_fail(-ENOMEM);
        g.links = more;
        g.links_cap = cap;
    }
    mem_copy(g.links + g.links_n, name.p, name.n);
    g.links_n += n;
    g.links[g.links_n - 1] = 0;
    return SFTP_OK;
}

static SftpWhy take_name(void *ctx, SftpStr raw, SftpStr text, SftpAttrs a)
{
    char name[NAME_CAP];
    (void)ctx;
    if (raw.n && raw.n < 3 && raw.p[0] == '.' && raw.p[raw.n - 1] == '.') return SFTP_OK;
    if (g.shown >= ENTRIES_MAX || !sftp_name_encode(raw.p, raw.n, name, sizeof name))
        return ++g.hidden > 10 * ENTRIES_MAX ? SFTP_PROTO : SFTP_OK;   /* a folder without an end */
    g.shown++;
    bool dir = a.mode ? (a.mode & S_IFMT) == S_IFDIR : text.n && text.p[0] == 'd';
    return (a.mode & S_IFMT) == S_IFLNK ? keep_link(raw) : put_line(name, a, dir);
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
        SftpWhy why = sftp_answer(&g_conn, &type, &id, &in);
        if (why) return why;
        while (i < STATS && open[i].id != id) i++;
        if (i == STATS) {                                              /* the end of the folder that was read before */
            if (!g_conn.stray) return SFTP_PROTO;
            g_conn.stray--;
            continue;
        }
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
    SftpWhy why = sftp_each(&g_conn, uri->path, take_name, nullptr);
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

static uint64_t g_max;

static SftpWhy fetch(const SftpUri *uri, const char *to, char **envp)
{
    SftpAttrs a;
    SftpWhy why = sftp_stat(&g_conn, uri->path, true, &a);
    if (why) return why;
    if (a.mode && (a.mode & S_IFMT) != S_IFREG) return SFTP_NOT_FILE;  /* reading a pipe or a device might never end */
    const char *p = env_getenv(envp, "DUOP_VFS_MAX_MB");
    uint64_t mb = 0;
    for (; p && (uint8_t)(*p - '0') <= 9 && mb < 1 << 20; p++) mb = mb * 10 + (uint64_t)(*p - '0');
    g_max = mb ? mb : 256;
    intptr_t fd = os_openat(AT_FDCWD, to, O_WRONLY | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0);
    if (fd < 0) return sftp_fail(fd);
    why = sftp_get(&g_conn, uri->path, (int)fd, SFTP_WRITE, nullptr, a.size, g_max << 20);
    intptr_t e = os_close((int)fd);                                    /* a full disk may be reported only here */
    return !why && e < 0 ? sftp_fail(e) : why;
}

int sftp_main(int argc, char **argv, char **envp)
{
    static SftpUri uri;
    bool read = argc == 4 && !str_cmp(argv[1], "READ");
    if (argc == 5 && !str_cmp(argv[1], "LOGIN")) return sftp_uri_parse(argv[2], &uri) && uri.host[0] ? sftp_login_main(&uri, envp, argv[3], argv[4]) : 1;
    if (!read && !(argc == 3 && !str_cmp(argv[1], "LIST"))) return 2;
    SftpWhy why = SFTP_ADDRESS;
    g.alive = os_clock_ms();
    g_conn.heard = alive;
    if (sftp_uri_parse(argv[2], &uri) && (uri.host[0] || (!read && !uri.path[1]))) {
        if (!uri.host[0]) why = list_hosts(envp);
        else if (!(why = sftp_connect(&g_conn, &uri, envp))) why = read ? fetch(&uri, argv[3], envp) : list(&uri);
        if (!why) why = flush();
    }
    if (!why && !g.hidden) return 0;
    char line[320];
    sftp_line(line, sizeof line - 1, why ? why : SFTP_HIDDEN, why ? g_max : g.hidden);
    (void)str_cat(line, "\n", sizeof line);
    (void)sys_write_all(STDERR_FD, line, str_len(line));
    return why ? 1 : 0;
}
