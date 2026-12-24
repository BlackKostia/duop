/* src/fs/vfs_call.c - the background worker calls a provider package (freestanding C23; src/fs/vfs_tree.h, the contract: docs/EXTENSIONS_GUIDE.md).
 *
 * The worker may wait, but not longer than the user wants: a cancel ends the provider with all that it started. Names in a listing are data: only
 * what can be the name of an entry is taken. A provider that has more to say about a listing than the listing itself has not shown everything. */
#include "duop_fs.h"
#include "duop_oop.h"
#include "duop_pal.h"
#include "duop_string.h"
#include "duop_sys.h"
#include "i18n_slots.h"
#include "duop_tui.h"
#include "vfs_tree.h"

enum { ENV_MAX = 4096, LOOK_MS = 100, MANIFEST_MAX = 4096 };

static VfsJob g_job;
static char *g_env[ENV_MAX + 2];
static char g_words[256];
static uint64_t g_seen;                    /* bytes of this call that are counted already */

bool vfs_uri(const char *text)
{
    const char *p = text;
    while (*p && *p != ':' && *p != '/') p++;
    return p != text && str_starts_with(p, "://") && !str_starts_with(text, "sftp://");
}

/* ---- what a package can do: `caps = write, mkdir, remove, rename` of its manifest ---- */

static uint32_t caps_of(const char *p, const char *end)
{
    static const char *const word[] = {"write", "mkdir", "remove", "rename"};
    uint32_t can = 0;
    while (p < end) {
        char w[16];
        size_t n = 0;
        while (p < end && (*p == ' ' || *p == '\t' || *p == ',' || *p == '\r')) p++;
        for (; p < end && *p != ' ' && *p != '\t' && *p != ',' && *p != '\r'; p++)
            if (n < sizeof w - 1) w[n++] = *p;
        w[n] = 0;
        for (uint32_t i = 0; i < 4; i++)
            if (!str_cmp(w, word[i])) can |= VFS_CAN_WRITE << i;
    }
    return can;
}

uint32_t vfs_caps(char **envp, const char *uri)
{
    char *mem = mem_alloc(2 * PATH_MAX + MANIFEST_MAX);
    if (!mem) return 0;
    char *root = mem, *exe = mem + PATH_MAX, *man = exe + PATH_MAX;
    uint32_t can = 0;
    size_t len = 0;
    pkg_get_root(envp, root, PATH_MAX);
    if (vfs_uri(uri) && pkg_vfs_find_by_uri(envp, uri, exe) == 0) {
        can = VFS_CAN_READ;
        size_t n = str_len(root);
        while (exe[n] == '/') n++;
        while (exe[n] && exe[n] != '/') n++;                           /* the folder of the package */
        exe[n] = 0;
        if (path_join(exe, exe, "manifest.ini", PATH_MAX) < 0 || fs_read_file_head(exe, man, MANIFEST_MAX, &len) < 0) len = 0;
    }
    for (const char *p = man, *end = man + len; p < end;) {
        const char *eol = p, *k = p;
        while (eol < end && *eol != '\n') eol++;
        while (k < eol && (*k == ' ' || *k == '\t')) k++;
        if (eol - k > 4 && k[0] == 'c' && k[1] == 'a' && k[2] == 'p' && k[3] == 's') {
            for (k += 4; k < eol && (*k == ' ' || *k == '\t'); k++) {}
            if (k < eol && *k == '=') can |= caps_of(k + 1, eol);
        }
        p = eol + 1;
    }
    mem_free(mem);
    return can;
}

/* ---- the call ---- */

void vfs_begin(char **envp)
{
    size_t n = 0;
    g_env[n++] = (char *)(uintptr_t)"DUOP_VFS_JOB=1";                  /* the user decides how long it takes, not the provider */
    for (; *envp && n < ENV_MAX; envp++)
        if (!str_starts_with(*envp, "DUOP_VFS_JOB=")) g_env[n++] = *envp;
    g_env[n] = nullptr;
}

const char *vfs_words(void) { return g_words; }

static void count(uint64_t now)
{
    if (now <= g_seen) return;
    fs_progress_bytes(now - g_seen);
    g_seen = now;
}

/* file: grows while it is read */
static SftpWhy call(const char *cmd, const char *uri, const char *a, const char *b, const char *file)
{
    FileStat st;
    g_seen = 0;
    g_words[0] = 0;
    if (fs_progress_cancelled()) return SFTP_CANCELLED;
    int r = vfs_job_call(&g_job, g_env, cmd, uri, a, b);
    if (r < 0) return sftp_fail(r);
    while (!vfs_job_poll(&g_job)) {
        if (fs_progress_cancelled()) {
            vfs_job_stop(&g_job);
            return SFTP_CANCELLED;
        }
        count(file && os_statat(AT_FDCWD, file, &st, 0) >= 0 ? (uint64_t)st.size : g_job.counted);
        int t = vfs_job_timeout(&g_job);
        (void)os_poll_in(g_job.fd, t < 0 || t > LOOK_MS ? LOOK_MS : t);
    }
    if (g_job.state == VFS_DONE) {
        (void)str_copy(g_words, g_job.why, sizeof g_words);
        return SFTP_OK;
    }
    (void)str_copy(g_words, g_job.why[0] ? g_job.why : i18n_get()->s[LS_vfs_err], sizeof g_words);
    return g_job.code == VFS_STATUS_EXISTS ? sftp_fail(-EEXIST) : SFTP_REFUSED;
}

SftpWhy vfs_call(const char *cmd, const char *uri, const char *a, const char *b) { return call(cmd, uri, a, b, nullptr); }

SftpWhy vfs_read(const char *uri, const char *file)
{
    FileStat st;
    SftpWhy why = call("READ", uri, file, nullptr, file);
    if (!why && os_statat(AT_FDCWD, file, &st, 0) >= 0) count((uint64_t)st.size);
    return why;
}

SftpWhy vfs_list(const char *uri, VfsNames *l)
{
    *l = (VfsNames){};
    SftpWhy why = call("LIST", uri, nullptr, nullptr, nullptr);
    if (why) return why;
    *l = (VfsNames){g_job.buf, g_job.len, g_job.why[0] != 0};
    g_job.buf = nullptr;
    return SFTP_OK;
}

/* ---- the entries ---- */

static uint64_t dec(const char **p, const char *end)
{
    uint64_t v = 0;
    for (; *p < end && (uint8_t)(**p - '0') <= 9; (*p)++)
        if (v < UINT64_MAX / 10 - 9) v = v * 10 + (uint64_t)(**p - '0');
    return v;
}

static int hex_of(char c)
{
    return (uint8_t)(c - '0') <= 9 ? c - '0' : (uint8_t)((c | 32) - 'a') < 6 ? (c | 32) - 'a' + 10 : -1;
}

bool vfs_decode(const char *name, char *out, size_t cap)
{
    size_t n = 0;
    for (; *name; name++) {
        int hi = *name == '%' ? hex_of(name[1]) : -1, lo = hi >= 0 ? hex_of(name[2]) : -1;
        char c = lo >= 0 ? (char)(hi << 4 | lo) : *name;
        if (!c || c == '/' || n + 1 >= cap) return false;
        if (lo >= 0) name += 2;
        out[n++] = c;
    }
    out[n] = 0;
    return n && str_cmp(out, ".") && str_cmp(out, "..");
}

/* name TAB size TAB mtime [TAB d|f [TAB rights [TAB l]]] */
bool vfs_next(const VfsNames *l, size_t *at, VfsEntry *e)
{
    const char *p = l->p + *at, *end = l->p + l->len;
    while (p < end && (*p == '\n' || *p == '\r')) p++;                 /* an empty line is no entry */
    if (p >= end) return false;
    const char *eol = p;
    size_t n = 0;
    char plain[256];
    while (eol < end && *eol != '\n') eol++;
    *at = (size_t)(eol - l->p);
    *e = (VfsEntry){.mode = S_IFREG | 0644};
    for (; p < eol && *p != '\t'; p++)
        if (n < sizeof e->name) e->name[n++] = *p;
    if (n >= sizeof e->name) n = 0;
    e->name[n] = 0;
    if (!vfs_decode(e->name, plain, sizeof plain)) e->name[0] = 0;
    if (p < eol) p++;
    e->size = dec(&p, eol);
    if (p < eol) p++;
    uint64_t t = dec(&p, eol);
    e->mtime = t > UINT32_MAX ? UINT32_MAX : (uint32_t)t;
    if (p + 1 >= eol) return true;
    if (p[1] == 'd') e->mode = S_IFDIR | 0755;
    p += 2;
    if (p + 1 >= eol || *p != '\t' || (uint8_t)(p[1] - '0') > 9) return true;
    p++;
    e->mode = (e->mode & S_IFMT) | ((uint32_t)dec(&p, eol) & 07777);
    e->link = p + 1 < eol && *p == '\t' && p[1] == 'l';
    return true;
}

bool vfs_find(const VfsNames *l, const char *name, VfsEntry *e)
{
    char want[256], have[256];
    if (!vfs_decode(name, want, sizeof want)) return false;
    for (size_t at = 0; vfs_next(l, &at, e);)
        if (e->name[0] && vfs_decode(e->name, have, sizeof have) && !str_cmp(want, have)) return true;
    return false;
}

SftpWhy vfs_stat(const char *uri, VfsEntry *e)
{
    static char up[PATH_MAX];
    VfsNames l;
    const char *path = uri;
    for (int i = 0; i < 3 && *path; path++) i += *path == '/';
    if (!*path || !pkg_vfs_parent_uri(uri, up, PATH_MAX)) {            /* "scheme://" or "scheme://host": not every provider lists its hosts */
        *e = (VfsEntry){.mode = S_IFDIR | 0755};
        return SFTP_OK;
    }
    SftpWhy why = vfs_list(up, &l);
    if (why) return why;
    bool there = vfs_find(&l, path_basename(uri), e);
    mem_free(l.p);
    return there ? SFTP_OK : sftp_fail(-ENOENT);
}
